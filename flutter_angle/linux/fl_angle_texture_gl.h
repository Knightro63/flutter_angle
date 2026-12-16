#ifndef FLUTTER_ANGLE_FL_ANGLE_TEXTURE_GL_H_
#define FLUTTER_ANGLE_FL_ANGLE_TEXTURE_GL_H_

#include <flutter_linux/flutter_linux.h>

#include <EGL/egl.h>
#include <EGL/eglext.h>

G_BEGIN_DECLS

// An FlTextureGL that shows the content of a texture owned by flutter_angle.
//
// Flutter (>= 3.32) renders with its own EGL contexts (FlOpenGLManager) that
// plugins have no access to, so a texture name from the plugin's context is
// meaningless there. Instead the plugin's texture is wrapped in an EGLImage;
// populate() is called by Flutter on its raster thread with Flutter's context
// current and creates a sibling texture of that EGLImage in Flutter's context.
// Both contexts live on the same EGLDisplay, so no copy is needed.
G_DECLARE_FINAL_TYPE(FlAngleTextureGL,
                     fl_angle_texture_gl,
                     FL,
                     ANGLE_TEXTURE_GL,
                     FlTextureGL)

FlAngleTextureGL* fl_angle_texture_gl_new(EGLDisplay display);

// Sets a new source image (takes ownership of |image|, destroys the previous
// one). May be called from the platform thread at any time.
void fl_angle_texture_gl_set_image(FlAngleTextureGL* texture,
                                   EGLImageKHR image,
                                   uint32_t width,
                                   uint32_t height);

G_END_DECLS

#endif  // FLUTTER_ANGLE_FL_ANGLE_TEXTURE_GL_H_
