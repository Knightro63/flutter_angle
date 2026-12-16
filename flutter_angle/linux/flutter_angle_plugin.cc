// Linux implementation of flutter_angle.
//
// How it works:
//
// * Flutter (>= 3.32) renders with its own EGL contexts, created by the
//   engine's FlOpenGLManager on an EGLDisplay obtained with
//   eglGetPlatformDisplayEXT() for the GDK display (Wayland or X11). These
//   contexts are not accessible to plugins.
//
// * This plugin opens the very same EGLDisplay (EGL returns the same handle
//   for the same platform/native display) and creates its own GLES 3 context
//   on it. The Dart side creates its rendering context shared with that one.
//
// * Render targets are ordinary GL textures of the plugin's context. Each one
//   is wrapped in an EGLImage and handed to Flutter through FlAngleTextureGL,
//   which creates a sibling texture inside Flutter's context on the raster
//   thread. No copies, no foreign context sharing with Flutter.
//
// * Nothing is ever left current on the GTK main thread behind GDK's back.
//   The plugin restores the previously current context after its own GL work,
//   and the Dart side uses flutter_angle_egl_make_current(), which resets
//   GDK's idea of the current context before switching.

#include "include/flutter_angle/flutter_angle_plugin.h"

#include <flutter_linux/flutter_linux.h>
#include <gtk/gtk.h>

#ifdef GDK_WINDOWING_WAYLAND
#include <gdk/gdkwayland.h>
#endif
#ifdef GDK_WINDOWING_X11
#include <gdk/gdkx.h>
#endif

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>

#include <sys/utsname.h>

#include <cstring>
#include <map>

#include "fl_angle_texture_gl.h"
#include "flutter_angle_plugin_private.h"

#define FLUTTER_ANGLE_PLUGIN(obj)                                     \
  (G_TYPE_CHECK_INSTANCE_CAST((obj), flutter_angle_plugin_get_type(), \
                              FlutterAnglePlugin))

namespace {

constexpr int kMaxTextureSize = 16384;

struct AngleRenderTarget {
  FlAngleTextureGL* texture = nullptr;  // registered with Flutter
  int64_t texture_id = 0;               // Flutter texture id
  GLuint gl_texture = 0;                // texture name in the plugin's context
  int width = 0;
  int height = 0;
};

}  // namespace

struct _FlutterAnglePlugin {
  GObject parent_instance;

  FlTextureRegistrar* texture_registrar;

  gboolean initialized;
  EGLDisplay display;
  EGLConfig config;
  EGLint config_id;
  EGLContext context;
  // Only created if EGL_KHR_surfaceless_context is not available.
  EGLSurface dummy_surface;

  PFNEGLCREATEIMAGEKHRPROC create_image;
  PFNEGLDESTROYIMAGEKHRPROC destroy_image;

  std::map<int64_t, AngleRenderTarget>* targets;
};

G_DEFINE_TYPE(FlutterAnglePlugin, flutter_angle_plugin, g_object_get_type())

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

static bool has_extension(const char* extensions, const char* name) {
  if (extensions == nullptr) return false;
  size_t len = strlen(name);
  const char* p = extensions;
  while ((p = strstr(p, name)) != nullptr) {
    if ((p == extensions || p[-1] == ' ') && (p[len] == ' ' || p[len] == '\0'))
      return true;
    p += len;
  }
  return false;
}

// Returns the EGLDisplay Flutter's engine uses for the default GDK display.
static EGLDisplay get_flutter_egl_display() {
  auto get_platform_display =
      reinterpret_cast<PFNEGLGETPLATFORMDISPLAYEXTPROC>(
          eglGetProcAddress("eglGetPlatformDisplayEXT"));
  GdkDisplay* gdk_display = gdk_display_get_default();

  if (get_platform_display != nullptr && gdk_display != nullptr) {
#ifdef GDK_WINDOWING_WAYLAND
    if (GDK_IS_WAYLAND_DISPLAY(gdk_display)) {
      return get_platform_display(
          EGL_PLATFORM_WAYLAND_EXT,
          gdk_wayland_display_get_wl_display(gdk_display), nullptr);
    }
#endif
#ifdef GDK_WINDOWING_X11
    if (GDK_IS_X11_DISPLAY(gdk_display)) {
      return get_platform_display(
          EGL_PLATFORM_X11_EXT, gdk_x11_display_get_xdisplay(gdk_display),
          nullptr);
    }
#endif
  }
  return eglGetDisplay(EGL_DEFAULT_DISPLAY);
}

