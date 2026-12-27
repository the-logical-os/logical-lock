#include "renderer.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "layout.h"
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

// Premultiplied RGBA icon texture with uniform alpha.
static const char *kIconFS = R"(#version 300 es
precision mediump float;
uniform sampler2D uTex;
uniform vec4 uTint;
uniform float uAlpha;
in vec2 vUv;
out vec4 o;
void main() {
  vec4 t = texture(uTex, vUv);
  o = t * uTint * uAlpha;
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
  float g = uGlow.a > 0.0 ? exp(-max(d, 0.0) / max(uGlowSigma, 1e-3)) * uGlow.a : 0.0;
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
    float cov = clamp(0.5 - d / aa, 0.0, 1.0) * uB[i].w * on * uColor.a;
    vec3 col = mix(uColor.rgb, uErr.rgb, clamp(uC[i].x, 0.0, 1.0));
    acc = vec4(col * cov, cov) + acc * (1.0 - cov);
  }
  o = acc * uAlpha;
}
)";


static const char *kDialFS = R"(#version 300 es
precision highp float;
uniform vec2 uCenter;
uniform float uR;
uniform float uHourAng;
uniform float uMinAng;
uniform int uPass;
uniform vec4 uBodyCol;
uniform vec4 uBorderCol;
uniform vec4 uTickCol;
uniform vec4 uHourCol;
uniform vec4 uMinCol;
uniform float uAlpha;
in vec2 vLocal;
out vec4 o;
const float PI = 3.14159265;

float sdSeg(vec2 p, vec2 a, vec2 b, float r) {
  vec2 pa = p - a, ba = b - a;
  float h = clamp(dot(pa, ba) / max(dot(ba, ba), 1e-6), 0.0, 1.0);
  return length(pa - ba * h) - r;
}

void main() {
  vec2 p = vLocal - uCenter;
  vec4 acc = vec4(0.0);

  if (uPass == 0) {
    float t = atan(p.y, p.x);
    float r = length(p);
    // Плавный M3 Expressive 12-лепестковый scalloped circle (мягкая волна 3.8%)
    float R = uR * (0.962 + 0.038 * cos(12.0 * t));
    float d = r - R;
    float aa = max(fwidth(d), 1e-4);

    // Мягкая тень (elevation), без жёсткой обводки
    float sh = exp(-max(d, 0.0) * 0.09) * 0.24 * step(0.0, d);
    acc = vec4(0.0, 0.0, 0.0, sh);

    // Плотный непрозрачный тональный контейнер (primaryContainer)
    float bodyCov = clamp(0.5 - d / aa, 0.0, 1.0);
    float aBody = bodyCov * uBodyCol.a;
    acc = vec4(uBodyCol.rgb * aBody, aBody) + acc * (1.0 - aBody);

    // Аккуратные минималистичные часовые точки (12 штук)
    float seg = 2.0 * PI / 12.0;
    float aLoc = mod(t + seg * 0.5, seg) - seg * 0.5;
    vec2 tp = vec2(r * cos(aLoc), r * sin(aLoc));
    float dt = length(tp - vec2(uR * 0.82, 0.0)) - uR * 0.014;
    float tCov = clamp(0.5 - dt / max(fwidth(dt), 1e-4), 0.0, 1.0) * bodyCov;
    float aTick = tCov * uTickCol.a;
    acc = vec4(uTickCol.rgb * aTick, aTick) + acc * (1.0 - aTick);
  } else {
    vec2 hDir = vec2(sin(uHourAng), -cos(uHourAng));
    vec2 mDir = vec2(sin(uMinAng), -cos(uMinAng));

    // Минутная стрелка (акцентный tertiary)
    float dm = sdSeg(p, -mDir * (uR * 0.05), mDir * (uR * 0.60), uR * 0.022);
    float mCov = clamp(0.5 - dm / max(fwidth(dm), 1e-4), 0.0, 1.0);
    float aM = mCov * uMinCol.a;
    acc = vec4(uMinCol.rgb * aM, aM);

    // Часовая стрелка (плотная капсула onPrimaryContainer)
    float dh = sdSeg(p, -hDir * (uR * 0.04), hDir * (uR * 0.38), uR * 0.036);
    float hCov = clamp(0.5 - dh / max(fwidth(dh), 1e-4), 0.0, 1.0);
    float aH = hCov * uHourCol.a;
    acc = vec4(uHourCol.rgb * aH, aH) + acc * (1.0 - aH);

    // Центр
    float dc = length(p) - uR * 0.048;
    float cCov = clamp(0.5 - dc / max(fwidth(dc), 1e-4), 0.0, 1.0);
    acc = vec4(uMinCol.rgb * cCov, cCov) + acc * (1.0 - cCov);
  }

  o = acc * uAlpha;
}
)";

