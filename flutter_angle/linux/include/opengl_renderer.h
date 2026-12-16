#ifndef OPENGLRENDERER_H
#define OPENGLRENDERER_H

#include "fl_angle_texture_gl.h"

#include <flutter_linux/flutter_linux.h>
#include <flutter_linux/fl_texture_registrar.h>
#include <memory>
#include <map>

// One Flutter texture plus the EGL context whose frames it shows.
class OpenglRenderer {
  public:
    int64_t textureId = 0;
    EGLContext context = EGL_NO_CONTEXT;
    FlAnglePixelTexture* texture = nullptr;

    OpenglRenderer(FlTextureRegistrar*, EGLContext, int, int);
    ~OpenglRenderer();
    OpenglRenderer(const OpenglRenderer&) = delete;
    OpenglRenderer& operator=(const OpenglRenderer&) = delete;

    void updateTexture();
    void changeSize(int, int);

  private:
    FlTextureRegistrar *textureRegistrar;
};

typedef std::map<int64_t, std::unique_ptr<OpenglRenderer>> RendererMap;

class Map{
  public:
    RendererMap renderers;
};

#endif