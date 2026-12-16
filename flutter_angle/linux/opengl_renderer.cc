#include "include/opengl_renderer.h"

OpenglRenderer::OpenglRenderer(
  FlTextureRegistrar* textureRegistrar,
  EGLContext context,
  int width, 
  int height
){
  this->textureRegistrar = textureRegistrar;
  this->context = context;
  texture = fl_angle_pixel_texture_new(width, height);
  fl_texture_registrar_register_texture(textureRegistrar, FL_TEXTURE(texture));
  textureId = fl_texture_get_id(FL_TEXTURE(texture));
}

void OpenglRenderer::changeSize(int width, int height) {
  fl_angle_pixel_texture_resize(texture, width, height);
}

void OpenglRenderer::updateTexture() {
  fl_texture_registrar_mark_texture_frame_available(textureRegistrar, FL_TEXTURE(texture));
}

OpenglRenderer::~OpenglRenderer() {
  fl_texture_registrar_unregister_texture(textureRegistrar, FL_TEXTURE(texture));
  g_object_unref(texture);
}