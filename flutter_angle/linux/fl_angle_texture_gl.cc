#include "fl_angle_texture_gl.h"

#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>

struct _FlAngleTextureGL {
  FlTextureGL parent_instance;

  EGLDisplay display;

  // Protects the fields below; written on the platform thread, read on the
  // raster thread in populate().
  GMutex mutex;
  EGLImageKHR image;
  uint32_t width;
  uint32_t height;
  uint64_t generation;

  // Only used on the raster thread (inside Flutter's GL context).
  GLuint flutter_texture;
  EGLContext flutter_context;
  uint64_t bound_generation;
  gboolean warned_display_mismatch;
};

G_DEFINE_TYPE(FlAngleTextureGL, fl_angle_texture_gl, fl_texture_gl_get_type())

static PFNEGLDESTROYIMAGEKHRPROC destroy_image_khr() {
  static PFNEGLDESTROYIMAGEKHRPROC fn = reinterpret_cast<PFNEGLDESTROYIMAGEKHRPROC>(
      eglGetProcAddress("eglDestroyImageKHR"));
  return fn;
}

static PFNGLEGLIMAGETARGETTEXTURE2DOESPROC image_target_texture_2d_oes() {
  static PFNGLEGLIMAGETARGETTEXTURE2DOESPROC fn =
      reinterpret_cast<PFNGLEGLIMAGETARGETTEXTURE2DOESPROC>(
          eglGetProcAddress("glEGLImageTargetTexture2DOES"));
  return fn;
}

static void destroy_image(EGLDisplay display, EGLImageKHR image) {
  if (image != EGL_NO_IMAGE_KHR && destroy_image_khr() != nullptr) {
    destroy_image_khr()(display, image);
  }
}

// Called by Flutter on the raster thread with Flutter's own GL context current.
static gboolean fl_angle_texture_gl_populate(FlTextureGL* texture,
                                             uint32_t* target,
                                             uint32_t* name,
                                             uint32_t* width,
                                             uint32_t* height,
                                             GError** error) {
  FlAngleTextureGL* self = FL_ANGLE_TEXTURE_GL(texture);

  g_mutex_lock(&self->mutex);

  if (self->image == EGL_NO_IMAGE_KHR) {
    g_mutex_unlock(&self->mutex);
    g_set_error(error, g_quark_from_static_string("flutter_angle"), 1,
                "flutter_angle: texture has no image");
    return FALSE;
  }

  if (!self->warned_display_mismatch &&
      eglGetCurrentDisplay() != self->display) {
    self->warned_display_mismatch = TRUE;
    g_warning(
        "flutter_angle: Flutter renders on EGLDisplay %p, the plugin uses %p. "
        "The texture will probably not be visible.",
        eglGetCurrentDisplay(), self->display);
  }

  if (self->bound_generation != self->generation) {
    EGLContext context = eglGetCurrentContext();
    GLint previous_binding = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &previous_binding);

    // A fresh texture name per image, so nothing in Flutter that may have
    // cached the old name sees changed storage.
    if (self->flutter_texture != 0 && self->flutter_context == context) {
      glDeleteTextures(1, &self->flutter_texture);
    }
    self->flutter_texture = 0;

    glGenTextures(1, &self->flutter_texture);
    glBindTexture(GL_TEXTURE_2D, self->flutter_texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    image_target_texture_2d_oes()(GL_TEXTURE_2D,
                                  static_cast<GLeglImageOES>(self->image));
    GLenum gl_error = glGetError();
    glBindTexture(GL_TEXTURE_2D, previous_binding);

    if (gl_error != GL_NO_ERROR) {
      g_mutex_unlock(&self->mutex);
      g_set_error(error, g_quark_from_static_string("flutter_angle"), 2,
                  "flutter_angle: glEGLImageTargetTexture2DOES failed: 0x%x",
                  gl_error);
      return FALSE;
    }

    self->flutter_context = context;
    self->bound_generation = self->generation;
  }

  *target = GL_TEXTURE_2D;
  *name = self->flutter_texture;
  *width = self->width;
  *height = self->height;

  g_mutex_unlock(&self->mutex);
  return TRUE;
}

static void fl_angle_texture_gl_finalize(GObject* object) {
  FlAngleTextureGL* self = FL_ANGLE_TEXTURE_GL(object);

  // The Flutter side texture can only be deleted inside Flutter's context.
  // That is the case if the engine drops its last reference on the raster
  // thread; otherwise one texture name is leaked (its storage is still freed
  // together with the EGLImage).
  if (self->flutter_texture != 0 &&
      eglGetCurrentContext() == self->flutter_context) {
    glDeleteTextures(1, &self->flutter_texture);
  }
  destroy_image(self->display, self->image);
  self->image = EGL_NO_IMAGE_KHR;
  g_mutex_clear(&self->mutex);

  G_OBJECT_CLASS(fl_angle_texture_gl_parent_class)->finalize(object);
}

static void fl_angle_texture_gl_class_init(FlAngleTextureGLClass* klass) {
  G_OBJECT_CLASS(klass)->finalize = fl_angle_texture_gl_finalize;
  FL_TEXTURE_GL_CLASS(klass)->populate = fl_angle_texture_gl_populate;
}

static void fl_angle_texture_gl_init(FlAngleTextureGL* self) {
  g_mutex_init(&self->mutex);
  self->image = EGL_NO_IMAGE_KHR;
  self->flutter_context = EGL_NO_CONTEXT;
}

FlAngleTextureGL* fl_angle_texture_gl_new(EGLDisplay display) {
  FlAngleTextureGL* self = FL_ANGLE_TEXTURE_GL(
      g_object_new(fl_angle_texture_gl_get_type(), nullptr));
  self->display = display;
  return self;
}

void fl_angle_texture_gl_set_image(FlAngleTextureGL* self,
                                   EGLImageKHR image,
                                   uint32_t width,
                                   uint32_t height) {
  g_return_if_fail(FL_IS_ANGLE_TEXTURE_GL(self));

  g_mutex_lock(&self->mutex);
  EGLImageKHR old_image = self->image;
  self->image = image;
  self->width = width;
  self->height = height;
  self->generation++;
  g_mutex_unlock(&self->mutex);

  // Safe: the raster thread only touches the image under the mutex, and a
  // texture already bound to the old image keeps its storage alive.
  destroy_image(self->display, old_image);
}
