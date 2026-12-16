#ifndef FLUTTER_PLUGIN_FLUTTER_ANGLE_PLUGIN_H_
#define FLUTTER_PLUGIN_FLUTTER_ANGLE_PLUGIN_H_

#include <flutter_linux/flutter_linux.h>

G_BEGIN_DECLS

#ifdef FLUTTER_PLUGIN_IMPL
#define FLUTTER_PLUGIN_EXPORT __attribute__((visibility("default")))
#else
#define FLUTTER_PLUGIN_EXPORT
#endif

typedef struct _FlutterAnglePlugin FlutterAnglePlugin;
typedef struct {
  GObjectClass parent_class;
} FlutterAnglePluginClass;

FLUTTER_PLUGIN_EXPORT GType flutter_angle_plugin_get_type();

FLUTTER_PLUGIN_EXPORT void flutter_angle_plugin_register_with_registrar(
    FlPluginRegistrar* registrar);

// eglMakeCurrent() replacement for the Dart side (looked up via FFI).
//
// On Linux the Dart UI thread is usually the GTK main thread. GDK remembers
// which GdkGLContext it made current on that thread and skips its own
// eglMakeCurrent() if it believes its context is still current. A plain
// eglMakeCurrent() from Dart therefore makes GDK (and Flutter's FlView) render
// into the wrong context, which destroys the window content. This function
// first tells GDK that its context is no longer current and then calls
// eglMakeCurrent(). Returns EGL_TRUE (1) on success.
FLUTTER_PLUGIN_EXPORT int flutter_angle_egl_make_current(void* display,
                                                         void* draw,
                                                         void* read,
                                                         void* context);

// To be called by the Dart side when it has finished a block of GL work
// (end of a frame, after creating/resizing textures). On X11, where GTK 3 uses
// GLX, the EGL context is released because libglvnd allows only one current
// API per thread. Elsewhere this is a no-op. Returns 1 if released.
FLUTTER_PLUGIN_EXPORT int flutter_angle_egl_release_for_gdk(void);

G_END_DECLS

#endif  // FLUTTER_PLUGIN_FLUTTER_ANGLE_PLUGIN_H_
