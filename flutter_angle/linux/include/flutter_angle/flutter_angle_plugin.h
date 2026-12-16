#ifndef FLUTTER_PLUGIN_FLUTTER_ANGLE_PLUGIN_H_
#define FLUTTER_PLUGIN_FLUTTER_ANGLE_PLUGIN_H_

#include <flutter_linux/flutter_linux.h>
#include <stdint.h>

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
FLUTTER_PLUGIN_EXPORT void flutter_angle_plugin_register_with_registrar(FlPluginRegistrar* registrar);

// Called from Dart through FFI, on the thread that issues the GL calls.
// Makes the plugin's private EGL context current on the calling thread.
FLUTTER_PLUGIN_EXPORT int64_t makeCurrent(int64_t context);
// Reads the currently bound framebuffer into the pixel buffer Flutter shows
// for [textureId]. The context must be current on the calling thread.
FLUTTER_PLUGIN_EXPORT int64_t flutterAngleLinuxCapture(int64_t textureId, int64_t width, int64_t height);

G_END_DECLS
#endif  // FLUTTER_PLUGIN_FLUTTER_ANGLE_PLUGIN_H_
