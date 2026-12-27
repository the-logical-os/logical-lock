#include "renderer.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "shapes.h"
#include "text_raster.h"

namespace llock {

// ------------------------------------------------------------------ shaders
static const char *kVS = R"(#version 300 es
precision highp float;
uniform vec4 uRect;   // x, y, w, h in device px (top-left origin)
uniform vec2 uRes;
uniform float uFlip;  // 1 when rendering into an FBO so texel row 0 == top
out vec2 vUv;
out vec2 vLocal;
void main() {
  vec2 c = vec2(float(gl_VertexID & 1), float((gl_VertexID >> 1) & 1));
  vUv = c;
  vLocal = c * uRect.zw;
  vec2 px = uRect.xy + vLocal;
  vec2 ndc = px / uRes * 2.0 - 1.0;
  ndc.y = mix(-ndc.y, ndc.y, uFlip);
  gl_Position = vec4(ndc, 0.0, 1.0);
}
)";

static const char *kCopyFS = R"(#version 300 es
precision mediump float;
uniform sampler2D uTex;
uniform vec2 uCover;
in vec2 vUv;
out vec4 o;
void main() { o = vec4(texture(uTex, (vUv - 0.5) * uCover + 0.5).rgb, 1.0); }
)";

// Dual Kawase (ARM, SIGGRAPH 2015) down / up kernels.
static const char *kDownFS = R"(#version 300 es
precision mediump float;
uniform sampler2D uTex;
uniform vec2 uHalfPixel;
uniform float uOffset;
in vec2 vUv;
out vec4 o;
void main() {
  vec2 hp = uHalfPixel * uOffset;
  vec4 s = texture(uTex, vUv) * 4.0;
  s += texture(uTex, vUv - hp);
  s += texture(uTex, vUv + hp);
  s += texture(uTex, vUv + vec2(hp.x, -hp.y));
  s += texture(uTex, vUv - vec2(hp.x, -hp.y));
  o = s / 8.0;
}
)";

static const char *kUpFS = R"(#version 300 es
precision mediump float;
uniform sampler2D uTex;
uniform vec2 uHalfPixel;
uniform float uOffset;
in vec2 vUv;
out vec4 o;
void main() {
  vec2 hp = uHalfPixel * uOffset;
  vec4 s = texture(uTex, vUv + vec2(-hp.x * 2.0, 0.0));
  s += texture(uTex, vUv + vec2(-hp.x, hp.y)) * 2.0;
  s += texture(uTex, vUv + vec2(0.0, hp.y * 2.0));
  s += texture(uTex, vUv + vec2(hp.x, hp.y)) * 2.0;
  s += texture(uTex, vUv + vec2(hp.x * 2.0, 0.0));
  s += texture(uTex, vUv + vec2(hp.x, -hp.y)) * 2.0;
  s += texture(uTex, vUv + vec2(0.0, -hp.y * 2.0));
  s += texture(uTex, vUv + vec2(-hp.x, -hp.y)) * 2.0;
  o = s / 12.0;
}
)";

static const char *kCompositeFS = R"(#version 300 es
precision highp float;
uniform sampler2D uWall;
uniform sampler2D uBlur;
uniform vec2 uCover;
uniform float uZoom;
uniform float uBlurAmt;
uniform float uHasWall;
uniform vec4 uScrim;    // rgb + alpha
uniform vec3 uBase;     // fallback colour
uniform float uVignette;
uniform vec2 uRes;
in vec2 vUv;
out vec4 o;
void main() {
  vec2 c = (vUv - 0.5) / uZoom + 0.5;
  vec3 sharp = texture(uWall, (c - 0.5) * uCover + 0.5).rgb;
  vec3 blur = texture(uBlur, c).rgb;
  vec3 col = mix(uBase, mix(sharp, blur, uBlurAmt), uHasWall);
  col = mix(col, uScrim.rgb, uScrim.a);
  vec2 d = (vUv - 0.5) * vec2(uRes.x / uRes.y, 1.0);
  float v = smoothstep(0.30, 1.05, length(d));
  col *= 1.0 - uVignette * v;
  o = vec4(col, 1.0);
}
)";