// ------------------------------------------------------------------ helpers
void OutputGL::destroy() {
  for (auto &l : lvl)
    l.destroy();
  for (TextTex *t : {&clock, &date, &status, &user, &hint, &subBadge, &arrow,
                     &sleepIcon, &rebootIcon, &powerIcon, &notifFallback,
                     &notifMore, &notifCount}) {
    if (t->tex)
      glDeleteTextures(1, &t->tex);
    *t = TextTex{};
  }
  for (int i = 0; i < kMaxNotifs; ++i) {
    if (notifApp[i].tex)
      glDeleteTextures(1, &notifApp[i].tex);
    notifApp[i] = TextTex{};
    if (notifMeta[i].tex)
      glDeleteTextures(1, &notifMeta[i].tex);
    notifMeta[i] = TextTex{};
    if (notifIcon[i].tex)
      glDeleteTextures(1, &notifIcon[i].tex);
    notifIcon[i] = IconTex{};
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
               {&pShapes_, kShapesFS, "shapes"},
               {&pDial_, kDialFS, "dial"},
               {&pIcon_, kIconFS, "icon"}};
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

void Renderer::updateIcon(IconTex &t, const std::string &spec, int px) {
  std::string key = spec + '|' + std::to_string(px);
  if (key == t.key)
    return;
  t.key = key;
  IconBitmap bm = rasterizeAppIcon(spec, px);
  t.w = bm.w;
  t.h = bm.h;
  if (bm.empty())
    return;
  if (!t.tex)
    glGenTextures(1, &t.tex);
  glBindTexture(GL_TEXTURE_2D, t.tex);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, bm.w, bm.h, 0, GL_RGBA, GL_UNSIGNED_BYTE,
               bm.rgba.data());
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

// Solid tonal M3 surface with a soft elevation shadow (no strokes/transparency).
void Renderer::drawSolidTonal(int W, int H, float scale, float alpha, float cx, float cy,
                              float hw, float hh, float r, Rgba fill, Rgba shadow,
                              float sigma) {
  if (alpha <= 0.003f)
    return;
  float pad = std::max(sigma * 2.5f, 4.f * scale);
  float qx = cx - hw - pad, qy = cy - hh - pad;
  float qw = (hw + pad) * 2.f, qh = (hh + pad) * 2.f;
  glUseProgram(pRRect_);
  setU4(pRRect_, "uBox", qw * 0.5f, qh * 0.5f, hw, hh);
  setU1(pRRect_, "uRadius", r);
  setUC(pRRect_, "uFill", fill);
  setUC(pRRect_, "uBorder", Rgba{0, 0, 0, 0});
  setU1(pRRect_, "uBorderW", 0.f);
  setUC(pRRect_, "uGlow", shadow);
  setU1(pRRect_, "uGlowSigma", sigma);
  setU1(pRRect_, "uAlpha", alpha);
  drawQuad(pRRect_, qx, qy, qw, qh, W, H, false);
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
  setU1(pComp_, "uVignette", 0.25f * std::max(S.scrimAlpha() / 0.34f, 0.f));
  setU2(pComp_, "uRes", float(W), float(H));
  drawQuad(pComp_, 0, 0, float(W), float(H), W, H, false);
  glActiveTexture(GL_TEXTURE0);

  glEnable(GL_BLEND);
  glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA); // premultiplied

  // ---- Material 3 Expressive: Solid Tonal Surfaces + Shape Tension ----
  const float Hf = float(H), Wf = float(W);
  const float u = responsiveUnit(Hf / scale) * scale;
  const float alpha = S.clockAlpha();
  const float blockCx = Wf * 0.5f;
  const float blockCy = 0.40f * Hf;
  float dateCy = 0.f;

  if (cfg.clockStyle == ClockStyle::ExpressiveDial) {

  // 1. Hero-циферблат: плотный primaryContainer, без обводки
  const float dialR = std::clamp(Hf * 0.138f * float(cfg.clockSize), 98.f * u, 180.f * u);
  const float dPad = 24.f * scale;
  const float dqSize = (dialR + dPad) * 2.f;
  const float dqx = blockCx - dqSize * 0.5f;
  const float dqy = blockCy - dqSize * 0.5f;

  constexpr float kPi = 3.14159265f;
  float hourAng = (float(fi.hour % 12) + float(fi.minute) / 60.f) * (2.f * kPi / 12.f);
  float minAng = (float(fi.minute) + float(fi.second) / 60.f) * (2.f * kPi / 60.f);

  Rgba dialBody = withAlpha(pal.primaryContainer, 1.0f);
  Rgba tickCol = withAlpha(pal.onPrimaryContainer, 0.30f);
  Rgba hourCol = withAlpha(pal.onPrimaryContainer, 0.62f);
  Rgba minCol = withAlpha(pal.onPrimaryContainer, 0.95f);

  auto drawDialPass = [&](int pass) {
    glUseProgram(pDial_);
    setU2(pDial_, "uCenter", dqSize * 0.5f, dqSize * 0.5f);
    setU1(pDial_, "uR", dialR);
    setU1(pDial_, "uHourAng", hourAng);
    setU1(pDial_, "uMinAng", minAng);
    glUniform1i(glGetUniformLocation(pDial_, "uPass"), pass);
    setUC(pDial_, "uBodyCol", dialBody);
    setUC(pDial_, "uBorderCol", Rgba{0, 0, 0, 0});
    setUC(pDial_, "uTickCol", tickCol);
    setUC(pDial_, "uHourCol", hourCol);
    setUC(pDial_, "uMinCol", minCol);
    setU1(pDial_, "uAlpha", alpha);
    drawQuad(pDial_, dqx, dqy, dqSize, dqSize, W, H, false);
  };

  drawDialPass(0);

  // Редакционная типографика внутри циферблата: onPrimaryContainer, без белого крика
  FontSpec cf;
  cf.family = cfg.clockFont;
  cf.variable = cfg.variableAxes;
  cf.center = true;
  cf.weight = cfg.clockWeight ? cfg.clockWeight : 600;
  cf.width = cfg.clockWidth ? cfg.clockWidth : 96;
  cf.round = 0;
  cf.lineSpacing = 0.82;
  cf.px = std::max(16.f, dialR * 0.56f);
  cf.tabularDigits = true;
  updateText(out.clock, fi.clockText, cf);

  Xform xf{blockCx, blockCy, S.clockScale(), S.clockOffsetY() * scale};
  blit(pText_, out.clock, blockCx - out.clock.w * 0.5f, blockCy - out.clock.h * 0.5f, xf,
       withAlpha(pal.onPrimaryContainer, 0.55f), alpha, W, H, vao_);

  drawDialPass(1);

  // 2. Дата: плотная тональная капсула secondaryContainer (weight 500, sentence case)
  FontSpec df;
  df.family = cfg.clockFont;
  df.variable = cfg.variableAxes;
  df.weight = 500;
  df.round = -1;
  df.px = std::max(11.f, 0.0145f * Hf);
  updateText(out.date, fi.dateText, df);

  float dateHh = out.date.h * 0.5f + 8.f * u;
  float dateHw = out.date.w * 0.5f + 20.f * u;
  dateCy = blockCy + dialR + 18.f * u + dateHh;
  drawSolidTonal(W, H, scale, alpha,blockCx, dateCy, dateHw, dateHh, dateHh, withAlpha(pal.secondaryContainer, 1.0f),
            Rgba{0, 0, 0, 0.16f}, 10.f * u);
  Xform dxf{blockCx, dateCy, 1.f, S.clockOffsetY() * scale * 0.5f};
  blit(pText_, out.date, blockCx - out.date.w * 0.5f, dateCy - out.date.h * 0.5f, dxf,
       pal.onSecondaryContainer, alpha, W, H, vao_);

  } else {
    // Existing clock presets (stacked / side / tall) with M3 tonal date pill.
    const float sz = float(cfg.clockSize);
    FontSpec cf;
    cf.family = cfg.clockFont;
    cf.variable = cfg.variableAxes;
    cf.center = true;
    FontSpec ldf = cf;
    ldf.center = false;
    ldf.weight = 500;
    ldf.width = 0;
    ldf.round = -1;
    float clockPx = 0.f, datePx = 0.0145f * Hf;
    switch (cfg.clockStyle) {
    case ClockStyle::StackedBold:
      clockPx = 0.22f * Hf * sz;
      cf.weight = cfg.clockWeight ? cfg.clockWeight : 800;
      cf.width = cfg.clockWidth ? cfg.clockWidth : 110;
      cf.lineSpacing = 0.78;
      break;
    case ClockStyle::CompactSide:
      clockPx = 0.17f * Hf * sz;
      cf.weight = cfg.clockWeight ? cfg.clockWeight : 700;
      cf.width = cfg.clockWidth ? cfg.clockWidth : 100;
      datePx = 0.020f * Hf;
      ldf.weight = 600;
      break;
    case ClockStyle::TallCondensed:
      clockPx = 0.34f * Hf * sz;
      cf.weight = cfg.clockWeight ? cfg.clockWeight : 750;
      cf.width = cfg.clockWidth ? cfg.clockWidth : 42;
      break;
    default:
      break;
    }
    cf.round = cfg.clockRound;
    cf.px = std::max(12.f, clockPx);
    cf.tabularDigits = true;
    ldf.px = std::max(10.f, datePx);
    updateText(out.clock, fi.clockText, cf);
    updateText(out.date, fi.dateText, ldf);

    Xform xf{blockCx, blockCy, S.clockScale(), S.clockOffsetY() * scale};
    if (cfg.clockStyle == ClockStyle::CompactSide) {
      float gap = 0.022f * Hf;
      float totalW = out.clock.w + gap * 2.f + out.date.w;
      float left = blockCx - totalW * 0.5f;
      blit(pText_, out.clock, left, blockCy - out.clock.h * 0.5f, xf,
           clockColor(pal, cfg.clockColorRole), alpha, W, H, vao_);
      blit(pText_, out.date, left + out.clock.w + gap * 2.f,
           blockCy - out.date.h * 0.5f, xf, pal.onSurfaceVariant, alpha, W, H,
           vao_);
    } else {
      blit(pText_, out.clock, blockCx - out.clock.w * 0.5f,
           blockCy - out.clock.h * 0.5f, xf,
           clockColor(pal, cfg.clockColorRole), alpha, W, H, vao_);
      float dateHh = out.date.h * 0.5f + 8.f * u;
      float dateHw = out.date.w * 0.5f + 20.f * u;
      dateCy = blockCy + out.clock.h * 0.5f + 18.f * u + dateHh;
      drawSolidTonal(W, H, scale, alpha,blockCx, dateCy, dateHw, dateHh, dateHh,
                withAlpha(pal.secondaryContainer, 1.f), Rgba{0, 0, 0, 0.16f},
                10.f * u);
      blit(pText_, out.date, blockCx - out.date.w * 0.5f,
           dateCy - out.date.h * 0.5f, xf, pal.onSecondaryContainer, alpha, W,
           H, vao_);
    }
  }

  // Статус-бейдж появляется ТОЛЬКО при проверке или ошибке (никакого лишнего шума в покое)
  if (!fi.subBadgeText.empty()) {
    FontSpec bf;
    bf.family = cfg.clockFont;
    bf.variable = cfg.variableAxes;
    bf.weight = 500;
    bf.round = -1;
    bf.px = std::max(10.f, 0.013f * Hf);
    updateText(out.subBadge, fi.subBadgeText, bf);
    float flash = std::clamp(S.errorFlash(), 0.f, 1.f);
    float subHh = out.subBadge.h * 0.5f + 6.f * u;
    float subHw = out.subBadge.w * 0.5f + 16.f * u;
    float subCy = dateCy + 30.f * u + subHh;
    Rgba subFill = mix(pal.tertiaryContainer, pal.errorContainer, flash);
    Rgba subTxt = mix(pal.onTertiaryContainer, pal.onErrorContainer, flash);
    drawSolidTonal(W, H, scale, alpha, blockCx, subCy, subHw, subHh, subHh,
                   withAlpha(subFill, 1.0f), Rgba{0, 0, 0, 0.14f}, 8.f * u);
    Xform bxf{blockCx, subCy, 1.f, 0.f};
    blit(pText_, out.subBadge, blockCx - out.subBadge.w * 0.5f, subCy - out.subBadge.h * 0.5f,
         bxf, subTxt, alpha, W, H, vao_);
  }

  drawNotifications(out, fi, W, H, scale);
  drawPill(out, fi, W, H, scale);
  glDisable(GL_BLEND);
}

