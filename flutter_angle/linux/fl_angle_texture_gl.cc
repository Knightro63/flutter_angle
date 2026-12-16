#include "include/fl_angle_texture_gl.h"

G_DEFINE_TYPE(
  FlAnglePixelTexture,
  fl_angle_pixel_texture,
  fl_pixel_buffer_texture_get_type()
)

static gboolean fl_angle_pixel_texture_copy_pixels(
  FlPixelBufferTexture* texture,
  const uint8_t** buffer,
  uint32_t* width,
  uint32_t* height,
  GError** error
){
  FlAnglePixelTexture* self = FL_ANGLE_PIXEL_TEXTURE(texture);
  AngleFrame* frame = self->frame;
  {
    std::lock_guard<std::mutex> lock(frame->mutex);
    frame->presented = frame->captured;
    *width = frame->width;
    *height = frame->height;
  }
  *buffer = frame->presented.data();
  return TRUE;
}

void fl_angle_pixel_texture_resize(FlAnglePixelTexture* self, uint32_t width, uint32_t height){
  AngleFrame* frame = self->frame;
  std::lock_guard<std::mutex> lock(frame->mutex);
  frame->width = width;
  frame->height = height;
  frame->captured.assign(static_cast<size_t>(width) * height * 4, 0);
}

FlAnglePixelTexture *fl_angle_pixel_texture_new(uint32_t width, uint32_t height){
  auto r = FL_ANGLE_PIXEL_TEXTURE(g_object_new(fl_angle_pixel_texture_get_type(), nullptr));
  fl_angle_pixel_texture_resize(r, width, height);
  return r;
}

static void fl_angle_pixel_texture_finalize(GObject* object){
  FlAnglePixelTexture* self = FL_ANGLE_PIXEL_TEXTURE(object);
  delete self->frame;
  self->frame = nullptr;
  G_OBJECT_CLASS(fl_angle_pixel_texture_parent_class)->finalize(object);
}

static void fl_angle_pixel_texture_class_init(FlAnglePixelTextureClass *klass){
  G_OBJECT_CLASS(klass)->finalize = fl_angle_pixel_texture_finalize;
  FL_PIXEL_BUFFER_TEXTURE_CLASS(klass)->copy_pixels = fl_angle_pixel_texture_copy_pixels;
}

static void fl_angle_pixel_texture_init(FlAnglePixelTexture *self){
  self->frame = new AngleFrame();
}