static const char *kTextFS = R"(#version 300 es
precision mediump float;
uniform sampler2D uTex;
uniform vec4 uColor;
in vec2 vUv;
out vec4 o;
void main() {
  float a = texture(uTex, vUv).r * uColor.a;
  o = vec4(uColor.rgb * a, a);
}
)";

static const char *kRRectFS = R"(#version 300 es
precision highp float;
uniform vec4 uBox;       // centre.xy, half-size.xy (quad-local px)
uniform float uRadius;
uniform vec4 uFill;
uniform vec4 uBorder;
uniform float uBorderW;
uniform vec4 uGlow;
uniform float uGlowSigma;
uniform float uAlpha;
in vec2 vLocal;
out vec4 o;
float sdRoundBox(vec2 p, vec2 b, float r) {
  vec2 q = abs(p) - b + r;
  return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;
}
void main() {
  float d = sdRoundBox(vLocal - uBox.xy, uBox.zw, uRadius);
  float aa = max(fwidth(d), 1e-4);
  float fillA = clamp(0.5 - d / aa, 0.0, 1.0) * uFill.a;
  float ringD = abs(d + uBorderW * 0.5) - uBorderW * 0.5;
  float ringA = clamp(0.5 - ringD / aa, 0.0, 1.0) * uBorder.a * step(0.01, uBorderW);
  float g = exp(-max(d, 0.0) / uGlowSigma) * uGlow.a;
  vec4 col = vec4(uGlow.rgb * g, g);
  col = vec4(uFill.rgb * fillA, fillA) + col * (1.0 - fillA);
  vec4 b = vec4(uBorder.rgb * ringA, ringA);
  col = b + col * (1.0 - b.a);
  o = col * uAlpha;
}
)";

// Polar-radius shape functions: mirror of shapes.cpp.
static const char *kShapesFS = R"(#version 300 es
precision highp float;
#define MAXN 32
uniform int uN;
uniform vec4 uA[MAXN];  // cx, cy, size(px), rotation
uniform vec4 uB[MAXN];  // shapeA, shapeB, morph, alpha
uniform vec4 uC[MAXN];  // error mix, unused...
uniform vec4 uColor;
uniform vec4 uErr;
uniform float uAlpha;
in vec2 vLocal;
out vec4 o;
const float PI = 3.14159265;
float sq(float t, float n) {
  float c = abs(cos(t)), s = abs(sin(t));
  return pow(pow(c, n) + pow(s, n), -1.0 / n);
}
float polyR(float t, float n, float rnd) {
  float seg = 2.0 * PI / n;
  float a = mod(t + seg * 0.5, seg) - seg * 0.5;
  float p = cos(PI / n) / cos(a);
  return p + (1.0 - p) * rnd;
}
float shapeR(int id, float t) {
  if (id == 1) return sq(t, 4.0) / 1.19;
  if (id == 2) return 0.86 + 0.14 * cos(12.0 * t);
  if (id == 3) return 0.92 + 0.08 * cos(9.0 * t);
  if (id == 4) return 0.74 + 0.26 * cos(4.0 * t);
  if (id == 5) return 0.78 + 0.22 * cos(8.0 * t);
  if (id == 6) return polyR(t + PI * 0.5 + 6.2831853 * 4.0, 5.0, 0.45) * 0.95;
  if (id == 7) return sq(t - 0.45, 3.2) / 1.22;
  return 1.0;
}
void main() {
  vec4 acc = vec4(0.0);
  for (int i = 0; i < MAXN; ++i) {
    float on = float(i < uN);
    vec2 p = vLocal - uA[i].xy;
    float cr = cos(uA[i].w), sr = sin(uA[i].w);
    p = vec2(cr * p.x + sr * p.y, -sr * p.x + cr * p.y);
    float t = atan(p.y, p.x);
    float r = length(p);
    float R = mix(shapeR(int(uB[i].x + 0.5), t), shapeR(int(uB[i].y + 0.5), t),
                  clamp(uB[i].z, 0.0, 1.0)) * uA[i].z * 0.5;
    float d = r - R;
    float aa = max(fwidth(d), 1e-4);
    float cov = clamp(0.5 - d / aa, 0.0, 1.0) * uB[i].w * on;
    vec3 col = mix(uColor.rgb, uErr.rgb, clamp(uC[i].x, 0.0, 1.0));
    acc = vec4(col * cov, cov) + acc * (1.0 - cov);
  }
  o = acc * uAlpha;
}
)";