// Releases GDK's GL context on this thread (if GDK believes one is current),
// so GDK really makes its context current again the next time it draws.
static void clear_gdk_current_context() {
  if (gdk_gl_context_get_current() != nullptr) {
    gdk_gl_context_clear_current();
  }
}

// Makes the plugin's context current for the lifetime of the object and
// afterwards restores the EGL context that was current before (GDK's EGL
// context on Wayland, or the Dart side's context), so GDK's cached state stays
// correct. If no EGL context was current, GDK may have a GLX context current
// (X11); libglvnd allows only one API per thread, so GDK's context is released
// properly first and nothing is current afterwards.
class ScopedPluginContext {
 public:
  explicit ScopedPluginContext(FlutterAnglePlugin* self)
      : display_(eglGetCurrentDisplay()),
        draw_(eglGetCurrentSurface(EGL_DRAW)),
        read_(eglGetCurrentSurface(EGL_READ)),
        context_(eglGetCurrentContext()),
        plugin_display_(self->display) {
    if (context_ == EGL_NO_CONTEXT) {
      clear_gdk_current_context();
    }
    ok_ = eglMakeCurrent(self->display, self->dummy_surface,
                         self->dummy_surface, self->context) == EGL_TRUE;
    if (!ok_) {
      g_warning("flutter_angle: eglMakeCurrent failed: 0x%x", eglGetError());
    }
  }

  ~ScopedPluginContext() {
    if (context_ != EGL_NO_CONTEXT) {
      eglMakeCurrent(display_, draw_, read_, context_);
    } else {
      eglMakeCurrent(plugin_display_, EGL_NO_SURFACE, EGL_NO_SURFACE,
                     EGL_NO_CONTEXT);
    }
  }

  bool ok() const { return ok_; }

 private:
  EGLDisplay display_;
  EGLSurface draw_;
  EGLSurface read_;
  EGLContext context_;
  EGLDisplay plugin_display_;
  bool ok_ = false;
};

static FlMethodResponse* error_response(const char* code,
                                        const char* message) {
  return FL_METHOD_RESPONSE(
      fl_method_error_response_new(code, message, nullptr));
}

static int64_t lookup_int(FlValue* args, const char* key) {
  if (args == nullptr || fl_value_get_type(args) != FL_VALUE_TYPE_MAP)
    return 0;
  FlValue* value = fl_value_lookup_string(args, key);
  if (value == nullptr || fl_value_get_type(value) != FL_VALUE_TYPE_INT)
    return 0;
  return fl_value_get_int(value);
}

// ---------------------------------------------------------------------------
// EGL setup
// ---------------------------------------------------------------------------

