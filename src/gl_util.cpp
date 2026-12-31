#include "gl_util.h"

namespace llock {

static GLuint compile(GLenum type, const char *src, std::string &err) {
  GLuint s = glCreateShader(type);
  if (!s) {
    err += "glCreateShader failed";
    return 0;
  }
  glShaderSource(s, 1, &src, nullptr);
  glCompileShader(s);
  GLint ok = 0;
  glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
  if (!ok) {
    char log[1024] = {};
    glGetShaderInfoLog(s, sizeof log, nullptr, log);
    err += log;
    glDeleteShader(s);
    return 0;
  }
  return s;
}

GLuint buildProgram(const char *vs, const char *fs, std::string &err) {
  GLuint v = compile(GL_VERTEX_SHADER, vs, err);
  GLuint f = compile(GL_FRAGMENT_SHADER, fs, err);
  if (!v || !f) {
    if (v)
      glDeleteShader(v);
    if (f)
      glDeleteShader(f);
    return 0;
  }
  GLuint p = glCreateProgram();
  if (!p) {
    glDeleteShader(v);
    glDeleteShader(f);
    err += "glCreateProgram failed";
    return 0;
  }
  glAttachShader(p, v);
  glAttachShader(p, f);
  glLinkProgram(p);
  glDeleteShader(v);
  glDeleteShader(f);
  GLint ok = 0;
  glGetProgramiv(p, GL_LINK_STATUS, &ok);
  if (!ok) {
    char log[1024] = {};
    glGetProgramInfoLog(p, sizeof log, nullptr, log);
    err += log;
    glDeleteProgram(p);
    return 0;
  }
  return p;
}

bool RenderTarget::create(int width, int height) {
  destroy();
  if (width <= 0 || height <= 0 || width > 16384 || height > 16384)
    return false;
  w = width;
  h = height;
  glGenTextures(1, &tex);
  glGenFramebuffers(1, &fbo);
  if (!tex || !fbo) {
    destroy();
    return false;
  }
  glBindTexture(GL_TEXTURE_2D, tex);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
  bool ok = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  if (!ok)
    destroy();
  return ok;
}

void RenderTarget::destroy() {
  if (fbo)
    glDeleteFramebuffers(1, &fbo);
  if (tex)
    glDeleteTextures(1, &tex);
  fbo = tex = 0;
  w = h = 0;
}

} // namespace llock
