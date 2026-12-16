import 'package:flutter_angle/flutter_angle.dart';
import 'dart:ffi';
import 'package:ffi/ffi.dart';

class AngleLinux {
  final LibOpenGLES rawOpenGl;
  AngleLinux(this.rawOpenGl);
  // Linux: reads the bound framebuffer back and hands it to Flutter as pixels
  // (see flutterAngleLinuxCapture in the Linux plugin).
  late final int Function(int, int, int) _linuxCapture = DynamicLibrary.process()
      .lookupFunction<Int64 Function(Int64, Int64, Int64), int Function(int, int, int)>('flutterAngleLinuxCapture');

  // Samples of the Linux render target; resolved before the readback.
  static const int _linuxSamples = 4;
  // textureId -> [framebuffer, colour texture] the frame is resolved into.
  final Map<int, List<int>> _linuxResolve = {};

  int createColorBuffer(int width, int height) {
    final Pointer<Uint32> id = calloc();
    rawOpenGl.glGenRenderbuffers(1, id.cast());
    final int value = id.value;
    calloc.free(id);
    rawOpenGl.glBindRenderbuffer(GL_RENDERBUFFER, value);
    rawOpenGl.glRenderbufferStorageMultisample(GL_RENDERBUFFER, _linuxSamples, GL_RGBA8, width, height);
    rawOpenGl.glBindRenderbuffer(GL_RENDERBUFFER, 0);
    return value;
  }

  void deleteColorBuffer(int id) {
    if (id == 0) return;
    final Pointer<Uint32> ptr = calloc();
    ptr.value = id;
    rawOpenGl.glDeleteBuffersPointer(1, ptr);
    calloc.free(ptr);
  }

  // Leaves the resolve framebuffer bound.
  void createResolve(int textureId, int width, int height) {
    final Pointer<Uint32> fbo = calloc();
    rawOpenGl.glGenFramebuffers(1, fbo);
    final int fboId = fbo.value;
    calloc.free(fbo);
    final int color = createColorTexture(width, height);
    rawOpenGl.glBindFramebuffer(GL_FRAMEBUFFER, fboId);
    rawOpenGl.glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color, 0);
    _linuxResolve[textureId] = [fboId, color];
  }

  void deleteResolve(int textureId) {
    final resolve = _linuxResolve.remove(textureId);
    if (resolve == null) return;
    deleteColorTexture(resolve[1]);
    final Pointer<Uint32> fbo = calloc();
    fbo.value = resolve[0];
    rawOpenGl.glDeleteFramebuffersPointer(1, fbo);
    calloc.free(fbo);
  }

  // Resolves the multisampled frame and hands its pixels to Flutter.
  void resolveAndCapture(FlutterAngleTexture texture) {
    final resolve = _linuxResolve[texture.textureId];
    if (resolve == null) return;
    final int width = (texture.options.width*texture.options.dpr).toInt();
    final int height = (texture.options.height*texture.options.dpr).toInt();
    // A scissor would clip the blit; restore it for the renderer's state cache.
    final bool scissor = rawOpenGl.glIsEnabled(GL_SCISSOR_TEST) != 0;
    if (scissor) rawOpenGl.glDisable(GL_SCISSOR_TEST);
    rawOpenGl.glBindFramebuffer(GL_READ_FRAMEBUFFER, texture.fboId);
    rawOpenGl.glBindFramebuffer(GL_DRAW_FRAMEBUFFER, resolve[0]);
    rawOpenGl.glBlitFramebuffer(0, 0, width, height, 0, 0, width, height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    if (scissor) rawOpenGl.glEnable(GL_SCISSOR_TEST);
    rawOpenGl.glBindFramebuffer(GL_FRAMEBUFFER, resolve[0]);
    _linuxCapture(texture.textureId, width, height);
  }

  int createColorTexture(int width, int height) {
    final Pointer<Uint32> id = calloc();
    rawOpenGl.glGenTextures(1, id);
    final int value = id.value;
    calloc.free(id);
    rawOpenGl.glBindTexture(GL_TEXTURE_2D, value);
    rawOpenGl.glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, null);
    rawOpenGl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    rawOpenGl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    return value;
  }

  void deleteColorTexture(int id) {
    if (id == 0) return;
    final Pointer<Uint32> ptr = calloc();
    ptr.value = id;
    rawOpenGl.glDeleteTexturesPointer(1, ptr);
    calloc.free(ptr);
  }
}