static bool init_egl(FlutterAnglePlugin* self, GError** error) {
  if (self->initialized) return true;

  self->display = get_flutter_egl_display();
  if (self->display == EGL_NO_DISPLAY) {
    g_set_error(error, g_quark_from_static_string("flutter_angle"), 1,
                "No EGL display");
    return false;
  }
  EGLint major = 0, minor = 0;
  if (!eglInitialize(self->display, &major, &minor)) {
    g_set_error(error, g_quark_from_static_string("flutter_angle"), 1,
                "eglInitialize failed: 0x%x", eglGetError());
    return false;
  }

  const char* extensions = eglQueryString(self->display, EGL_EXTENSIONS);
  if (!has_extension(extensions, "EGL_KHR_image_base") ||
      !has_extension(extensions, "EGL_KHR_gl_texture_2D_image")) {
    g_set_error(error, g_quark_from_static_string("flutter_angle"), 1,
                "EGL_KHR_gl_texture_2D_image is not supported");
    return false;
  }
  self->create_image = reinterpret_cast<PFNEGLCREATEIMAGEKHRPROC>(
      eglGetProcAddress("eglCreateImageKHR"));
  self->destroy_image = reinterpret_cast<PFNEGLDESTROYIMAGEKHRPROC>(
      eglGetProcAddress("eglDestroyImageKHR"));
  if (self->create_image == nullptr || self->destroy_image == nullptr ||
      eglGetProcAddress("glEGLImageTargetTexture2DOES") == nullptr) {
    g_set_error(error, g_quark_from_static_string("flutter_angle"), 1,
                "EGLImage functions not available");
    return false;
  }
  const bool surfaceless =
      has_extension(extensions, "EGL_KHR_surfaceless_context");

  // Note: eglBindAPI is per thread. Flutter only uses GLES, so this is safe.
  if (!eglBindAPI(EGL_OPENGL_ES_API)) {
    g_set_error(error, g_quark_from_static_string("flutter_angle"), 1,
                "eglBindAPI failed: 0x%x", eglGetError());
    return false;
  }

  const EGLint surface_type = surfaceless ? 0 : EGL_PBUFFER_BIT;
  const EGLint config_attributes[] = {
      EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
      EGL_SURFACE_TYPE,    surface_type,
      EGL_RED_SIZE,        8,
      EGL_GREEN_SIZE,      8,
      EGL_BLUE_SIZE,       8,
      EGL_ALPHA_SIZE,      8,
      EGL_DEPTH_SIZE,      24,
      EGL_STENCIL_SIZE,    8,
      EGL_NONE};
  const EGLint fallback_attributes[] = {
      EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
      EGL_SURFACE_TYPE,    surface_type,
      EGL_RED_SIZE,        8,
      EGL_GREEN_SIZE,      8,
      EGL_BLUE_SIZE,       8,
      EGL_ALPHA_SIZE,      8,
      EGL_NONE};
  EGLint num_configs = 0;
  if (!eglChooseConfig(self->display, config_attributes, &self->config, 1,
                       &num_configs) ||
      num_configs < 1) {
    if (!eglChooseConfig(self->display, fallback_attributes, &self->config, 1,
                         &num_configs) ||
        num_configs < 1) {
      g_set_error(error, g_quark_from_static_string("flutter_angle"), 1,
                  "No suitable EGL config (GLES 3, RGBA8)");
      return false;
    }
  }
  eglGetConfigAttrib(self->display, self->config, EGL_CONFIG_ID,
                     &self->config_id);

  const EGLint context_attributes[] = {EGL_CONTEXT_CLIENT_VERSION, 3,
                                       EGL_NONE};
  self->context = eglCreateContext(self->display, self->config,
                                   EGL_NO_CONTEXT, context_attributes);
  if (self->context == EGL_NO_CONTEXT) {
    g_set_error(error, g_quark_from_static_string("flutter_angle"), 1,
                "eglCreateContext failed: 0x%x", eglGetError());
    return false;
  }

  self->dummy_surface = EGL_NO_SURFACE;
  if (!surfaceless) {
    const EGLint pbuffer_attributes[] = {EGL_WIDTH, 1, EGL_HEIGHT, 1,
                                         EGL_NONE};
    self->dummy_surface = eglCreatePbufferSurface(self->display, self->config,
                                                  pbuffer_attributes);
    if (self->dummy_surface == EGL_NO_SURFACE) {
      eglDestroyContext(self->display, self->context);
      self->context = EGL_NO_CONTEXT;
      g_set_error(error, g_quark_from_static_string("flutter_angle"), 1,
                  "eglCreatePbufferSurface failed: 0x%x", eglGetError());
      return false;
    }
  }

  g_message("flutter_angle: EGL %d.%d, %s, config id %d, %s", major, minor,
            eglQueryString(self->display, EGL_VENDOR), self->config_id,
            surfaceless ? "surfaceless" : "pbuffer");

  self->initialized = TRUE;
  return true;
}

// Creates a texture of the given size in the plugin's context and an EGLImage
// for it. The caller must have the plugin's context current.
static bool create_gl_texture(FlutterAnglePlugin* self,
                              int width,
                              int height,
                              GLuint* texture,
                              EGLImageKHR* image) {
  glGenTextures(1, texture);
  glBindTexture(GL_TEXTURE_2D, *texture);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA,
               GL_UNSIGNED_BYTE, nullptr);
  glBindTexture(GL_TEXTURE_2D, 0);
  GLenum gl_error = glGetError();
  if (gl_error != GL_NO_ERROR) {
    g_warning("flutter_angle: creating texture failed: 0x%x", gl_error);
    glDeleteTextures(1, texture);
    *texture = 0;
    return false;
  }

  const EGLint image_attributes[] = {EGL_GL_TEXTURE_LEVEL_KHR, 0,
                                     EGL_IMAGE_PRESERVED_KHR, EGL_TRUE,
                                     EGL_NONE};
  *image = self->create_image(
      self->display, self->context, EGL_GL_TEXTURE_2D_KHR,
      reinterpret_cast<EGLClientBuffer>(static_cast<uintptr_t>(*texture)),
      image_attributes);
  if (*image == EGL_NO_IMAGE_KHR) {
    g_warning("flutter_angle: eglCreateImageKHR failed: 0x%x", eglGetError());
    glDeleteTextures(1, texture);
    *texture = 0;
    return false;
  }

  // Make sure the allocation is visible to Flutter's context.
  glFlush();
  return true;
}