// ------------------------------------------------------------------ helpers
void OutputGL::destroy() {
  for (auto &l : lvl)
    l.destroy();
  for (TextTex *t : {&clock, &date, &status}) {
    if (t->tex)
      glDeleteTextures(1, &t->tex);
    *t = TextTex{};
  }
  levels = 0;
  sizeW = sizeH = 0;
}

Renderer::~Renderer() { shutdown(); }

void Renderer::shutdown() {
  if (dpy_ == EGL_NO_DISPLAY)
    return;
  std::fprintf(stderr, "logical-lock: teardown: releasing EGL context/display\n");
  eglMakeCurrent(dpy_, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
  if (ctx_ != EGL_NO_CONTEXT)
    eglDestroyContext(dpy_, ctx_);
  ctx_ = EGL_NO_CONTEXT;
  eglTerminate(dpy_);
  dpy_ = EGL_NO_DISPLAY;
  ready_ = false;
}

bool Renderer::init(wl_display *wl, std::string &err) {
  auto getPlatformDisplay = reinterpret_cast<PFNEGLGETPLATFORMDISPLAYEXTPROC>(
      eglGetProcAddress("eglGetPlatformDisplayEXT"));
  if (getPlatformDisplay)
    dpy_ = getPlatformDisplay(EGL_PLATFORM_WAYLAND_KHR, wl, nullptr);
  if (dpy_ == EGL_NO_DISPLAY)
    dpy_ = eglGetDisplay(reinterpret_cast<EGLNativeDisplayType>(wl));
  if (dpy_ == EGL_NO_DISPLAY) {
    err = "eglGetDisplay failed";
    return false;
  }
  EGLint major, minor;
  std::fprintf(stderr, "logical-lock: EGL display acquired\n");
  if (!eglInitialize(dpy_, &major, &minor)) {
    err = "eglInitialize failed (0x" + std::to_string(eglGetError()) + ")";
    return false;
  }
  if (!eglBindAPI(EGL_OPENGL_ES_API)) {
    err = "EGL: OpenGL ES API unavailable";
    return false;
  }
  const EGLint cfgAttr[] = {EGL_SURFACE_TYPE,    EGL_WINDOW_BIT,
                            EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
                            EGL_RED_SIZE,        8,
                            EGL_GREEN_SIZE,      8,
                            EGL_BLUE_SIZE,       8,
                            EGL_ALPHA_SIZE,      0,
                            EGL_NONE};
  EGLint n = 0;
  if (!eglChooseConfig(dpy_, cfgAttr, &cfg_, 1, &n) || n < 1) {
    err = "EGL: no GLES3-capable window config";
    return false;
  }
  const EGLint ctxAttr[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 0,
                            EGL_NONE};
  ctx_ = eglCreateContext(dpy_, cfg_, EGL_NO_CONTEXT, ctxAttr);
  if (ctx_ == EGL_NO_CONTEXT) {
    err = "EGL: cannot create an OpenGL ES 3.0 context (0x" + std::to_string(eglGetError()) +
          ")";
    return false;
  }
  std::fprintf(stderr, "logical-lock: EGL %d.%d initialised, GLES3 context created\n", major, minor);
  // Try to validate GLES + shaders now (before we take the session lock).
  if (eglMakeCurrent(dpy_, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx_)) {
    if (!ensureReady(err))
      return false;
  }
  return true;
}

bool Renderer::ensureReady(std::string &err) {
  if (ready_)
    return true;
  const char *ver = reinterpret_cast<const char *>(glGetString(GL_VERSION));
  if (!ver || !std::strstr(ver, "OpenGL ES 3")) {
    err = std::string("GLES 3.0 not available (GL_VERSION=") + (ver ? ver : "null") + ")";
    return false;
  }
  struct P {
    GLuint *dst;
    const char *fs;
    const char *name;
  } progs[] = {{&pCopy_, kCopyFS, "copy"},      {&pDown_, kDownFS, "down"},
               {&pUp_, kUpFS, "up"},            {&pComp_, kCompositeFS, "composite"},
               {&pText_, kTextFS, "text"},      {&pRRect_, kRRectFS, "rrect"},
               {&pShapes_, kShapesFS, "shapes"}};
  for (auto &p : progs) {
    std::string e;
    *p.dst = buildProgram(kVS, p.fs, e);
    if (!*p.dst) {
      err = std::string("shader '") + p.name + "' failed: " + e;
      return false;
    }
  }
  std::fprintf(stderr, "logical-lock: GL ready: %s / %s\n", ver,
               reinterpret_cast<const char *>(glGetString(GL_RENDERER)));
  glGenVertexArrays(1, &vao_);
  glBindVertexArray(vao_);
  ready_ = true;
  return true;
}

EGLSurface Renderer::createSurface(wl_egl_window *win) {
  return eglCreateWindowSurface(dpy_, cfg_, reinterpret_cast<EGLNativeWindowType>(win),
                                nullptr);
}
void Renderer::destroySurface(EGLSurface s) {
  if (s != EGL_NO_SURFACE && dpy_ != EGL_NO_DISPLAY)
    eglDestroySurface(dpy_, s);
}
bool Renderer::makeCurrent(EGLSurface s) {
  if (dpy_ == EGL_NO_DISPLAY)
    return false;
  if (!eglMakeCurrent(dpy_, s, s, ctx_))
    return false;
  eglSwapInterval(dpy_, 0); // pacing comes from wl_surface.frame callbacks
  return true;
}
void Renderer::swap(EGLSurface s) {
  if (dpy_ != EGL_NO_DISPLAY && !eglSwapBuffers(dpy_, s))
    std::fprintf(stderr, "logical-lock: eglSwapBuffers failed (0x%x)\n", eglGetError());
}

void Renderer::setWallpaper(std::vector<uint8_t> &&rgba, int w, int h) {
  pendingWall_ = std::move(rgba);
  wallW_ = w;
  wallH_ = h;
  ++wallGen_;
}

void Renderer::uploadWallpaper() {
  if (pendingWall_.empty())
    return;
  if (!wallTex_)
    glGenTextures(1, &wallTex_);
  glBindTexture(GL_TEXTURE_2D, wallTex_);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, wallW_, wallH_, 0, GL_RGBA, GL_UNSIGNED_BYTE,
               pendingWall_.data());
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  pendingWall_.clear();
  pendingWall_.shrink_to_fit();
}

