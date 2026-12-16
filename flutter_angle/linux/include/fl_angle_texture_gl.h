#ifndef FL_ANGLE_TEXTURE_H
#define FL_ANGLE_TEXTURE_H

#include "flutter_angle/flutter_angle_plugin.h"

#include <gtk/gtk.h>
#include <glib-object.h>
#include <flutter_linux/flutter_linux.h>

#include <GLES3/gl3.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>

#include <cstdint>
#include <mutex>
#include <vector>

// Flutter's Linux embedder rasters in private EGL contexts that share nothing
// with a plugin's context, so a GL texture name cannot be handed over. Frames
// are read back and delivered as pixels instead.
struct AngleFrame {
  std::mutex mutex;
  // Written by the GL thread, guarded by mutex.
  std::vector<uint8_t> captured;
  uint32_t width = 0;
  uint32_t height = 0;
  // Only touched by the GL thread.
  std::vector<uint8_t> staging;
  // Handed to Flutter; only touched by the raster thread.
  std::vector<uint8_t> presented;
};

G_DECLARE_FINAL_TYPE(
  FlAnglePixelTexture,
  fl_angle_pixel_texture,
  FL,
  ANGLE_PIXEL_TEXTURE,
  FlPixelBufferTexture
)

struct _FlAnglePixelTexture{
  FlPixelBufferTexture parent_instance;
  AngleFrame* frame;
};

FlAnglePixelTexture *fl_angle_pixel_texture_new(uint32_t width, uint32_t height);
void fl_angle_pixel_texture_resize(FlAnglePixelTexture* self, uint32_t width, uint32_t height);

#endif // FL_ANGLE_TEXTURE_H