static void destroy_target(FlutterAnglePlugin* self,
                           AngleRenderTarget* target) {
  if (target->texture != nullptr) {
    fl_texture_registrar_unregister_texture(self->texture_registrar,
                                            FL_TEXTURE(target->texture));
    g_object_unref(target->texture);  // owns the EGLImage
    target->texture = nullptr;
  }
  if (target->gl_texture != 0) {
    ScopedPluginContext scope(self);
    if (scope.ok()) glDeleteTextures(1, &target->gl_texture);
    target->gl_texture = 0;
  }
}

// ---------------------------------------------------------------------------
// Method handlers
// ---------------------------------------------------------------------------

static FlMethodResponse* init_opengl(FlutterAnglePlugin* self) {
  g_autoptr(GError) error = nullptr;
  if (!init_egl(self, &error)) {
    return error_response("EGL InitError", error->message);
  }

  g_autoptr(FlValue) result = fl_value_new_map();
  fl_value_set_string_take(
      result, "context",
      fl_value_new_int(reinterpret_cast<int64_t>(self->context)));
  fl_value_set_string_take(
      result, "display",
      fl_value_new_int(reinterpret_cast<int64_t>(self->display)));
  fl_value_set_string_take(
      result, "dummySurface",
      fl_value_new_int(reinterpret_cast<int64_t>(self->dummy_surface)));
  fl_value_set_string_take(result, "eglConfigId",
                           fl_value_new_int(self->config_id));
  return FL_METHOD_RESPONSE(fl_method_success_response_new(result));
}

static FlMethodResponse* create_texture(FlutterAnglePlugin* self,
                                        FlValue* args) {
  if (!self->initialized) {
    return error_response("EGL CreateError", "initOpenGL was not called.");
  }
  int width = lookup_int(args, "width");
  int height = lookup_int(args, "height");
  if (width <= 0 || height <= 0 || width > kMaxTextureSize ||
      height > kMaxTextureSize) {
    return error_response("EGL CreateError", "Missing or invalid width/height.");
  }

  AngleRenderTarget target;
  target.width = width;
  target.height = height;
  EGLImageKHR image = EGL_NO_IMAGE_KHR;
  {
    ScopedPluginContext scope(self);
    if (!scope.ok() ||
        !create_gl_texture(self, width, height, &target.gl_texture, &image)) {
      return error_response("EGL CreateError", "Could not create texture.");
    }
  }

  target.texture = fl_angle_texture_gl_new(self->display);
  fl_angle_texture_gl_set_image(target.texture, image, width, height);
  if (!fl_texture_registrar_register_texture(self->texture_registrar,
                                             FL_TEXTURE(target.texture))) {
    destroy_target(self, &target);
    return error_response("EGL CreateError", "Could not register texture.");
  }
  target.texture_id = fl_texture_get_id(FL_TEXTURE(target.texture));
  (*self->targets)[target.texture_id] = target;

  g_autoptr(FlValue) result = fl_value_new_map();
  fl_value_set_string_take(result, "textureId",
                           fl_value_new_int(target.texture_id));
  fl_value_set_string_take(result, "openglTexture",
                           fl_value_new_int(target.gl_texture));
  return FL_METHOD_RESPONSE(fl_method_success_response_new(result));
}

static FlMethodResponse* resize_texture(FlutterAnglePlugin* self,
                                        FlValue* args) {
  int width = lookup_int(args, "width");
  int height = lookup_int(args, "height");
  int64_t texture_id = lookup_int(args, "textureId");
  if (width <= 0 || height <= 0 || width > kMaxTextureSize ||
      height > kMaxTextureSize) {
    return error_response("EGL ResizeError", "Missing or invalid width/height.");
  }
  auto it = self->targets->find(texture_id);
  if (it == self->targets->end()) {
    return error_response("EGL ResizeError", "Invalid texture ID.");
  }
  AngleRenderTarget& target = it->second;

  GLuint new_texture = 0;
  EGLImageKHR image = EGL_NO_IMAGE_KHR;
  {
    ScopedPluginContext scope(self);
    if (!scope.ok() ||
        !create_gl_texture(self, width, height, &new_texture, &image)) {
      return error_response("EGL ResizeError", "Could not create texture.");
    }
    // The old texture may still be attached to the Dart side's framebuffer;
    // GL keeps its storage alive until it is detached there.
    glDeleteTextures(1, &target.gl_texture);
  }
  target.gl_texture = new_texture;
  target.width = width;
  target.height = height;
  // The Flutter texture id stays the same; only the image behind it changes.
  fl_angle_texture_gl_set_image(target.texture, image, width, height);
  fl_texture_registrar_mark_texture_frame_available(
      self->texture_registrar, FL_TEXTURE(target.texture));

  g_autoptr(FlValue) result = fl_value_new_map();
  fl_value_set_string_take(result, "textureId", fl_value_new_int(texture_id));
  fl_value_set_string_take(result, "openglTexture",
                           fl_value_new_int(new_texture));
  return FL_METHOD_RESPONSE(fl_method_success_response_new(result));
}