static void setU1(GLuint p, const char *n, float v) { glUniform1f(glGetUniformLocation(p, n), v); }
static void setU2(GLuint p, const char *n, float a, float b) {
  glUniform2f(glGetUniformLocation(p, n), a, b);
}
static void setU4(GLuint p, const char *n, float a, float b, float c, float d) {
  glUniform4f(glGetUniformLocation(p, n), a, b, c, d);
}
static void setUC(GLuint p, const char *n, Rgba c, float aMul = 1.f) {
  glUniform4f(glGetUniformLocation(p, n), c.r, c.g, c.b, c.a * aMul);
}

void Renderer::drawQuad(GLuint prog, float x, float y, float w, float h, int W, int H,
                        bool flip) {
  glUseProgram(prog);
  setU4(prog, "uRect", x, y, w, h);
  setU2(prog, "uRes", float(W), float(H));
  setU1(prog, "uFlip", flip ? 1.f : 0.f);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

static void coverFor(int iw, int ih, int W, int H, float &cx, float &cy) {
  float ia = float(iw) / float(ih), sa = float(W) / float(H);
  if (ia > sa) {
    cx = sa / ia;
    cy = 1.f;
  } else {
    cx = 1.f;
    cy = ia / sa;
  }
}

void Renderer::buildBlur(OutputGL &out, int W, int H, float scale) {
  int levels = scale >= 1.75f ? 5 : 4;
  int bw = std::max(2, W / 2), bh = std::max(2, H / 2);
  for (int i = 0; i <= levels; ++i)
    out.lvl[i].create(std::max(1, bw >> i), std::max(1, bh >> i));
  out.levels = levels;

  glDisable(GL_BLEND);
  float cx, cy;
  coverFor(wallW_, wallH_, W, H, cx, cy);
  // Level 0: cover-fit copy of the wallpaper at half resolution.
  glBindFramebuffer(GL_FRAMEBUFFER, out.lvl[0].fbo);
  glViewport(0, 0, out.lvl[0].w, out.lvl[0].h);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, wallTex_);
  glUseProgram(pCopy_);
  glUniform1i(glGetUniformLocation(pCopy_, "uTex"), 0);
  setU2(pCopy_, "uCover", cx, cy);
  drawQuad(pCopy_, 0, 0, float(out.lvl[0].w), float(out.lvl[0].h), out.lvl[0].w,
           out.lvl[0].h, true);
  // Downsample chain.
  for (int i = 1; i <= levels; ++i) {
    auto &dst = out.lvl[i];
    glBindFramebuffer(GL_FRAMEBUFFER, dst.fbo);
    glViewport(0, 0, dst.w, dst.h);
    glBindTexture(GL_TEXTURE_2D, out.lvl[i - 1].tex);
    glUseProgram(pDown_);
    glUniform1i(glGetUniformLocation(pDown_, "uTex"), 0);
    setU2(pDown_, "uHalfPixel", 0.5f / dst.w, 0.5f / dst.h);
    setU1(pDown_, "uOffset", 1.0f);
    drawQuad(pDown_, 0, 0, float(dst.w), float(dst.h), dst.w, dst.h, true);
  }
  // Upsample chain.
  for (int i = levels - 1; i >= 0; --i) {
    auto &dst = out.lvl[i];
    glBindFramebuffer(GL_FRAMEBUFFER, dst.fbo);
    glViewport(0, 0, dst.w, dst.h);
    glBindTexture(GL_TEXTURE_2D, out.lvl[i + 1].tex);
    glUseProgram(pUp_);
    glUniform1i(glGetUniformLocation(pUp_, "uTex"), 0);
    setU2(pUp_, "uHalfPixel", 0.5f / dst.w, 0.5f / dst.h);
    setU1(pUp_, "uOffset", 1.0f);
    drawQuad(pUp_, 0, 0, float(dst.w), float(dst.h), dst.w, dst.h, true);
  }
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  out.sizeW = W;
  out.sizeH = H;
  out.blurGeneration = wallGen_;
}