// Redacted Android-style notification stack: solid tonal cards, circular app
// icon container, app name + relative age, per-app count badge, "+N more" pill.
// Summaries and bodies are deliberately never drawn.
void Renderer::drawNotifications(OutputGL &out, const FrameInfo &fi, int W, int H,
                                 float scale) {
  const Scene &S = *fi.scene;
  const Palette &pal = *fi.pal;
  const LockConfig &cfg = *fi.cfg;
  const float alpha = S.clockAlpha();
  if (!cfg.showNotifications || cfg.maxNotifications <= 0 || alpha <= 0.004f ||
      fi.notifications.empty())
    return;

  const float Hf = float(H), Wf = float(W);
  const float u = responsiveUnit(Hf / scale) * scale;
  const size_t shown = std::min<size_t>(fi.notifications.size(),
                                        size_t(std::min(cfg.maxNotifications, 3)));
  const int extra = int(fi.notifications.size()) - int(shown);

  const float cardW = std::clamp(0.28f * Wf, 270.f * u, 420.f * u);
  const float cardHh = 36.f * u;
  const float cardR = 22.f * u;
  const float iconHh = 20.f * u;
  const float padX = 15.f * u;
  const float gap = 9.f * u;
  const float right = Wf - std::min(60.f * u, 0.03f * Wf);
  const float cx = right - cardW * 0.5f;
  const float top = 0.075f * Hf;
  const float slide = (1.f - std::clamp(S.clockIn(), 0.f, 1.f)) * 24.f * u;
  const float shadowA = 0.16f;

  FontSpec appF;
  appF.family = cfg.clockFont;
  appF.variable = cfg.variableAxes;
  appF.weight = 600;
  appF.round = -1;
  appF.px = std::clamp(0.0150f * Hf, 13.f * u, 20.f * u);

  FontSpec metaF = appF;
  metaF.weight = 400;
  metaF.px = std::clamp(0.0125f * Hf, 11.f * u, 16.f * u);

  FontSpec badgeF = metaF;
  badgeF.weight = 650;
  badgeF.px = std::clamp(0.0115f * Hf, 10.f * u, 14.f * u);

  FontSpec symF;
  symF.family = "Material Symbols Rounded";
  symF.variable = false;
  symF.weight = 400;
  symF.px = 22.f * u;

  updateText(out.notifFallback, "notifications", symF);
  glUseProgram(pText_); // keep state coherent before first tonal draw

  for (size_t i = 0; i < shown; ++i) {
    const NotifGroup &g = fi.notifications[i];
    const float cardCy = top + cardHh + float(i) * (cardHh * 2.f + gap);
    const float cardCx = cx + slide;

    // Solid surface_container card with a soft elevation shadow.
    drawSolidTonal(W, H, scale, alpha, cardCx, cardCy, cardW * 0.5f,
                   cardHh, cardR, withAlpha(pal.surfaceContainer, 1.f),
                   withAlpha(pal.shadow, shadowA), 12.f * u);

    // Circular tonal icon container (secondary_container).
    const float iconCx = cardCx - cardW * 0.5f + padX + iconHh;
    const float iconCy = cardCy;
    drawSolidTonal(W, H, scale, alpha, iconCx, iconCy, iconHh, iconHh,
                   iconHh, withAlpha(pal.secondaryContainer, 1.f),
                   withAlpha(pal.shadow, 0.f), 0.f);

    updateIcon(out.notifIcon[i], g.icon, int(std::ceil(24.f * u)));
    if (out.notifIcon[i].tex && out.notifIcon[i].w > 0) {
      const float sz = 24.f * u;
      float rx = iconCx - sz * 0.5f, ry = iconCy - sz * 0.5f;
      glActiveTexture(GL_TEXTURE0);
      glBindTexture(GL_TEXTURE_2D, out.notifIcon[i].tex);
      glUseProgram(pIcon_);
      glUniform1i(glGetUniformLocation(pIcon_, "uTex"), 0);
      setU4(pIcon_, "uTint", 1.f, 1.f, 1.f, 1.f);
      setU1(pIcon_, "uAlpha", alpha);
      setU4(pIcon_, "uRect", rx, ry, sz, sz);
      setU2(pIcon_, "uRes", Wf, Hf);
      setU1(pIcon_, "uFlip", 0.f);
      glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    } else if (out.notifFallback.tex) {
      Xform ixf{iconCx, iconCy, 1.f, 0.f};
      blit(pText_, out.notifFallback,
           iconCx - out.notifFallback.w * 0.5f,
           iconCy - out.notifFallback.h * 0.5f, ixf,
           pal.onSecondaryContainer, alpha, W, H, vao_);
    }

    // Relative time on the first line, app name on the second (both redacted).
    updateText(out.notifMeta[i], g.ageLabel, metaF);
    const float textX = iconCx + iconHh + 13.f * u;
    const float textRight = cardCx + cardW * 0.5f - padX;
    FontSpec nameF = appF;
    nameF.maxWidth = int(std::max(40.f, textRight - textX - 4.f * u));
    updateText(out.notifApp[i], g.app, nameF);

    Xform mxf{cardCx, cardCy, 1.f, 0.f};
    blit(pText_, out.notifMeta[i], textRight - out.notifMeta[i].w,
         cardCy - 13.f * u - out.notifMeta[i].h * 0.5f, mxf,
         pal.onSurfaceVariant, alpha, W, H, vao_);
    blit(pText_, out.notifApp[i], textX,
         cardCy + 9.f * u - out.notifApp[i].h * 0.5f, mxf,
         pal.onSurface, alpha, W, H, vao_);

    // Per-app count badge (primary / on_primary) when > 1.
    if (g.count > 1) {
      std::string cnt = (g.count > 9) ? "9+" : std::to_string(g.count);
      updateText(out.notifCount, cnt, badgeF);
      const float bCx = iconCx + iconHh * 0.82f;
      const float bCy = iconCy - iconHh * 0.82f;
      const float bR = 10.f * u;
      drawSolidTonal(W, H, scale, alpha, bCx, bCy, bR, bR, bR,
                     withAlpha(pal.primary, 1.f), withAlpha(pal.shadow, 0.f),
                     0.f);
      Xform bxf{bCx, bCy, 1.f, 0.f};
      blit(pText_, out.notifCount, bCx - out.notifCount.w * 0.5f,
           bCy - out.notifCount.h * 0.5f, bxf, pal.onPrimary, alpha, W, H,
           vao_);
    }
  }

  if (extra > 0) {
    FontSpec moreF = metaF;
    moreF.weight = 500;
    updateText(out.notifMore, "+" + std::to_string(extra) + " more", moreF);
    const float moreCy = top + cardHh * 2.f + float(shown) * (cardHh * 2.f + gap) +
                         14.f * u;
    const float moreHh = out.notifMore.h * 0.5f + 7.f * u;
    const float moreHw = out.notifMore.w * 0.5f + 14.f * u;
    const float moreCx = right - moreHw + slide;
    drawSolidTonal(W, H, scale, alpha, moreCx, moreCy, moreHw, moreHh,
                   moreHh, withAlpha(pal.surfaceContainerHigh, 1.f),
                   withAlpha(pal.shadow, shadowA * 0.6f), 8.f * u);
    Xform mxf{moreCx, moreCy, 1.f, 0.f};
    blit(pText_, out.notifMore, moreCx - out.notifMore.w * 0.5f,
         moreCy - out.notifMore.h * 0.5f, mxf, pal.onSurfaceVariant, alpha, W,
         H, vao_);
  }
}