static FlMethodResponse* texture_frame_available(FlutterAnglePlugin* self,
                                                 FlValue* args) {
  int64_t texture_id = lookup_int(args, "textureId");
  auto it = self->targets->find(texture_id);
  if (it == self->targets->end()) {
    return error_response("EGL UpdateError", "Invalid texture ID.");
  }
  fl_texture_registrar_mark_texture_frame_available(
      self->texture_registrar, FL_TEXTURE(it->second.texture));
  return FL_METHOD_RESPONSE(fl_method_success_response_new(nullptr));
}

static FlMethodResponse* delete_texture(FlutterAnglePlugin* self,
                                        FlValue* args) {
  int64_t texture_id = lookup_int(args, "textureId");
  auto it = self->targets->find(texture_id);
  if (it == self->targets->end()) {
    return error_response("EGL DeleteError", "Invalid texture ID.");
  }
  destroy_target(self, &it->second);
  self->targets->erase(it);
  return FL_METHOD_RESPONSE(fl_method_success_response_new(nullptr));
}

FlMethodResponse* get_platform_version() {
  struct utsname uname_data = {};
  uname(&uname_data);
  g_autofree gchar* version = g_strdup_printf("Linux %s", uname_data.version);
  g_autoptr(FlValue) result = fl_value_new_string(version);
  return FL_METHOD_RESPONSE(fl_method_success_response_new(result));
}

static void flutter_angle_plugin_handle_method_call(
    FlutterAnglePlugin* self,
    FlMethodCall* method_call) {
  g_autoptr(FlMethodResponse) response = nullptr;
  const gchar* method = fl_method_call_get_name(method_call);
  FlValue* args = fl_method_call_get_args(method_call);

  if (strcmp(method, "getPlatformVersion") == 0) {
    response = get_platform_version();
  } else if (strcmp(method, "initOpenGL") == 0) {
    response = init_opengl(self);
  } else if (strcmp(method, "createTexture") == 0) {
    response = create_texture(self, args);
  } else if (strcmp(method, "resizeTexture") == 0) {
    response = resize_texture(self, args);
  } else if (strcmp(method, "textureFrameAvailable") == 0) {
    response = texture_frame_available(self, args);
  } else if (strcmp(method, "deleteTexture") == 0) {
    response = delete_texture(self, args);
  } else {
    response = FL_METHOD_RESPONSE(fl_method_not_implemented_response_new());
  }

  fl_method_call_respond(method_call, response, nullptr);
}

// ---------------------------------------------------------------------------
// FFI entry point for the Dart side
// ---------------------------------------------------------------------------

int flutter_angle_egl_make_current(void* display,
                                   void* draw,
                                   void* read,
                                   void* context) {
  // Forget GDK's cached current context on this thread, so the next
  // gdk_gl_context_make_current() really switches back. No-op on threads GDK
  // has never used.
  clear_gdk_current_context();
  return eglMakeCurrent(static_cast<EGLDisplay>(display),
                        static_cast<EGLSurface>(draw),
                        static_cast<EGLSurface>(read),
                        static_cast<EGLContext>(context));
}

int flutter_angle_egl_release_for_gdk() {
#ifdef GDK_WINDOWING_X11
  // GTK 3 uses GLX on X11. With libglvnd a thread can only have a GLX *or*
  // an EGL context current, so GDK's glXMakeCurrent() fails with BadAccess
  // while our EGL context is current. Release it at the end of GL work.
  GdkDisplay* gdk_display = gdk_display_get_default();
  if (gdk_display != nullptr && GDK_IS_X11_DISPLAY(gdk_display)) {
    EGLDisplay display = eglGetCurrentDisplay();
    if (display != EGL_NO_DISPLAY) {
      eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    }
    return 1;
  }
#endif
  // With EGL based GDK (Wayland) our context may stay current: GDK's cache
  // was reset in flutter_angle_egl_make_current(), so GDK switches back on
  // its own.
  return 0;
}