void Renderer::updateText(TextTex &t, const std::string &text, const FontSpec &fs) {
  std::string key = fontKey(text, fs);
  if (key == t.key)
    return;
  t.key = key;
  TextBitmap bm = rasterizeText(text, fs);
  t.w = bm.w;
  t.h = bm.h;
  if (bm.empty())
    return;
  if (!t.tex)
    glGenTextures(1, &t.tex);
  glBindTexture(GL_TEXTURE_2D, t.tex);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, bm.w, bm.h, 0, GL_RED, GL_UNSIGNED_BYTE,
               bm.alpha.data());
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}

namespace {
struct Xform {
  float cx, cy, s, ty;
  void rect(float x, float y, float w, float h, float &ox, float &oy, float &ow,
            float &oh) const {
    ox = cx + (x - cx) * s;
    oy = cy + (y - cy) * s + ty;
    ow = w * s;
    oh = h * s;
  }
};
} // namespace

static void blit(GLuint prog, const TextTex &t, float x, float y, Xform xf, Rgba c,
                 float alpha, int W, int H, GLuint vao) {
  if (!t.tex || alpha <= 0.003f)
    return;
  float rx, ry, rw, rh;
  xf.rect(x, y, float(t.w), float(t.h), rx, ry, rw, rh);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, t.tex);
  glUseProgram(prog);
  glUniform1i(glGetUniformLocation(prog, "uTex"), 0);
  setUC(prog, "uColor", c, alpha);
  setU4(prog, "uRect", rx, ry, rw, rh);
  setU2(prog, "uRes", float(W), float(H));
  setU1(prog, "uFlip", 0.f);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  (void)vao;
}

