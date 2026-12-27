#pragma once
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>

#include <string>

namespace llock {

// Compiles and links a program; returns 0 and fills `err` on failure.
GLuint buildProgram(const char *vs, const char *fs, std::string &err);

struct RenderTarget {
  GLuint fbo = 0, tex = 0;
  int w = 0, h = 0;
  bool create(int width, int height);
  void destroy();
};

} // namespace llock