// ---------------------------------------------------------------------------
// GObject boilerplate
// ---------------------------------------------------------------------------

static void flutter_angle_plugin_dispose(GObject* object) {
  FlutterAnglePlugin* self = FLUTTER_ANGLE_PLUGIN(object);

  if (self->targets != nullptr) {
    for (auto& entry : *self->targets) {
      destroy_target(self, &entry.second);
    }
    delete self->targets;
    self->targets = nullptr;
  }

  if (self->initialized) {
    if (eglGetCurrentContext() == self->context) {
      eglMakeCurrent(self->display, EGL_NO_SURFACE, EGL_NO_SURFACE,
                     EGL_NO_CONTEXT);
    }
    if (self->dummy_surface != EGL_NO_SURFACE) {
      eglDestroySurface(self->display, self->dummy_surface);
    }
    eglDestroyContext(self->display, self->context);
    // Never eglTerminate(): the display is shared with Flutter's engine.
    self->initialized = FALSE;
  }

  G_OBJECT_CLASS(flutter_angle_plugin_parent_class)->dispose(object);
}

static void flutter_angle_plugin_class_init(FlutterAnglePluginClass* klass) {
  G_OBJECT_CLASS(klass)->dispose = flutter_angle_plugin_dispose;
}

static void flutter_angle_plugin_init(FlutterAnglePlugin* self) {
  self->display = EGL_NO_DISPLAY;
  self->context = EGL_NO_CONTEXT;
  self->dummy_surface = EGL_NO_SURFACE;
  self->targets = new std::map<int64_t, AngleRenderTarget>();
}

#ifdef GDK_WINDOWING_X11
// X11 only: make sure no EGL context of ours is current when GTK paints (it
// uses GLX there, which fails while an EGL context is current on the thread).
// This covers GL work the Dart side does outside of a frame, e.g. texture
// uploads after an await.
static void before_paint_cb(GdkFrameClock* clock, gpointer user_data) {
  flutter_angle_egl_release_for_gdk();
}

static void connect_frame_clock(GtkWidget* widget) {
  GdkFrameClock* clock = gtk_widget_get_frame_clock(widget);
  if (clock == nullptr ||
      g_object_get_data(G_OBJECT(clock), "flutter-angle-hooked") != nullptr) {
    return;
  }
  g_object_set_data(G_OBJECT(clock), "flutter-angle-hooked", GINT_TO_POINTER(1));
  g_signal_connect(clock, "before-paint", G_CALLBACK(before_paint_cb),
                   nullptr);
}

static void view_realize_cb(GtkWidget* widget, gpointer user_data) {
  connect_frame_clock(widget);
}
#endif

static void method_call_cb(FlMethodChannel* channel,
                           FlMethodCall* method_call,
                           gpointer user_data) {
  flutter_angle_plugin_handle_method_call(FLUTTER_ANGLE_PLUGIN(user_data),
                                          method_call);
}

void flutter_angle_plugin_register_with_registrar(
    FlPluginRegistrar* registrar) {
  FlutterAnglePlugin* plugin = FLUTTER_ANGLE_PLUGIN(
      g_object_new(flutter_angle_plugin_get_type(), nullptr));
  plugin->texture_registrar =
      fl_plugin_registrar_get_texture_registrar(registrar);

#ifdef GDK_WINDOWING_X11
  FlView* view = fl_plugin_registrar_get_view(registrar);
  GdkDisplay* gdk_display = gdk_display_get_default();
  if (view != nullptr && gdk_display != nullptr &&
      GDK_IS_X11_DISPLAY(gdk_display)) {
    if (gtk_widget_get_realized(GTK_WIDGET(view))) {
      connect_frame_clock(GTK_WIDGET(view));
    }
    g_signal_connect(view, "realize", G_CALLBACK(view_realize_cb), nullptr);
  }
#endif

  g_autoptr(FlStandardMethodCodec) codec = fl_standard_method_codec_new();
  g_autoptr(FlMethodChannel) channel =
      fl_method_channel_new(fl_plugin_registrar_get_messenger(registrar),
                            "flutter_angle", FL_METHOD_CODEC(codec));
  fl_method_channel_set_method_call_handler(
      channel, method_call_cb, g_object_ref(plugin), g_object_unref);

  g_object_unref(plugin);
}