void Renderer::render(OutputGL &out, int W, int H, float scale, const FrameInfo &fi) {
  const Scene &S = *fi.scene;
  const Palette &pal = *fi.pal;
  const LockConfig &cfg = *fi.cfg;

  if (!pendingWall_.empty())
    uploadWallpaper();
  const bool hasWall = wallTex_ != 0 && wallW_ > 0;
  if (hasWall && (out.sizeW != W || out.sizeH != H || out.blurGeneration != wallGen_))
    buildBlur(out, W, H, scale);

  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glViewport(0, 0, W, H);
  glDisable(GL_BLEND);

  // ---- background composite ----
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, hasWall ? wallTex_ : 0);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, (hasWall && out.levels) ? out.lvl[0].tex : 0);
  glUseProgram(pComp_);
  glUniform1i(glGetUniformLocation(pComp_, "uWall"), 0);
  glUniform1i(glGetUniformLocation(pComp_, "uBlur"), 1);
  float cx = 1, cy = 1;
  if (hasWall)
    coverFor(wallW_, wallH_, W, H, cx, cy);
  setU2(pComp_, "uCover", cx, cy);
  setU1(pComp_, "uZoom", S.zoom());
  setU1(pComp_, "uBlurAmt", S.blurAmount());
  setU1(pComp_, "uHasWall", hasWall ? 1.f : 0.f);
  setU4(pComp_, "uScrim", pal.surface.r, pal.surface.g, pal.surface.b, S.scrimAlpha());
  glUniform3f(glGetUniformLocation(pComp_, "uBase"), pal.background.r, pal.background.g,
              pal.background.b);
  setU1(pComp_, "uVignette", 0.55f * std::max(S.scrimAlpha() / 0.34f, 0.f));
  setU2(pComp_, "uRes", float(W), float(H));
  drawQuad(pComp_, 0, 0, float(W), float(H), W, H, false);
  glActiveTexture(GL_TEXTURE0);

  glEnable(GL_BLEND);
  glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA); // premultiplied

  // ---- clock + date ----
  const float Hf = float(H), Wf = float(W);
  const float sz = float(cfg.clockSize);
  FontSpec cf;
  cf.family = cfg.clockFont;
  cf.variable = cfg.variableAxes;
  cf.center = true;
  FontSpec df = cf;
  df.center = false;
  df.weight = 500;
  df.width = 0;
  df.round = -1;
  float clockPx = 0, datePx = 0.027f * Hf;
  switch (cfg.clockStyle) {
  case ClockStyle::StackedBold:
    clockPx = 0.25f * Hf * sz;
    cf.weight = cfg.clockWeight ? cfg.clockWeight : 800;
    cf.width = cfg.clockWidth ? cfg.clockWidth : 110;
    cf.lineSpacing = 0.78;
    break;
  case ClockStyle::CompactSide:
    clockPx = 0.19f * Hf * sz;
    cf.weight = cfg.clockWeight ? cfg.clockWeight : 700;
    cf.width = cfg.clockWidth ? cfg.clockWidth : 100;
    datePx = 0.034f * Hf;
    df.weight = 600;
    break;
  case ClockStyle::TallCondensed:
    clockPx = 0.40f * Hf * sz;
    cf.weight = cfg.clockWeight ? cfg.clockWeight : 750;
    cf.width = cfg.clockWidth ? cfg.clockWidth : 42;
    break;
  }
  cf.round = cfg.clockRound;
  cf.px = std::max(12.f, clockPx);
  cf.tabularDigits = true;
  df.px = std::max(10.f, datePx);

  updateText(out.clock, fi.clockText, cf);
  updateText(out.date, fi.dateText, df);

  Rgba col = clockColor(pal, cfg.clockColorRole);
  Rgba dcol = pal.onSurfaceVariant;
  float alpha = S.clockAlpha();
  float gap = 0.022f * Hf;
  float blockCy;
  if (cfg.clockStyle == ClockStyle::CompactSide) {
    float totalW = out.clock.w + gap * 2.f + out.date.w;
    float left = Wf * 0.5f - totalW * 0.5f;
    blockCy = 0.36f * Hf;
    Xform xf{Wf * 0.5f, blockCy, S.clockScale(), S.clockOffsetY() * scale};
    blit(pText_, out.clock, left, blockCy - out.clock.h * 0.5f, xf, col, alpha, W, H, vao_);
    blit(pText_, out.date, left + out.clock.w + gap * 2.f, blockCy - out.date.h * 0.5f, xf,
         dcol, alpha, W, H, vao_);
  } else {
    float total = out.clock.h + gap + out.date.h;
    float top = 0.40f * Hf - total * 0.5f;
    blockCy = top + total * 0.5f;
    Xform xf{Wf * 0.5f, blockCy, S.clockScale(), S.clockOffsetY() * scale};
    blit(pText_, out.clock, Wf * 0.5f - out.clock.w * 0.5f, top, xf, col, alpha, W, H, vao_);
    blit(pText_, out.date, Wf * 0.5f - out.date.w * 0.5f, top + out.clock.h + gap, xf, dcol,
         alpha, W, H, vao_);
  }

  // ---- status row ----
  if (cfg.showStatusRow && !fi.statusText.empty()) {
    FontSpec sf;
    sf.family = cfg.clockFont;
    sf.px = std::max(10.f, 0.017f * Hf);
    sf.weight = 500;
    sf.variable = cfg.variableAxes;
    updateText(out.status, fi.statusText, sf);
    Xform xf{Wf * 0.5f, 0.95f * Hf, 1.f, 0.f};
    blit(pText_, out.status, Wf * 0.5f - out.status.w * 0.5f, 0.95f * Hf - out.status.h * 0.5f,
         xf, withAlpha(dcol, 0.85f), S.statusAlpha(), W, H, vao_);
  }

  drawPill(fi, W, H, scale);
  glDisable(GL_BLEND);
}