void Renderer::drawPill(OutputGL &out, const FrameInfo &fi, int W, int H, float scale) {
  const Scene &S = *fi.scene;
  const Palette &pal = *fi.pal;
  const LockConfig &cfg = *fi.cfg;
  float alpha = S.clockAlpha();
  if (alpha <= 0.004f)
    return;

  const float Hf = float(H), Wf = float(W);
  const float u = responsiveUnit(Hf / scale) * scale;
  const float flash = std::clamp(S.errorFlash(), 0.f, 1.f);
  const float glowAmt = std::clamp(S.glow(), 0.f, 1.f);

  // Спокойная M3 типографика: labelLarge (weight 500) и bodyMedium (weight 400)
  FontSpec labelF;
  labelF.family = cfg.clockFont;
  labelF.variable = cfg.variableAxes;
  labelF.weight = 500;
  labelF.round = -1;
  labelF.px = std::max(11.f, 0.014f * Hf);

  FontSpec hintF = labelF;
  hintF.weight = 400;

  FontSpec arrF = labelF;
  arrF.px = std::max(12.f, 0.016f * Hf);

  FontSpec symF;
  symF.family = "Material Symbols Rounded";
  symF.variable = false;
  symF.weight = 400;
  symF.px = 17.f * u;

  updateText(out.user, fi.userText, labelF);
  updateText(out.status, fi.statusText.empty() ? "en" : fi.statusText, labelF);
  updateText(out.hint, fi.hintText, hintF);
  updateText(out.arrow, "\xE2\x86\x92", arrF);
  updateText(out.sleepIcon, "bedtime", symF);
  updateText(out.rebootIcon, "restart_alt", symF);
  updateText(out.powerIcon, "power_settings_new", symF);

  DockLayout L = makeDockLayout({Wf, Hf, u, float(out.user.w), float(out.status.w),
                                 S.pillWidth() * scale},
                                cfg, S.shakeX() * scale);
  fi.layout = L;
  const float dockCy = L.dock.cy();
  const float innerHh = u * 21.f;
  const Rgba noSh{0, 0, 0, 0};

  auto drawSolid = [&](float cx, float cy, float hw, float hh, float r, Rgba fill,
                       Rgba shadow, float sigma) {
    drawSolidTonal(W, H, scale, alpha, cx, cy, hw, hh, r, fill, shadow,
                   sigma);
  };

  // Единая плотная M3 Expressive Floating Toolbar (surfaceContainerHigh, без обводки)
  drawSolid(L.dock.cx(), dockCy, L.dock.w * 0.5f, L.dock.h * 0.5f, L.dock.h * 0.5f,
            withAlpha(pal.surfaceContainerHigh, 1.0f), Rgba{0, 0, 0, 0.24f},
            14.f * u);

  float x = L.dock.cx() - (L.dock.w - 14.f * u) * 0.5f;
  const float userW = std::max(76.f * u, out.user.w + 30.f * u);
  const float langW = std::max(42.f * u, out.status.w + 22.f * u);
  const float passW = L.password.w;

  // 1. User tonal chip (secondaryContainer)
  float userCx = x + userW * 0.5f;
  drawSolid(userCx, dockCy, userW * 0.5f, innerHh, innerHh,
            withAlpha(pal.secondaryContainer, 1.0f), noSh, 2.f * u);
  Xform uxf{userCx, dockCy, 1.f, 0.f};
  blit(pText_, out.user, userCx - out.user.w * 0.5f, dockCy - out.user.h * 0.5f, uxf,
       pal.onSecondaryContainer, alpha, W, H, vao_);
  x += userW + 7.f * u;

  // 2. Layout tonal chip (surfaceContainer — спокойный контраст, lowercase)
  float langCx = x + langW * 0.5f;
  drawSolid(langCx, dockCy, langW * 0.5f, innerHh, innerHh,
            withAlpha(pal.surfaceContainer, 1.0f), noSh, 2.f * u);
  Xform lxf{langCx, dockCy, 1.f, 0.f};
  blit(pText_, out.status, langCx - out.status.w * 0.5f, dockCy - out.status.h * 0.5f, lxf,
       pal.onSurfaceVariant, alpha, W, H, vao_);

  // 3. Recessed password field (surfaceContainerLowest -> errorContainer при ошибке)
  float passCx = L.password.cx();
  Rgba passFill = mix(pal.surfaceContainerLowest, pal.errorContainer, flash * 0.85f);
  drawSolid(passCx, dockCy, passW * 0.5f, innerHh, innerHh, withAlpha(passFill, 1.0f),
            noSh, 2.f * u);

  // 4. Expressive contrasting squircle action button (радиус 13u -> круг при вводе)
  const DockButton ids[] = {DockButton::Submit, DockButton::Sleep, DockButton::Reboot,
                            DockButton::Poweroff};
  const TextTex *icons[] = {&out.arrow, &out.sleepIcon, &out.rebootIcon,
                            &out.powerIcon};
  for (size_t bi = 0; bi < L.buttons.size() && bi < 4; ++bi) {
    const DockButton id = ids[bi];
    const Box &b = L.buttons[bi].box;
    const float bh = std::clamp(S.hover(id), 0.f, 1.f);
    const float bp = std::clamp(S.pressed(id), 0.f, 1.f);
    const float scaleBtn = 1.f + 0.06f * bh - 0.05f * bp;
    const float hh = b.h * 0.5f * scaleBtn;
    const float rBase = (id == DockButton::Submit)
                            ? (13.f * u + (b.h * 0.5f - 13.f * u) * glowAmt)
                            : b.h * 0.5f;
    Rgba fill, fg;
    if (id == DockButton::Submit) {
      fill = mix(mix(pal.primaryContainer, pal.primary, glowAmt), pal.error, flash);
      fg = mix(mix(pal.onPrimaryContainer, pal.onPrimary, glowAmt),
               pal.onErrorContainer, flash);
      fill = mix(fill, pal.primary, bh * 0.25f);
    } else {
      fill = mix(pal.surfaceContainerHighest, pal.secondaryContainer, bh);
      fg = mix(pal.onSurfaceVariant, pal.onSecondaryContainer, bh);
      fill = mix(fill, pal.primaryContainer, bp * 0.35f);
    }
    drawSolid(b.cx(), b.cy(), hh, hh, std::min(rBase * scaleBtn, hh),
              withAlpha(fill, 1.0f), noSh, 2.f * u);
    Xform ixf{b.cx(), b.cy(), 1.f + 0.04f * bh, 0.f};
    const TextTex &ic = *icons[bi];
    blit(pText_, ic, b.cx() - ic.w * 0.5f, b.cy() - ic.h * 0.5f, ixf, fg, alpha,
         W, H, vao_);
  }

  // Содержимое поля пароля: тихий плейсхолдер или M3 morph-шейпы
  const auto &slots = S.slots();
  if (slots.empty()) {
    Xform hxf{passCx, dockCy, 1.f, 0.f};
    blit(pText_, out.hint, passCx - passW * 0.5f + 18.f * u, dockCy - out.hint.h * 0.5f, hxf,
         withAlpha(pal.onSurfaceVariant, 0.65f), alpha, W, H, vao_);
    return;
  }

  constexpr int kMax = 32;
  float ua[kMax * 4] = {}, ub[kMax * 4] = {}, uc[kMax * 4] = {};
  int n = 0;
  size_t start = slots.size() > size_t(kMax) ? slots.size() - kMax : 0;
  bool ver = S.verifying();
  int liveI = 0;
  float qx = passCx - passW * 0.5f, qy = dockCy - innerHh, qw = passW, qh = innerHh * 2.f;
  for (size_t i = start; i < slots.size() && n < kMax; ++i, ++n) {
    const CharSlot &sl = slots[i];
    float wave = ver ? std::sin(S.wavePhase() - 0.8f * float(liveI)) : 0.f;
    ++liveI;
    float size = Scene::kShapeSize * u * std::max(sl.pop.x, 0.f) *
                 (1.f + (S.profile().morph ? 0.16f : 0.08f) * wave);
    float morph = sl.morph.x - (ver && S.profile().morph ? 0.55f * (0.5f + 0.5f * wave) : 0.f);
    float rot = sl.rot.x + (ver && S.profile().morph ? 0.35f * wave : 0.f);
    ua[n * 4 + 0] = qw * 0.5f + sl.x.x * u;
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
  setUC(pShapes_, "uColor", withAlpha(pal.primary, 1.0f));
  setUC(pShapes_, "uErr", withAlpha(pal.error, 1.0f));
  setU1(pShapes_, "uAlpha", alpha);
  drawQuad(pShapes_, qx, qy, qw, qh, W, H, false);
}

} // namespace llock
