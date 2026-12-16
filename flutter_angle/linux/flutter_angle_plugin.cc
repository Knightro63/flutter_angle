#include "include/flutter_angle/flutter_angle_plugin.h"
#include "include/fl_angle_texture_gl.h"
#include "flutter_angle_plugin_private.h"
#include "include/opengl_renderer.h"

#include <flutter_linux/flutter_linux.h>
#include <gdk/gdk.h>
#ifdef GDK_WINDOWING_WAYLAND
#include <gdk/gdkwayland.h>
#endif
#ifdef GDK_WINDOWING_X11
#include <gdk/gdkx.h>
#endif
#include <sys/utsname.h>
#include <glib.h>

#include <cstring>
#include <map>
#include <memory>
#include <mutex>

#ifndef EGL_PLATFORM_WAYLAND_KHR
#define EGL_PLATFORM_WAYLAND_KHR 0x31D8
#endif
#ifndef EGL_PLATFORM_X11_KHR
#define EGL_PLATFORM_X11_KHR 0x31D5
#endif

struct _FlutterAnglePlugin{
  GObject parent_instance;

  FlTextureRegistrar *textureRegistrar = nullptr;
  // Context of the most recent initOpenGL, claimed by the next createTexture.
  EGLContext context = EGL_NO_CONTEXT;
  Map *map = nullptr;
};

#define FLUTTER_ANGLE_PLUGIN(obj)                                     \
  (G_TYPE_CHECK_INSTANCE_CAST((obj), flutter_angle_plugin_get_type(), \
                              FlutterAnglePlugin))

G_DEFINE_TYPE(FlutterAnglePlugin, flutter_angle_plugin, g_object_get_type())

// Shared with the FFI entry points, which run on the Dart thread.
static EGLDisplay g_display = EGL_NO_DISPLAY;
static std::mutex g_frames_mutex;
static std::map<int64_t, FlAnglePixelTexture*> g_frames;

static EGLDisplay angle_display(){
  if (g_display != EGL_NO_DISPLAY) return g_display;

  GdkDisplay* display = gdk_display_get_default();
  EGLDisplay egl = EGL_NO_DISPLAY;
#ifdef GDK_WINDOWING_WAYLAND
  if (GDK_IS_WAYLAND_DISPLAY(display)) {
    egl = eglGetPlatformDisplay(EGL_PLATFORM_WAYLAND_KHR, gdk_wayland_display_get_wl_display(display), nullptr);
  }
#endif
#ifdef GDK_WINDOWING_X11
  if (egl == EGL_NO_DISPLAY && GDK_IS_X11_DISPLAY(display)) {
    egl = eglGetPlatformDisplay(EGL_PLATFORM_X11_KHR, gdk_x11_display_get_xdisplay(display), nullptr);
  }
#endif
  if (egl == EGL_NO_DISPLAY) {
    g_warning("flutter_angle: no EGL display for this GDK backend");
    return EGL_NO_DISPLAY;
  }
  if (!eglInitialize(egl, nullptr, nullptr)) {
    g_warning("flutter_angle: eglInitialize failed: 0x%x", eglGetError());
    return EGL_NO_DISPLAY;
  }
  g_display = egl;
  return g_display;
}