void Renderer::drawPill(const FrameInfo &fi, int W, int H, float scale) {
  const Scene &S = *fi.scene;
  const Palette &pal = *fi.pal;
  float alpha = S.pillAlpha();
  if (alpha <= 0.004f)
    return;

  float open = std::clamp(S.pillOpen(), 0.f, 1.15f);
  float hh = Scene::kPillHeight * scale * 0.5f * (0.45f + 0.55f * std::min(open, 1.1f));
  float hw = std::max(S.pillWidth(), hh / scale * 1.0f) * scale * 0.5f;
  float cx = float(W) * 0.5f + S.shakeX() * scale;
  float cy = float(H) * 0.83f;

  float flash = std::clamp(S.errorFlash(), 0.f, 1.f);
  Rgba border = mix(withAlpha(pal.outline, 0.45f), withAlpha(pal.error, 1.f), flash);
  Rgba glow = mix(withAlpha(pal.primary, 0.30f * std::clamp(S.glow(), 0.f, 1.f)),
                  withAlpha(pal.error, 0.55f), flash);
  float bw = (1.5f + 2.5f * flash) * scale;
  float sigma = 14.f * scale;
  float pad = sigma * 3.f;

  float qx = cx - hw - pad, qy = cy - hh - pad, qw = (hw + pad) * 2.f, qh = (hh + pad) * 2.f;
  glUseProgram(pRRect_);
  setU4(pRRect_, "uBox", qw * 0.5f, qh * 0.5f, hw, hh);
  setU1(pRRect_, "uRadius", hh);
  setUC(pRRect_, "uFill", pal.surfaceContainerHigh);
  setUC(pRRect_, "uBorder", border);
  setU1(pRRect_, "uBorderW", bw);
  setUC(pRRect_, "uGlow", glow);
  setU1(pRRect_, "uGlowSigma", sigma);
  setU1(pRRect_, "uAlpha", alpha);
  drawQuad(pRRect_, qx, qy, qw, qh, W, H, false);

  // ---- shapes ----
  const auto &slots = S.slots();
  if (slots.empty())
    return;
  constexpr int kMax = 32;
  float ua[kMax * 4] = {}, ub[kMax * 4] = {}, uc[kMax * 4] = {};
  int n = 0;
  size_t start = slots.size() > size_t(kMax) ? slots.size() - kMax : 0;
  bool ver = S.verifying();
  int liveI = 0;
  for (size_t i = start; i < slots.size() && n < kMax; ++i, ++n) {
    const CharSlot &sl = slots[i];
    float wave = ver ? std::sin(S.wavePhase() - 0.8f * float(liveI)) : 0.f;
    ++liveI;
    float size = Scene::kShapeSize * scale * std::max(sl.pop.x, 0.f) *
                 (1.f + (S.profile().morph ? 0.16f : 0.08f) * wave);
    float morph = sl.morph.x - (ver && S.profile().morph ? 0.55f * (0.5f + 0.5f * wave) : 0.f);
    float rot = sl.rot.x + (ver && S.profile().morph ? 0.35f * wave : 0.f);
    ua[n * 4 + 0] = qw * 0.5f + (sl.x.x) * scale - S.shakeX() * 0.f;
    ua[n * 4 + 1] = qh * 0.5f;
    ua[n * 4 + 2] = size;
    ua[n * 4 + 3] = rot;
    ub[n * 4 + 0] = float(sl.popShape);
    ub[n * 4 + 1] = float(sl.settleShape);
    ub[n * 4 + 2] = morph;
    ub[n * 4 + 3] = std::clamp(sl.pop.x * 2.f, 0.f, 1.f);
    uc[n * 4 + 0] = std::clamp(sl.err.x, 0.f, 1.f);
  }
  glUseProgram(pShapes_);
  glUniform1i(glGetUniformLocation(pShapes_, "uN"), n);
  glUniform4fv(glGetUniformLocation(pShapes_, "uA"), kMax, ua);
  glUniform4fv(glGetUniformLocation(pShapes_, "uB"), kMax, ub);
  glUniform4fv(glGetUniformLocation(pShapes_, "uC"), kMax, uc);
  setUC(pShapes_, "uColor", pal.primary);
  setUC(pShapes_, "uErr", pal.error);
  setU1(pShapes_, "uAlpha", alpha);
  drawQuad(pShapes_, qx, qy, qw, qh, W, H, false);
}

} // namespace llock