// A private, surfaceless GLES3 context. Rendering goes to a framebuffer
// object, so no window surface is needed.
static EGLContext angle_create_context(){
  EGLDisplay display = angle_display();
  if (display == EGL_NO_DISPLAY) return EGL_NO_CONTEXT;

  // GDK may have bound desktop GL on this thread; context creation follows
  // the bound API.
  const EGLenum previousApi = eglQueryAPI();
  eglBindAPI(EGL_OPENGL_ES_API);

  const EGLint configAttributes[] = {
    EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
    EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
    EGL_NONE
  };
  EGLConfig config = nullptr;
  EGLint count = 0;
  EGLContext context = EGL_NO_CONTEXT;
  if (!eglChooseConfig(display, configAttributes, &config, 1, &count) || count < 1) {
    g_warning("flutter_angle: no GLES3 EGL config: 0x%x", eglGetError());
  }
  else {
    const EGLint contextAttributes[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    context = eglCreateContext(display, config, EGL_NO_CONTEXT, contextAttributes);
    if (context == EGL_NO_CONTEXT) {
      g_warning("flutter_angle: eglCreateContext failed: 0x%x", eglGetError());
    }
  }

  if (previousApi != EGL_NONE) eglBindAPI(previousApi);
  return context;
}

static FlMethodResponse* angle_error(const gchar* code, const gchar* message){
  return FL_METHOD_RESPONSE(fl_method_error_response_new(code, message, nullptr));
}

static int64_t angle_int_arg(FlValue* args, const gchar* key){
  if (!args || fl_value_get_type(args) != FL_VALUE_TYPE_MAP) return 0;
  FlValue* value = fl_value_lookup_string(args, key);
  if (!value || fl_value_get_type(value) != FL_VALUE_TYPE_INT) return 0;
  return fl_value_get_int(value);
}

// Called when a method call is received from Flutter.
static void flutter_angle_plugin_handle_method_call(FlutterAnglePlugin *self, FlMethodCall *method_call){
  g_autoptr(FlMethodResponse) response = nullptr;

  const gchar *method = fl_method_call_get_name(method_call);
  FlValue *args = fl_method_call_get_args(method_call);

  if (strcmp(method, "getPlatformVersion") == 0) {
    response = get_platform_version();
  }
  else if (strcmp(method, "initOpenGL") == 0){
    // An unclaimed context from an init that never created a texture.
    if (self->context != EGL_NO_CONTEXT) {
      eglDestroyContext(g_display, self->context);
      self->context = EGL_NO_CONTEXT;
    }
    self->context = angle_create_context();
    if (self->context == EGL_NO_CONTEXT) {
      response = angle_error("EGL InitError", "Could not create an EGL context.");
    }
    else {
      g_autoptr(FlValue) value = fl_value_new_map();
      fl_value_set_string_take(value, "context", fl_value_new_int((int64_t)self->context));
      response = FL_METHOD_RESPONSE(fl_method_success_response_new(value));
    }
  }
  else if (strcmp(method, "createTexture") == 0){
    const int width = (int)angle_int_arg(args, "width");
    const int height = (int)angle_int_arg(args, "height");
    if (width <= 0 || height <= 0) {
      response = angle_error("EGL CreateError", "Missing width or height.");
    }
    else if (self->context == EGL_NO_CONTEXT) {
      response = angle_error("EGL CreateError", "initOpenGL has not succeeded.");
    }
    else {
      auto renderer = std::make_unique<OpenglRenderer>(self->textureRegistrar, self->context, width, height);
      self->context = EGL_NO_CONTEXT;
      const int64_t textureId = renderer->textureId;
      {
        std::lock_guard<std::mutex> lock(g_frames_mutex);
        g_frames[textureId] = FL_ANGLE_PIXEL_TEXTURE(g_object_ref(renderer->texture));
      }
      self->map->renderers[textureId] = std::move(renderer);

      g_autoptr(FlValue) value = fl_value_new_map();
      fl_value_set_string_take(value, "textureId", fl_value_new_int(textureId));
      response = FL_METHOD_RESPONSE(fl_method_success_response_new(value));
    }
  }
  else if (strcmp(method, "textureFrameAvailable") == 0){
    const int64_t textureId = angle_int_arg(args, "textureId");
    auto found = self->map->renderers.find(textureId);
    if (found == self->map->renderers.end()) {
      response = angle_error("EGL UpdateError", "Invalid texture ID.");
    }
    else {
      found->second->updateTexture();
      response = FL_METHOD_RESPONSE(fl_method_success_response_new(nullptr));
    }
  }
  else if (strcmp(method, "resizeTexture") == 0){
    const int width = (int)angle_int_arg(args, "width");
    const int height = (int)angle_int_arg(args, "height");
    const int64_t textureId = angle_int_arg(args, "textureId");
    auto found = self->map->renderers.find(textureId);
    if (width <= 0 || height <= 0) {
      response = angle_error("EGL ResizeError", "Missing width or height.");
    }
    else if (found == self->map->renderers.end()) {
      response = angle_error("EGL ResizeError", "Invalid texture ID.");
    }
    else {
      found->second->changeSize(width, height);
      g_autoptr(FlValue) value = fl_value_new_map();
      fl_value_set_string_take(value, "textureId", fl_value_new_int(textureId));
      response = FL_METHOD_RESPONSE(fl_method_success_response_new(value));
    }
  }
  else if (strcmp(method, "deleteTexture") == 0){
    const int64_t textureId = angle_int_arg(args, "textureId");
    auto found = self->map->renderers.find(textureId);
    if (found == self->map->renderers.end()) {
      response = angle_error("EGL DeleteError", "Invalid texture ID.");
    }
    else {
      {
        std::lock_guard<std::mutex> lock(g_frames_mutex);
        auto frame = g_frames.find(textureId);
        if (frame != g_frames.end()) {
          g_object_unref(frame->second);
          g_frames.erase(frame);
        }
      }
      // If still current on the Dart thread, EGL defers the destruction until
      // that thread switches away.
      eglDestroyContext(g_display, found->second->context);
      self->map->renderers.erase(found);
      response = FL_METHOD_RESPONSE(fl_method_success_response_new(nullptr));
    }
  }
  else{
    response = FL_METHOD_RESPONSE(fl_method_not_implemented_response_new());
  }

  fl_method_call_respond(method_call, response, nullptr);
}

FlMethodResponse* get_platform_version() {
  struct utsname uname_data = {};
  uname(&uname_data);
  g_autofree gchar *version = g_strdup_printf("Linux %s", uname_data.version);
  g_autoptr(FlValue) result = fl_value_new_string(version);
  return FL_METHOD_RESPONSE(fl_method_success_response_new(result));
}

static void flutter_angle_plugin_dispose(GObject *object){
  G_OBJECT_CLASS(flutter_angle_plugin_parent_class)->dispose(object);
}

static void flutter_angle_plugin_class_init(FlutterAnglePluginClass *klass){
  G_OBJECT_CLASS(klass)->dispose = flutter_angle_plugin_dispose;
}

static void flutter_angle_plugin_init(FlutterAnglePlugin *self) {
  self->context = EGL_NO_CONTEXT;
  self->map = new Map();
}

static void method_call_cb(FlMethodChannel *channel, FlMethodCall *method_call, gpointer user_data){
  FlutterAnglePlugin *plugin = FLUTTER_ANGLE_PLUGIN(user_data);
  flutter_angle_plugin_handle_method_call(plugin, method_call);
}

void flutter_angle_plugin_register_with_registrar(FlPluginRegistrar *registrar){
  FlutterAnglePlugin *plugin = FLUTTER_ANGLE_PLUGIN(g_object_new(flutter_angle_plugin_get_type(), nullptr));

  plugin->textureRegistrar = fl_plugin_registrar_get_texture_registrar(registrar);

  g_autoptr(FlStandardMethodCodec) codec = fl_standard_method_codec_new();
  g_autoptr(FlMethodChannel) channel = fl_method_channel_new(
    fl_plugin_registrar_get_messenger(registrar),
    "flutter_angle",
    FL_METHOD_CODEC(codec)
  );

  fl_method_channel_set_method_call_handler(
    channel,
    method_call_cb,
    g_object_ref(plugin),
    g_object_unref
  );

  g_object_unref(plugin);
}

int64_t makeCurrent(int64_t context){
  if (g_display == EGL_NO_DISPLAY) return 0;
  if (eglMakeCurrent(g_display, EGL_NO_SURFACE, EGL_NO_SURFACE, (EGLContext)context)) return 1;
  g_warning("flutter_angle: eglMakeCurrent failed: 0x%x", eglGetError());
  return 0;
}

int64_t flutterAngleLinuxCapture(int64_t textureId, int64_t width, int64_t height){
  FlAnglePixelTexture* texture = nullptr;
  {
    std::lock_guard<std::mutex> lock(g_frames_mutex);
    auto found = g_frames.find(textureId);
    if (found == g_frames.end()) return 0;
    texture = FL_ANGLE_PIXEL_TEXTURE(g_object_ref(found->second));
  }
  AngleFrame* frame = texture->frame;
  int64_t captured = 0;
  if (width > 0 && height > 0) {
    frame->staging.resize(static_cast<size_t>(width) * height * 4);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glReadPixels(0, 0, (GLsizei)width, (GLsizei)height, GL_RGBA, GL_UNSIGNED_BYTE, frame->staging.data());
    std::lock_guard<std::mutex> lock(frame->mutex);
    // A resize may have landed since this frame was drawn; drop the stale one.
    if (frame->width == (uint32_t)width && frame->height == (uint32_t)height) {
      frame->captured.swap(frame->staging);
      captured = 1;
    }
  }
  g_object_unref(texture);
  return captured;
}