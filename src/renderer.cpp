#include "renderer.h"
#include "clock_presets.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "shapes.h"

namespace llock {

namespace {
constexpr int kMaxShapeInstances = 48;

// ------------------------------------------------------------------ shaders
const char *kVS = R"(#version 300 es
precision highp float;
uniform vec4 uRect;   // x, y, w, h in device px (top-left origin)
uniform vec2 uRes;
uniform float uFlip;  // 1 when rendering into an FBO so texel row 0 == top
uniform float uRot;   // radians around quad center
out vec2 vUv;
out vec2 vLocal;
void main() {
  vec2 c = vec2(float(gl_VertexID & 1), float((gl_VertexID >> 1) & 1));
  vUv = c;
  vLocal = c * uRect.zw;
  vec2 center = uRect.xy + uRect.zw * 0.5;
  vec2 rel = vLocal - uRect.zw * 0.5;
  float cs = cos(uRot), sn = sin(uRot);
  vec2 px = center + vec2(rel.x * cs - rel.y * sn, rel.x * sn + rel.y * cs);
  vec2 safeRes = max(uRes, vec2(1.0));
  vec2 ndc = px / safeRes * 2.0 - 1.0;
  ndc.y = mix(-ndc.y, ndc.y, uFlip);
  gl_Position = vec4(ndc, 0.0, 1.0);
}
)";

const char *kCopyFS = R"(#version 300 es
precision mediump float;
uniform sampler2D uTex;
uniform vec2 uCover;
in vec2 vUv;
out vec4 o;
void main() { o = vec4(texture(uTex, (vUv - 0.5) * uCover + 0.5).rgb, 1.0); }
)";

const char *kDownFS = R"(#version 300 es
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

const char *kUpFS = R"(#version 300 es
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

const char *kCompositeFS = R"(#version 300 es
precision highp float;
uniform sampler2D uWall;
uniform sampler2D uDesk;
uniform sampler2D uBlur1;
uniform sampler2D uBlur2;
uniform sampler2D uBlur3;
uniform sampler2D uBlur4;
uniform sampler2D uBlur5;
uniform sampler2D uDeskBlur1;
uniform sampler2D uDeskBlur2;
uniform sampler2D uDeskBlur3;
uniform sampler2D uDeskBlur4;
uniform sampler2D uDeskBlur5;
uniform vec2 uWallCover;
uniform vec2 uDeskCover;
uniform float uZoom;
uniform float uBlurAmt;
uniform float uNumLevels;
uniform float uDeskLevels;
uniform float uHasWall;
uniform float uHasDesk;
uniform float uWallMix;  // 0 = captured live desktop, 1 = wallpaper
uniform vec4 uVeil;      // Background.qml colLayer0Base + veil alpha
uniform vec3 uBase;      // Fallback tonal gradient base
uniform vec3 uBaseAccent;// Fallback tonal gradient accent
uniform vec2 uRes;
in vec2 vUv;
out vec4 o;

vec3 pickLevel(int idx, vec2 c, sampler2D sharp, sampler2D b1, sampler2D b2,
               sampler2D b3, sampler2D b4, sampler2D b5, vec2 cover) {
  if (idx <= 0)
    return texture(sharp, (c - 0.5) * cover + 0.5).rgb;
  if (idx == 1)
    return texture(b1, c).rgb;
  if (idx == 2)
    return texture(b2, c).rgb;
  if (idx == 3)
    return texture(b3, c).rgb;
  if (idx == 4)
    return texture(b4, c).rgb;
  return texture(b5, c).rgb;
}

vec3 evalLayer(vec2 c, sampler2D sharp, sampler2D b1, sampler2D b2, sampler2D b3,
               sampler2D b4, sampler2D b5, vec2 cover, float levels) {
  if (levels > 0.5) {
    // Continuous progression through the pre-rendered pyramid: interpolate
    // adjacent blur levels with the fractional level position, never step.
    float l = clamp(uBlurAmt, 0.0, 1.0) * levels;
    float li = floor(l);
    float f = l - li;
    int i0 = int(li);
    int i1 = min(i0 + 1, int(levels + 0.5));
    vec3 a = pickLevel(i0, c, sharp, b1, b2, b3, b4, b5, cover);
    vec3 b = pickLevel(i1, c, sharp, b1, b2, b3, b4, b5, cover);
    return mix(a, b, f);
  }
  return texture(sharp, (c - 0.5) * cover + 0.5).rgb;
}

void main() {
  // Background is always locked at 1.0 scale during enter and exit.
  float z = max(uZoom, 1.0);
  vec2 c = (vUv - 0.5) / z + 0.5;
  vec2 aspect = vec2(uRes.x / max(uRes.y, 1.0), 1.0);
  float dist = length((vUv - 0.5) * aspect);
  vec3 fallback = mix(uBaseAccent, uBase, smoothstep(0.0, 1.25, dist));
  fallback = mix(fallback, uBase * 0.85, clamp(vUv.y * 0.35, 0.0, 0.35));

  vec3 bg = fallback;
  if (uHasWall > 0.5)
    bg = evalLayer(c, uWall, uBlur1, uBlur2, uBlur3, uBlur4, uBlur5, uWallCover,
                   uNumLevels);
  if (uHasDesk > 0.5) {
    vec3 desk = evalLayer(c, uDesk, uDeskBlur1, uDeskBlur2, uDeskBlur3, uDeskBlur4,
                          uDeskBlur5, uDeskCover, uDeskLevels);
    bg = mix(desk, bg, clamp(uWallMix, 0.0, 1.0));
  }
  vec3 col = mix(bg, uVeil.rgb, clamp(uVeil.a, 0.0, 1.0));
  o = vec4(col, 1.0);
}
)";

const char *kTextFS = R"(#version 300 es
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

const char *kIconFS = R"(#version 300 es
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

// Single-pass rounded-rect window slice sampler for the scatter enter/exit transition.
const char *kWindowSliceFS = R"(#version 300 es
precision highp float;
uniform sampler2D uDesk;
uniform vec4 uUvRect;      // u0, v0, u1, v1 in monitor-normalized [0, 1]
uniform vec2 uDeskCover;
uniform vec2 uDeskSize;
uniform vec2 uHalfSize;    // quad half-size in device px
uniform float uRadius;     // corner radius in device px (0 = sharp)
uniform float uAlpha;
in vec2 vUv;
in vec2 vLocal;
out vec4 o;
float sdRoundBox(vec2 p, vec2 b, float r) {
  float rr = clamp(r, 0.0, min(b.x, b.y));
  vec2 q = abs(p) - b + rr;
  return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - rr;
}
void main() {
  float cov = 1.0;
  if (uRadius > 0.01) {
    float d = sdRoundBox(vLocal - uHalfSize, uHalfSize, uRadius);
    float aa = max(fwidth(d), 1e-4);
    cov = clamp(0.5 - d / aa, 0.0, 1.0);
  }
  float a = cov * clamp(uAlpha, 0.0, 1.0);
  if (a <= 0.001)
    discard;
  vec2 normMin = (uUvRect.xy - 0.5) * uDeskCover + 0.5;
  vec2 normMax = (uUvRect.zw - 0.5) * uDeskCover + 0.5;
  vec2 mid = 0.5 * (normMin + normMax);
  vec2 halfTexel = 0.5 / max(uDeskSize, vec2(1.0));
  vec2 lo = min(normMin + halfTexel, mid);
  vec2 hi = max(normMax - halfTexel, mid);
  vec2 uv = clamp(mix(normMin, normMax, vUv), lo, hi);
  vec3 rgb = texture(uDesk, uv).rgb;
  o = vec4(rgb * a, a);
}
)";

// Rounded rectangle with StyledRectangularShadow + optional border + clipped RippleButton wave.
const char *kRRectFS = R"(#version 300 es
precision highp float;
uniform vec4 uBox;         // center.xy, half-size.xy (quad-local px)
uniform float uRadius;
uniform vec4 uFill;
uniform vec4 uBorder;
uniform float uBorderW;
uniform vec4 uShadowCol;
uniform float uShadowOffY;
uniform float uShadowSigma;
uniform float uShadowSpread;
uniform vec4 uRipple;      // center.xy (local px), radius px, opacity
uniform vec4 uRippleCol;
uniform float uAlpha;
in vec2 vLocal;
out vec4 o;
float sdRoundBox(vec2 p, vec2 b, float r) {
  float rr = clamp(r, 0.0, min(b.x, b.y));
  vec2 q = abs(p) - b + rr;
  return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - rr;
}
void main() {
  float d = sdRoundBox(vLocal - uBox.xy, uBox.zw, uRadius);
  float aa = max(fwidth(d), 1e-4);

  vec4 col = vec4(0.0);
  if (uShadowCol.a > 0.001 && uShadowSigma > 0.001) {
    float ds = sdRoundBox(vLocal - vec2(uBox.x, uBox.y + uShadowOffY),
                          uBox.zw + uShadowSpread, uRadius + uShadowSpread);
    float s = exp(-max(ds, 0.0) / max(uShadowSigma * 0.55, 1e-3)) *
              (1.0 - smoothstep(0.0, uShadowSigma * 1.9, max(ds, 0.0)));
    float sa = s * uShadowCol.a;
    col = vec4(uShadowCol.rgb * sa, sa);
  }

  float fillCov = clamp(0.5 - d / aa, 0.0, 1.0);
  float fillA = fillCov * uFill.a;
  col = vec4(uFill.rgb * fillA, fillA) + col * (1.0 - fillA);

  if (uRipple.w > 0.002 && uRipple.z > 0.5) {
    float rd = length(vLocal - uRipple.xy);
    float normR = rd / max(uRipple.z * 2.0, 1e-3);
    float ripMask = (1.0 - smoothstep(0.3, 0.5, normR)) * fillCov;
    float ra = ripMask * uRipple.w * uRippleCol.a;
    col = vec4(uRippleCol.rgb * ra, ra) + col * (1.0 - ra);
  }

  if (uBorderW > 0.01 && uBorder.a > 0.001) {
    float ringD = abs(d + uBorderW * 0.5) - uBorderW * 0.5;
    float ringA = clamp(0.5 - ringD / aa, 0.0, 1.0) * uBorder.a;
    col = vec4(uBorder.rgb * ringA, ringA) + col * (1.0 - ringA);
  }
  o = col * uAlpha;
}
)";

// True 2D SDF mirror of src/shapes.cpp: soft M3 password dots + rotation + circle morph.
const char *kShapesFS = R"(#version 300 es
precision highp float;
#define MAXN 48
uniform int uN;
uniform vec4 uA[MAXN];  // cx, cy, halfSizePx, rotationRad
uniform vec4 uB[MAXN];  // shapeId, opacity, colorT, morph (0=shape, 1=circle)
uniform vec4 uColStart; // colPrimary
uniform vec4 uColEnd;   // colOnLayer1
uniform vec4 uClipBox;  // center.xy, half-size.xy (local px)
uniform float uClipR;
uniform float uAlpha;
in vec2 vLocal;
out vec4 o;

float sminPoly(float a, float b, float k) {
  float kk = max(k, 1e-4);
  float h = clamp(0.5 + 0.5 * (b - a) / kk, 0.0, 1.0);
  return mix(b, a, h) - kk * h * (1.0 - h);
}
float sdRoundBox(vec2 p, vec2 b, float r) {
  float rr = clamp(r, 0.0, min(b.x, b.y));
  vec2 q = abs(p) - b + rr;
  return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - rr;
}
float sdRhombus(vec2 p, vec2 b) {
  p = abs(p);
  float nd = (b.x - 2.0 * p.x) * b.x - (b.y - 2.0 * p.y) * b.y;
  float h = clamp(nd / max(dot(b, b), 1e-6), -1.0, 1.0);
  float d = length(p - 0.5 * b * vec2(1.0 - h, 1.0 + h));
  return d * sign(p.x * b.y + p.y * b.x - b.x * b.y);
}
float evalShapeMorph(int id, vec2 p, float halfSize, float rot, float morph) {
  float hs = max(halfSize, 1e-4);
  float cr = cos(rot), sr = sin(rot);
  vec2 q = vec2(cr * p.x + sr * p.y, -sr * p.x + cr * p.y) / hs;
  float d = 1.0;
  if (id == 0) { // PwSquircle
    d = sdRoundBox(q, vec2(0.98, 0.98), 0.64);
  } else if (id == 1) { // PwClover4Leaf
    float o = 0.36, r = 0.48;
    float d0 = length(q - vec2(o, o)) - r;
    float d1 = length(q - vec2(-o, o)) - r;
    float d2 = length(q - vec2(o, -o)) - r;
    float d3 = length(q - vec2(-o, -o)) - r;
    d = sminPoly(sminPoly(d0, d1, 0.24), sminPoly(d2, d3, 0.24), 0.24);
  } else if (id == 2) { // PwRoundedDiamond
    d = sdRhombus(q, vec2(0.68, 0.82)) - 0.18;
  } else if (id == 3) { // PwSoftPill
    d = sdRoundBox(q, vec2(0.62, 0.95), 0.62);
  } else { // PwSimpleDot
    d = length(q) - 1.0;
  }
  float dCircle = length(q) - 1.0;
  d = mix(d, dCircle, clamp(morph, 0.0, 1.0));
  return d * hs;
}
void main() {
  float clipD = sdRoundBox(vLocal - uClipBox.xy, uClipBox.zw, uClipR);
  float clipCov = clamp(0.5 - clipD / max(fwidth(clipD), 1e-4), 0.0, 1.0);
  if (clipCov <= 0.001) {
    o = vec4(0.0);
    return;
  }
  vec4 acc = vec4(0.0);
  for (int i = 0; i < MAXN; ++i) {
    if (i >= uN)
      break;
    float hs = uA[i].z;
    if (hs <= 0.05 || uB[i].y <= 0.002)
      continue;
    vec2 p = vLocal - uA[i].xy;
    if (abs(p.x) > hs * 1.4 || abs(p.y) > hs * 1.4)
      continue;
    float d = evalShapeMorph(int(uB[i].x + 0.5), p, hs, uA[i].w, uB[i].w);
    // d is already in device px; avoid calling fwidth() inside a divergent branch.
    float cov = clamp(0.5 - d, 0.0, 1.0) * clamp(uB[i].y, 0.0, 1.0);
    vec4 sc = mix(uColStart, uColEnd, clamp(uB[i].z, 0.0, 1.0));
    float a = cov * sc.a;
    acc = vec4(sc.rgb * a, a) + acc * (1.0 - a);
  }
  o = acc * clipCov * uAlpha;
}
)";

void setU1(GLuint p, const char *n, float v) { glUniform1f(glGetUniformLocation(p, n), v); }
void setU1i(GLuint p, const char *n, int v) { glUniform1i(glGetUniformLocation(p, n), v); }
void setU2(GLuint p, const char *n, float a, float b) {
  glUniform2f(glGetUniformLocation(p, n), a, b);
}
void setU4(GLuint p, const char *n, float a, float b, float c, float d) {
  glUniform4f(glGetUniformLocation(p, n), a, b, c, d);
}
void setUC(GLuint p, const char *n, Rgba c, float aMul = 1.f) {
  glUniform4f(glGetUniformLocation(p, n), c.r, c.g, c.b, c.a * aMul);
}

void coverFor(int iw, int ih, int W, int H, float &cx, float &cy) {
  if (iw <= 0 || ih <= 0 || W <= 0 || H <= 0) {
    cx = cy = 1.f;
    return;
  }
  float ia = float(iw) / float(ih), sa = float(W) / float(H);
  if (ia > sa) {
    cx = sa / ia;
    cy = 1.f;
  } else {
    cx = 1.f;
    cy = ia / sa;
  }
}

void deleteTex(TextTex &t) {
  if (t.tex)
    glDeleteTextures(1, &t.tex);
  t = TextTex{};
}

void deleteIcon(IconTex &t) {
  if (t.tex)
    glDeleteTextures(1, &t.tex);
  t = IconTex{};
}

void uploadA8(TextTex &t, const TextBitmap &bm) {
  t.w = bm.w;
  t.h = bm.h;
  t.inkW = bm.inkW > 0 ? bm.inkW : bm.w;
  t.inkH = bm.inkH > 0 ? bm.inkH : bm.h;
  t.pad = bm.pad;
  if (bm.empty()) {
    if (t.tex) {
      glDeleteTextures(1, &t.tex);
      t.tex = 0;
    }
    return;
  }
  if (!t.tex)
    glGenTextures(1, &t.tex);
  glBindTexture(GL_TEXTURE_2D, t.tex);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, bm.w, bm.h, 0, GL_RED, GL_UNSIGNED_BYTE, bm.alpha.data());
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}

float inkW(const TextTex &t) { return t.inkW > 0 ? float(t.inkW) : float(t.w); }
float inkH(const TextTex &t) { return t.inkH > 0 ? float(t.inkH) : float(t.h); }
float texPad(const TextTex &t) { return float(t.pad); }

struct Xform {
  float cx = 0, cy = 0, s = 1, ty = 0;
  void rect(float x, float y, float w, float h, float &ox, float &oy, float &ow, float &oh) const {
    ox = cx + (x - cx) * s;
    oy = cy + (y - cy) * s + ty;
    ow = w * s;
    oh = h * s;
  }
};

void blitText(GLuint prog, const TextTex &t, float x, float y, Xform xf, Rgba c, float alpha, int W,
              int H, float rotRad = 0.f) {
  if (!t.tex || t.w <= 0 || t.h <= 0 || alpha <= 0.002f)
    return;
  float rx, ry, rw, rh;
  xf.rect(x, y, float(t.w), float(t.h), rx, ry, rw, rh);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, t.tex);
  glUseProgram(prog);
  setU1i(prog, "uTex", 0);
  setUC(prog, "uColor", c, alpha);
  setU4(prog, "uRect", rx, ry, rw, rh);
  setU2(prog, "uRes", float(W), float(H));
  setU1(prog, "uFlip", 0.f);
  setU1(prog, "uRot", rotRad);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

void blitTextRaised(GLuint prog, const TextTex &t, float x, float y, Xform xf, Rgba c, Rgba shadow,
                    float alpha, float u, int W, int H) {
  if (!t.tex || alpha <= 0.002f)
    return;
  Xform shXf = xf;
  shXf.ty += 1.f * u;
  blitText(prog, t, x, y, shXf, shadow, alpha, W, H);
  blitText(prog, t, x, y, xf, c, alpha, W, H);
}

} // namespace

// ------------------------------------------------------------------ lifecycle
void BlurChain::destroy() {
  for (auto &l : lvl)
    l.destroy();
  levels = 0;
  outW = outH = 0;
  radius = -1.f;
  generation = 0;
}

void OutputGL::destroy() {
  wallBlur.destroy();
  deskBlur.destroy();
  if (deskTex) {
    glDeleteTextures(1, &deskTex);
    deskTex = 0;
  }
  deskW = deskH = 0;
  deskGen = 0;
  pendingDesk.clear();
  pendingDesk.shrink_to_fit();
  pendingDeskW = pendingDeskH = 0;
  windows.clear();
  windows.shrink_to_fit();
  bgPrepared = false;
  enterUsedFallback = false;

  for (TextTex *t :
       {&clockTime, &clockHour, &clockMin, &clockSub, &dateLong, &dateWeekday, &dateShort,
        &quoteText, &userIcon, &userText, &kbIcon, &kbText, &capsBadge, &fpIcon,
        &placeholderText, &confirmIcon, &batIcon, &batText, &sleepIcon, &powerIcon, &rebootIcon,
        &notifFallback, &notifMore}) {
    deleteTex(*t);
  }
  for (int i = 0; i < kMaxNotifs; ++i) {
    deleteTex(notifApp[i]);
    deleteTex(notifMeta[i]);
    deleteTex(notifMono[i]);
    deleteTex(notifCount[i]);
    deleteIcon(notifIcon[i]);
  }
}

Renderer::~Renderer() { shutdown(); }

void Renderer::destroyGLObjects() {
  GLuint *progs[] = {&pCopy_, &pDown_, &pUp_, &pComp_, &pText_,
                     &pRRect_, &pShapes_, &pIcon_, &pWinSlice_};
  for (GLuint *p : progs) {
    if (*p) {
      glDeleteProgram(*p);
      *p = 0;
    }
  }
  if (vao_) {
    glDeleteVertexArrays(1, &vao_);
    vao_ = 0;
  }
  if (wallTex_) {
    glDeleteTextures(1, &wallTex_);
    wallTex_ = 0;
  }
  wallW_ = wallH_ = 0;
  wallGen_ = 0;
  pendingWall_.clear();
}

void Renderer::shutdown() {
  if (dpy_ == EGL_NO_DISPLAY)
    return;
  if (ctx_ != EGL_NO_CONTEXT) {
    if (pbuf_ != EGL_NO_SURFACE)
      eglMakeCurrent(dpy_, pbuf_, pbuf_, ctx_);
    else
      eglMakeCurrent(dpy_, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx_);
    destroyGLObjects();
    eglMakeCurrent(dpy_, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroyContext(dpy_, ctx_);
    ctx_ = EGL_NO_CONTEXT;
  }
  if (pbuf_ != EGL_NO_SURFACE) {
    eglDestroySurface(dpy_, pbuf_);
    pbuf_ = EGL_NO_SURFACE;
  }
  eglTerminate(dpy_);
  dpy_ = EGL_NO_DISPLAY;
  ready_ = false;
}

bool Renderer::initSurfaceless(std::string &err) {
#ifndef EGL_PLATFORM_SURFACELESS_MESA
#define EGL_PLATFORM_SURFACELESS_MESA 0x31DD
#endif
  auto getPlatformDisplay = reinterpret_cast<PFNEGLGETPLATFORMDISPLAYEXTPROC>(
      eglGetProcAddress("eglGetPlatformDisplayEXT"));
  bool initialized = false;
  EGLint major = 0, minor = 0;
  if (getPlatformDisplay) {
    dpy_ = getPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
    if (dpy_ != EGL_NO_DISPLAY && eglInitialize(dpy_, &major, &minor)) {
      initialized = true;
    } else if (dpy_ != EGL_NO_DISPLAY) {
      eglTerminate(dpy_);
      dpy_ = EGL_NO_DISPLAY;
    }
  }
  if (!initialized) {
    dpy_ = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (dpy_ == EGL_NO_DISPLAY || !eglInitialize(dpy_, &major, &minor)) {
      err = "EGL: failed to initialize surfaceless or default display";
      if (dpy_ != EGL_NO_DISPLAY) {
        eglTerminate(dpy_);
        dpy_ = EGL_NO_DISPLAY;
      }
      return false;
    }
  }
  if (!eglBindAPI(EGL_OPENGL_ES_API)) {
    err = "EGL: OpenGL ES API unavailable";
    shutdown();
    return false;
  }
  const EGLint cfgAttrPb[] = {EGL_SURFACE_TYPE,    EGL_PBUFFER_BIT,
                              EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
                              EGL_RED_SIZE,        8,
                              EGL_GREEN_SIZE,      8,
                              EGL_BLUE_SIZE,       8,
                              EGL_ALPHA_SIZE,      8,
                              EGL_NONE};
  const EGLint cfgAttrAny[] = {EGL_SURFACE_TYPE,    EGL_DONT_CARE,
                               EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
                               EGL_RED_SIZE,        8,
                               EGL_GREEN_SIZE,      8,
                               EGL_BLUE_SIZE,       8,
                               EGL_ALPHA_SIZE,      8,
                               EGL_NONE};
  EGLint n = 0;
  if ((!eglChooseConfig(dpy_, cfgAttrPb, &cfg_, 1, &n) || n < 1) &&
      (!eglChooseConfig(dpy_, cfgAttrAny, &cfg_, 1, &n) || n < 1)) {
    err = "EGL: no GLES3-capable offscreen config";
    shutdown();
    return false;
  }
  const EGLint ctxAttr[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 0, EGL_NONE};
  ctx_ = eglCreateContext(dpy_, cfg_, EGL_NO_CONTEXT, ctxAttr);
  if (ctx_ == EGL_NO_CONTEXT) {
    err = "EGL: cannot create offscreen GLES 3.0 context (0x" + std::to_string(eglGetError()) + ")";
    shutdown();
    return false;
  }
  if (!eglMakeCurrent(dpy_, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx_)) {
    const EGLint pbAttr[] = {EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE};
    pbuf_ = eglCreatePbufferSurface(dpy_, cfg_, pbAttr);
    if (pbuf_ == EGL_NO_SURFACE || !eglMakeCurrent(dpy_, pbuf_, pbuf_, ctx_)) {
      err = "EGL: cannot make offscreen GLES 3.0 context current";
      shutdown();
      return false;
    }
  }
  if (!ensureReady(err)) {
    shutdown();
    return false;
  }
  return true;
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
  EGLint major = 0, minor = 0;
  if (!eglInitialize(dpy_, &major, &minor)) {
    err = "eglInitialize failed (0x" + std::to_string(eglGetError()) + ")";
    eglTerminate(dpy_);
    dpy_ = EGL_NO_DISPLAY;
    return false;
  }
  if (!eglBindAPI(EGL_OPENGL_ES_API)) {
    err = "EGL: OpenGL ES API unavailable";
    shutdown();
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
    shutdown();
    return false;
  }
  const EGLint ctxAttr[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 0, EGL_NONE};
  ctx_ = eglCreateContext(dpy_, cfg_, EGL_NO_CONTEXT, ctxAttr);
  if (ctx_ == EGL_NO_CONTEXT) {
    err = "EGL: cannot create GLES 3.0 context (0x" + std::to_string(eglGetError()) + ")";
    shutdown();
    return false;
  }
  std::fprintf(stderr, "logical-lock: EGL %d.%d initialized, GLES3 context created\n", major,
               minor);
  if (eglMakeCurrent(dpy_, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx_)) {
    if (!ensureReady(err)) {
      shutdown();
      return false;
    }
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
  } progs[] = {
      {&pCopy_, kCopyFS, "copy"},       {&pDown_, kDownFS, "down"},
      {&pUp_, kUpFS, "up"},             {&pComp_, kCompositeFS, "composite"},
      {&pText_, kTextFS, "text"},       {&pRRect_, kRRectFS, "rrect"},
      {&pShapes_, kShapesFS, "shapes"},
      {&pIcon_, kIconFS, "icon"},
      {&pWinSlice_, kWindowSliceFS, "winslice"},
  };
  for (auto &p : progs) {
    std::string e;
    *p.dst = buildProgram(kVS, p.fs, e);
    if (!*p.dst) {
      err = std::string("shader '") + p.name + "' failed: " + e;
      destroyGLObjects();
      return false;
    }
  }
  glGenVertexArrays(1, &vao_);
  if (!vao_) {
    err = "glGenVertexArrays failed";
    destroyGLObjects();
    return false;
  }
  glBindVertexArray(vao_);
  std::fprintf(stderr, "logical-lock: GL ready: %s / %s\n", ver,
               reinterpret_cast<const char *>(glGetString(GL_RENDERER)));
  ready_ = true;
  return true;
}

EGLSurface Renderer::createSurface(wl_egl_window *win) {
  if (dpy_ == EGL_NO_DISPLAY || !cfg_ || !win)
    return EGL_NO_SURFACE;
  return eglCreateWindowSurface(dpy_, cfg_, reinterpret_cast<EGLNativeWindowType>(win), nullptr);
}
void Renderer::destroySurface(EGLSurface s) {
  if (s != EGL_NO_SURFACE && dpy_ != EGL_NO_DISPLAY) {
    if (eglGetCurrentSurface(EGL_DRAW) == s || eglGetCurrentSurface(EGL_READ) == s)
      eglMakeCurrent(dpy_, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroySurface(dpy_, s);
  }
}
bool Renderer::makeCurrent(EGLSurface s) {
  if (dpy_ == EGL_NO_DISPLAY || ctx_ == EGL_NO_CONTEXT)
    return false;
  if (!eglMakeCurrent(dpy_, s, s, ctx_))
    return false;
  eglSwapInterval(dpy_, 0);
  return true;
}
void Renderer::swap(EGLSurface s) {
  if (dpy_ != EGL_NO_DISPLAY && s != EGL_NO_SURFACE && !eglSwapBuffers(dpy_, s))
    std::fprintf(stderr, "logical-lock: eglSwapBuffers failed (0x%x)\n", eglGetError());
}

void Renderer::setWallpaper(std::vector<uint8_t> &&rgba, int w, int h) {
  if (w <= 0 || h <= 0 || rgba.size() < size_t(w) * size_t(h) * 4) {
    pendingWall_.clear();
    wallW_ = wallH_ = 0;
    ++wallGen_;
    return;
  }
  pendingWall_ = std::move(rgba);
  wallW_ = w;
  wallH_ = h;
  ++wallGen_;
}

void Renderer::prepareBackground(OutputGL &out, int W, int H, float scale, bool blurEnable) {
  if (!ready_ || W <= 0 || H <= 0 || !std::isfinite(scale) || scale <= 0.f)
    return;
  if (!pendingWall_.empty())
    uploadWallpaper();
  if (!out.pendingDesk.empty())
    uploadDesktop(out);
  const bool hasWall = wallTex_ != 0 && wallW_ > 0 && wallH_ > 0;
  const bool hasDesk = out.deskTex != 0 && out.deskW > 0 && out.deskH > 0;
  if (!out.bgPrepared) {
    out.bgPrepared = true;
    out.enterUsedFallback = !(hasWall && hasDesk && !out.windows.empty());
  }
  if (hasWall && blurEnable) {
    const bool stale = out.wallBlur.levels == 0 || out.wallBlur.outW != W ||
                       out.wallBlur.outH != H || out.wallBlur.generation != wallGen_ ||
                       std::fabs(out.wallBlur.radius - 100.f) > 0.5f;
    if (stale &&
        !buildBlurChain(out.wallBlur, wallTex_, wallW_, wallH_, W, H, scale, wallGen_))
      std::fprintf(stderr, "logical-lock: blur pyramid build failed for output %dx%d\n", W, H);
  } else if (out.wallBlur.levels > 0) {
    out.wallBlur.destroy();
  }
  const bool needDeskBlur =
      hasDesk && blurEnable && (!hasWall || out.windows.empty() || out.enterUsedFallback);
  if (needDeskBlur) {
    const bool stale = out.deskBlur.levels == 0 || out.deskBlur.outW != W ||
                       out.deskBlur.outH != H || out.deskBlur.generation != out.deskGen ||
                       std::fabs(out.deskBlur.radius - 100.f) > 0.5f;
    if (stale &&
        !buildBlurChain(out.deskBlur, out.deskTex, out.deskW, out.deskH, W, H, scale,
                        out.deskGen))
      std::fprintf(stderr, "logical-lock: desktop blur pyramid build failed for %dx%d\n", W,
                   H);
  } else if (out.deskBlur.levels > 0) {
    out.deskBlur.destroy();
  }
  if (!hasWall && wallTex_ != 0) {
    glDeleteTextures(1, &wallTex_);
    wallTex_ = 0;
  }
}

void Renderer::setDesktopCapture(OutputGL &out, std::vector<uint8_t> &&rgba, int w, int h) {
  if (w <= 0 || h <= 0 || rgba.size() < size_t(w) * size_t(h) * 4) {
    out.pendingDesk.clear();
    out.pendingDeskW = out.pendingDeskH = 0;
    return;
  }
  out.pendingDesk = std::move(rgba);
  out.pendingDeskW = w;
  out.pendingDeskH = h;
  ++out.deskGen;
}

void Renderer::setOutputWindows(OutputGL &out, std::vector<WindowSlice> &&windows) {
  out.windows = std::move(windows);
  out.bgPrepared = false;
  out.enterUsedFallback = false;
}

void Renderer::uploadDesktop(OutputGL &out) {
  if (out.pendingDesk.empty() || out.pendingDeskW <= 0 || out.pendingDeskH <= 0)
    return;
  if (!out.deskTex)
    glGenTextures(1, &out.deskTex);
  glBindTexture(GL_TEXTURE_2D, out.deskTex);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, out.pendingDeskW, out.pendingDeskH, 0, GL_RGBA,
               GL_UNSIGNED_BYTE, out.pendingDesk.data());
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  out.deskW = out.pendingDeskW;
  out.deskH = out.pendingDeskH;
  out.pendingDesk.clear();
  out.pendingDesk.shrink_to_fit();
  out.pendingDeskW = out.pendingDeskH = 0;
}

void Renderer::uploadWallpaper() {
  if (pendingWall_.empty() || wallW_ <= 0 || wallH_ <= 0)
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

void Renderer::drawQuad(GLuint prog, float x, float y, float w, float h, int W, int H, bool flip,
                        float rotRad) {
  glUseProgram(prog);
  setU4(prog, "uRect", x, y, w, h);
  setU2(prog, "uRes", float(W), float(H));
  setU1(prog, "uFlip", flip ? 1.f : 0.f);
  setU1(prog, "uRot", rotRad);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

bool Renderer::buildBlurChain(BlurChain &chain, GLuint srcTex, int srcW, int srcH, int W, int H,
                              float scale, uint64_t generation) {
  constexpr float kBlurRadius = 100.f;
  chain.destroy();
  if (!srcTex || srcW <= 0 || srcH <= 0 || W <= 0 || H <= 0)
    return false;

  const int bw = std::max(2, W / 2), bh = std::max(2, H / 2);
  int levels = scale >= 1.75f ? 5 : 4;
  while (levels > 1 && ((bw >> levels) < 1 || (bh >> levels) < 1))
    --levels;
  if (levels < 1)
    return false;

  RenderTarget down[BlurChain::kMaxLevels + 1];
  RenderTarget scratch[BlurChain::kMaxLevels];
  auto cleanup = [&]() {
    for (auto &t : down)
      t.destroy();
    for (auto &t : scratch)
      t.destroy();
  };
  if (!down[0].create(bw, bh)) {
    cleanup();
    return false;
  }
  for (int i = 1; i <= levels; ++i) {
    if (!down[i].create(std::max(1, bw >> i), std::max(1, bh >> i))) {
      cleanup();
      return false;
    }
  }
  for (int i = 1; i < levels; ++i) {
    if (!scratch[i].create(down[i].w, down[i].h)) {
      cleanup();
      return false;
    }
  }
  for (int k = 0; k < levels; ++k) {
    if (!chain.lvl[k].create(bw, bh)) {
      cleanup();
      chain.destroy();
      return false;
    }
  }

  const float offset = 0.6f + 1.0f * (kBlurRadius / 100.f); // 1.6 -> lush Gaussian match
  glDisable(GL_BLEND);
  glActiveTexture(GL_TEXTURE0);
  float cx = 1.f, cy = 1.f;
  coverFor(srcW, srcH, W, H, cx, cy);

  // Down pyramid: down[0] is a half-res copy of the source, down[i] halves it.
  glBindFramebuffer(GL_FRAMEBUFFER, down[0].fbo);
  glViewport(0, 0, down[0].w, down[0].h);
  glBindTexture(GL_TEXTURE_2D, srcTex);
  glUseProgram(pCopy_);
  setU1i(pCopy_, "uTex", 0);
  setU2(pCopy_, "uCover", cx, cy);
  drawQuad(pCopy_, 0, 0, float(down[0].w), float(down[0].h), down[0].w, down[0].h, true);
  for (int i = 1; i <= levels; ++i) {
    auto &dst = down[i];
    glBindFramebuffer(GL_FRAMEBUFFER, dst.fbo);
    glViewport(0, 0, dst.w, dst.h);
    glBindTexture(GL_TEXTURE_2D, down[i - 1].tex);
    glUseProgram(pDown_);
    setU1i(pDown_, "uTex", 0);
    setU2(pDown_, "uHalfPixel", 0.5f / float(dst.w), 0.5f / float(dst.h));
    setU1(pDown_, "uOffset", offset);
    drawQuad(pDown_, 0, 0, float(dst.w), float(dst.h), dst.w, dst.h, true);
  }

  // Each blur level k runs k up-passes from down[k] back to half-res, giving
  // progressively stronger blur (level N matches the full dual-Kawase blur).
  for (int k = 1; k <= levels; ++k) {
    GLuint prevTex = down[k].tex;
    for (int j = k - 1; j >= 1; --j) {
      auto &dst = scratch[j];
      glBindFramebuffer(GL_FRAMEBUFFER, dst.fbo);
      glViewport(0, 0, dst.w, dst.h);
      glBindTexture(GL_TEXTURE_2D, prevTex);
      glUseProgram(pUp_);
      setU1i(pUp_, "uTex", 0);
      setU2(pUp_, "uHalfPixel", 0.5f / float(dst.w), 0.5f / float(dst.h));
      setU1(pUp_, "uOffset", offset);
      drawQuad(pUp_, 0, 0, float(dst.w), float(dst.h), dst.w, dst.h, true);
      prevTex = dst.tex;
    }
    auto &dst = chain.lvl[k - 1];
    glBindFramebuffer(GL_FRAMEBUFFER, dst.fbo);
    glViewport(0, 0, dst.w, dst.h);
    glBindTexture(GL_TEXTURE_2D, prevTex);
    glUseProgram(pUp_);
    setU1i(pUp_, "uTex", 0);
    setU2(pUp_, "uHalfPixel", 0.5f / float(dst.w), 0.5f / float(dst.h));
    setU1(pUp_, "uOffset", offset);
    drawQuad(pUp_, 0, 0, float(dst.w), float(dst.h), dst.w, dst.h, true);
  }
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glActiveTexture(GL_TEXTURE0);
  cleanup();

  chain.levels = levels;
  chain.outW = W;
  chain.outH = H;
  chain.radius = kBlurRadius;
  chain.generation = generation;
  return true;
}

void Renderer::updateText(TextTex &t, const std::string &text, const FontSpec &fs) {
  std::string key = fontKey(text, fs);
  if (key == t.key)
    return;
  t.key = key;
  uploadA8(t, rasterizeText(text, fs));
}

void Renderer::updateSymbol(TextTex &t, const std::string &ligature, double px, bool filled) {
  std::string key = "SYM|" + ligature + '|' + std::to_string(int(std::round(px * 10.0))) +
                    (filled ? "|F" : "|O");
  if (key == t.key)
    return;
  t.key = key;
  uploadA8(t, rasterizeSymbol(ligature, px, filled));
}

void Renderer::updateIcon(IconTex &t, const std::string &spec, int px) {
  std::string key = spec + '|' + std::to_string(px);
  if (key == t.key)
    return;
  t.key = key;
  IconBitmap bm = rasterizeAppIcon(spec, px);
  t.w = bm.w;
  t.h = bm.h;
  if (bm.empty()) {
    if (t.tex) {
      glDeleteTextures(1, &t.tex);
      t.tex = 0;
    }
    return;
  }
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

void Renderer::drawRRect(int W, int H, float cx, float cy, float hw, float hh, float r, Rgba fill,
                         Rgba shadowCol, float shadowOffsetY, float shadowSigma,
                         float shadowSpread, Rgba borderCol, float borderW, float alpha,
                         const RippleState *ripple, Rgba rippleCol) {
  if (alpha <= 0.002f || hw <= 0.0f || hh <= 0.0f)
    return;
  float pad = shadowCol.a > 0.001f
                  ? std::max(shadowSigma * 2.2f + std::fabs(shadowOffsetY) + shadowSpread, 2.f)
                  : 2.f;
  float qx = cx - hw - pad, qy = cy - hh - pad;
  float qw = (hw + pad) * 2.f, qh = (hh + pad) * 2.f;
  glUseProgram(pRRect_);
  setU4(pRRect_, "uBox", qw * 0.5f, qh * 0.5f, hw, hh);
  setU1(pRRect_, "uRadius", std::clamp(r, 0.f, std::min(hw, hh)));
  setUC(pRRect_, "uFill", fill);
  setUC(pRRect_, "uBorder", borderCol);
  setU1(pRRect_, "uBorderW", borderW);
  setUC(pRRect_, "uShadowCol", shadowCol);
  setU1(pRRect_, "uShadowOffY", shadowOffsetY);
  setU1(pRRect_, "uShadowSigma", shadowSigma);
  setU1(pRRect_, "uShadowSpread", shadowSpread);
  if (ripple && ripple->active && ripple->opacity.val > 0.002f) {
    float maxR = std::hypot(hw * 2.f, hh * 2.f);
    float rx = qw * 0.5f + ripple->x * hw;
    float ry = qh * 0.5f + ripple->y * hh;
    setU4(pRRect_, "uRipple", rx, ry, maxR * std::clamp(ripple->radiusT.val, 0.f, 1.f),
          std::clamp(ripple->opacity.val, 0.f, 1.f));
    setUC(pRRect_, "uRippleCol", rippleCol);
  } else {
    setU4(pRRect_, "uRipple", 0.f, 0.f, 0.f, 0.f);
    setUC(pRRect_, "uRippleCol", Rgba{0, 0, 0, 0});
  }
  setU1(pRRect_, "uAlpha", alpha);
  drawQuad(pRRect_, qx, qy, qw, qh, W, H, false);
}

void Renderer::render(OutputGL &out, int W, int H, float scale, const FrameInfo &fi,
                      GLuint targetFbo) {
  if (!ready_ || !fi.scene || !fi.pal || !fi.cfg || W <= 0 || H <= 0 || !std::isfinite(scale) ||
      scale <= 0.f) {
    return;
  }
  const Scene &S = *fi.scene;
  const Palette &pal = *fi.pal;
  const LockConfig &cfg = *fi.cfg;
  const AppearanceColors ac = deriveAppearance(pal, cfg.extraBackgroundTint);

  prepareBackground(out, W, H, scale, cfg.blurEnable);
  const bool hasWall = wallTex_ != 0 && wallW_ > 0 && wallH_ > 0;
  const bool hasDesk = out.deskTex != 0 && out.deskW > 0 && out.deskH > 0;
  const bool canScatter = hasWall && hasDesk && !out.windows.empty();
  const bool useScatter =
      canScatter && (!out.enterUsedFallback || (!S.entering() && S.enterProgress() >= 0.999f));

  glBindFramebuffer(GL_FRAMEBUFFER, targetFbo);
  glViewport(0, 0, W, H);
  glDisable(GL_BLEND);

  // ---- background composite (progressive Dual-Kawase blur + desktop/wall crossfade + veil) ----
  const bool hasWallBlur = hasWall && cfg.blurEnable && out.wallBlur.levels > 0;
  const bool hasDeskBlur = !useScatter && hasDesk && cfg.blurEnable && out.deskBlur.levels > 0;
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, hasWall ? wallTex_ : 0);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, (!useScatter && hasDesk) ? out.deskTex : 0);
  for (int i = 0; i < BlurChain::kMaxLevels; ++i) {
    glActiveTexture(GL_TEXTURE2 + i);
    GLuint tex = hasWallBlur && i < out.wallBlur.levels ? out.wallBlur.lvl[i].tex : 0;
    glBindTexture(GL_TEXTURE_2D, tex);
  }
  for (int i = 0; i < BlurChain::kMaxLevels; ++i) {
    glActiveTexture(GL_TEXTURE2 + BlurChain::kMaxLevels + i);
    GLuint tex = hasDeskBlur && i < out.deskBlur.levels ? out.deskBlur.lvl[i].tex : 0;
    glBindTexture(GL_TEXTURE_2D, tex);
  }
  glActiveTexture(GL_TEXTURE0);
  glUseProgram(pComp_);
  setU1i(pComp_, "uWall", 0);
  setU1i(pComp_, "uDesk", 1);
  static const char *kWallBlurNames[BlurChain::kMaxLevels] = {"uBlur1", "uBlur2", "uBlur3",
                                                              "uBlur4", "uBlur5"};
  static const char *kDeskBlurNames[BlurChain::kMaxLevels] = {"uDeskBlur1", "uDeskBlur2",
                                                              "uDeskBlur3", "uDeskBlur4",
                                                              "uDeskBlur5"};
  for (int i = 0; i < BlurChain::kMaxLevels; ++i) {
    setU1i(pComp_, kWallBlurNames[i], 2 + i);
    setU1i(pComp_, kDeskBlurNames[i], 2 + BlurChain::kMaxLevels + i);
  }
  float cx = 1.f, cy = 1.f;
  if (hasWall)
    coverFor(wallW_, wallH_, W, H, cx, cy);
  setU2(pComp_, "uWallCover", cx, cy);
  float dcx = 1.f, dcy = 1.f;
  if (hasDesk)
    coverFor(out.deskW, out.deskH, W, H, dcx, dcy);
  setU2(pComp_, "uDeskCover", dcx, dcy);
  setU1(pComp_, "uZoom", S.zoom());
  setU1(pComp_, "uBlurAmt", S.blurAmount());
  setU1(pComp_, "uNumLevels", hasWallBlur ? float(out.wallBlur.levels) : 0.f);
  setU1(pComp_, "uDeskLevels", hasDeskBlur ? float(out.deskBlur.levels) : 0.f);
  setU1(pComp_, "uHasWall", hasWall ? 1.f : 0.f);
  setU1(pComp_, "uHasDesk", (!useScatter && hasDesk) ? 1.f : 0.f);
  setU1(pComp_, "uWallMix", useScatter ? 1.f : S.wallpaperMix());
  setU4(pComp_, "uVeil", ac.colLayer0Base.r, ac.colLayer0Base.g, ac.colLayer0Base.b, S.scrimAlpha());
  glUniform3f(glGetUniformLocation(pComp_, "uBase"), pal.background.r, pal.background.g,
              pal.background.b);
  Rgba accentBase = mix(pal.background, pal.primaryContainer, 0.35f);
  glUniform3f(glGetUniformLocation(pComp_, "uBaseAccent"), accentBase.r, accentBase.g,
              accentBase.b);
  setU2(pComp_, "uRes", float(W), float(H));
  drawQuad(pComp_, 0, 0, float(W), float(H), W, H, false);
  glActiveTexture(GL_TEXTURE0);

  glEnable(GL_BLEND);
  glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA); // premultiplied

  if (useScatter)
    drawWindowSlices(out, fi, W, H, scale);

  const float u = responsiveUnit(float(W) / scale, float(H) / scale) * scale;

  // Measure toolbar text textures first so layout is exact.
  const float barTextPx = std::max(10.f * scale, 15.f * u);
  FontSpec labelF;
  labelF.family = cfg.fontMain;
  labelF.px = barTextPx;
  labelF.weight = 450;
  labelF.width = 100;
  labelF.variable = true;
  labelF.padding = 2;

  FontSpec numF = labelF;
  numF.family = cfg.fontNumbers;
  numF.width = 0;

  updateText(out.userText, fi.userText.empty() ? "user" : fi.userText, labelF);
  const std::string &dispLayout =
      S.layoutAnim().currentText.empty() ? fi.layoutCodeText : S.layoutAnim().currentText;
  updateText(out.kbText, dispLayout.empty() ? "en" : dispLayout, labelF);
  if (fi.capsLock) {
    FontSpec cf = labelF;
    cf.px = std::max(9.f * scale, 11.f * u);
    cf.weight = 650;
    updateText(out.capsBadge, "CAPS", cf);
  }
  if (fi.batteryAvailable)
    updateText(out.batText, std::to_string(std::clamp(fi.batteryPercent, 0, 100)), numF);

  // Measure clock (always curated digital preset locked to Large size).
  const ClockPresetSpec &preset = digitalClockPresetById(cfg.digital.preset);
  const float sizeMul = kDigitalClockSizeMultiplier;
  const std::string dispTime =
      S.clockTimeAnim().currentText.empty() ? fi.clockTimeText : S.clockTimeAnim().currentText;
  const std::string dispHour =
      S.clockHourAnim().currentText.empty() ? fi.clockHourText : S.clockHourAnim().currentText;
  const std::string dispMin =
      S.clockMinAnim().currentText.empty() ? fi.clockMinText : S.clockMinAnim().currentText;

  const std::string digitalFont =
      resolveFontFamily(preset.preferredFont, preset.fallbackFont, preset.genericFallback);
  const float baseDatePx = std::max(10.f * scale, preset.datePx * sizeMul * u);
  const float baseDateGap = preset.dateGapPx * sizeMul * u;
  const float baseSubPx = std::max(14.f * scale, preset.basePx * 0.24f * sizeMul * u);
  const float baseSubGap = 10.f * u;

  float effDatePx = baseDatePx;
  float effDateGap = baseDateGap;
  float effSubPx = baseSubPx;
  float effSubGap = baseSubGap;

  FontSpec df;
  df.family = digitalFont;
  df.px = std::max(16.f * scale, preset.basePx * sizeMul * u);
  df.weight = preset.weight;
  df.width = preset.width;
  df.round = preset.roundness;
  df.letterSpacingEm = preset.letterSpacingEm;
  df.variable = true;
  df.tabularDigits = true;
  df.padding = 4;

  const bool hasSideDate =
      (preset.layout == ClockPresetLayout::EditorialSide) && cfg.digital.showDate &&
      (!fi.dateWeekdayText.empty() || !fi.dateShortText.empty());
  const bool hasStackedSub =
      (preset.layout == ClockPresetLayout::Stacked) && !fi.clockSubText.empty();
  const bool hasBottomDate = cfg.digital.showDate &&
                             preset.layout != ClockPresetLayout::EditorialSide &&
                             !fi.dateLongText.empty();

  float sideDateColW = 0.f;
  float sideDateColH = 0.f;
  const float dividerW = std::max(1.f, 1.25f * u);
  const float sideLineGap = 5.f * sizeMul * u;

  auto updateSideDate = [&](float px) {
    FontSpec wf;
    wf.family = digitalFont;
    wf.px = std::max(9.f * scale, px);
    wf.weight = 650;
    wf.variable = false;
    wf.padding = 3;
    updateText(out.dateWeekday, fi.dateWeekdayText, wf);

    FontSpec sf = wf;
    sf.weight = 500;
    updateText(out.dateShort, fi.dateShortText, sf);

    sideDateColW = std::max(inkW(out.dateWeekday), inkW(out.dateShort));
    sideDateColH = inkH(out.dateWeekday) + sideLineGap + inkH(out.dateShort);
  };

  auto updateStackedSub = [&](float px) {
    FontSpec sf;
    sf.family = digitalFont;
    sf.px = std::max(10.f * scale, px);
    sf.weight = 650;
    sf.variable = true;
    sf.tabularDigits = true;
    sf.padding = 3;
    updateText(out.clockSub, fi.clockSubText, sf);
  };

  auto updateBottomDate = [&](float px) {
    FontSpec ddf;
    ddf.family = digitalFont;
    ddf.px = std::max(10.f * scale, px);
    ddf.weight = 500;
    ddf.variable = false;
    ddf.padding = 3;
    updateText(out.dateLong, fi.dateLongText, ddf);
  };

  if (hasSideDate)
    updateSideDate(effDatePx);
  if (hasStackedSub)
    updateStackedSub(effSubPx);
  if (hasBottomDate)
    updateBottomDate(effDatePx);

  float clockW = 180.f * u, clockH = 130.f * u;
  auto measureDigital = [&]() {
    if (preset.layout == ClockPresetLayout::Stacked) {
      updateText(out.clockHour, dispHour, df);
      updateText(out.clockMin, dispMin, df);
      const float avgLineInk = 0.5f * (inkH(out.clockHour) + inkH(out.clockMin));
      const float lineGap = std::max(2.f * u, float(df.px) * preset.lineGapRatio - avgLineInk);
      clockW = std::max(inkW(out.clockHour), inkW(out.clockMin));
      clockH = inkH(out.clockHour) + lineGap + inkH(out.clockMin);
      if (hasStackedSub) {
        clockW = std::max(clockW, inkW(out.clockSub));
        clockH += effSubGap + inkH(out.clockSub);
      }
    } else {
      updateText(out.clockTime, dispTime, df);
      clockW = inkW(out.clockTime);
      clockH = inkH(out.clockTime);
      if (hasSideDate) {
        clockW += effDateGap + dividerW + effDateGap + sideDateColW;
        clockH = std::max(clockH, sideDateColH);
      }
    }
    if (hasBottomDate) {
      clockW = std::max(clockW, inkW(out.dateLong));
      clockH += effDateGap + inkH(out.dateLong);
    }
  };

  measureDigital();
  const float maxAllowedW = float(W) * 0.86f;
  const float maxAllowedH = float(H) * 0.54f;
  if ((clockW > maxAllowedW || clockH > maxAllowedH) && clockW > 1.f && clockH > 1.f) {
    float shrinkW = clockW > maxAllowedW ? (maxAllowedW / clockW) : 1.f;
    float shrinkH = clockH > maxAllowedH ? (maxAllowedH / clockH) : 1.f;
    float shrink = std::min(shrinkW, shrinkH);
    df.px = std::max(double(16.f * scale), df.px * double(shrink));
    effDatePx = baseDatePx * shrink;
    effDateGap = baseDateGap * shrink;
    effSubPx = baseSubPx * shrink;
    effSubGap = baseSubGap * shrink;
    if (hasSideDate)
      updateSideDate(effDatePx);
    if (hasStackedSub)
      updateStackedSub(effSubPx);
    if (hasBottomDate)
      updateBottomDate(effDatePx);
    measureDigital();
  }

  float quoteW = 0.f, quoteH = 0.f;
  if (cfg.quoteEnable && !cfg.quoteText.empty()) {
    FontSpec qf;
    qf.family = cfg.fontExpressive;
    qf.px = std::max(10.f * scale, 16.f * u);
    qf.weight = 400;
    qf.variable = false;
    qf.padding = 2;
    qf.maxWidth = int(std::max(120.f * scale, float(W) * 0.7f));
    updateText(out.quoteText, cfg.quoteText, qf);
    quoteW = inkW(out.quoteText);
    quoteH = inkH(out.quoteText);
    clockW = std::max(clockW, quoteW);
  }

  LockMetrics lm;
  lm.W = float(W);
  lm.H = float(H);
  lm.scale = scale;
  lm.userTextW = inkW(out.userText);
  lm.langTextW = inkW(out.kbText);
  lm.capsTextW = fi.capsLock ? (inkW(out.capsBadge) + 10.f * u) : 0.f;
  lm.batteryTextW = fi.batteryAvailable ? inkW(out.batText) : 0.f;
  lm.batteryAvailable = fi.batteryAvailable;
  lm.fingerprintsConfigured = fi.fingerprintsConfigured;
  lm.clockW = std::max(1.f, clockW);
  lm.clockH = std::max(1.f, clockH);
  lm.quoteW = quoteW;
  lm.quoteH = quoteH;
  lm.passwordWidth = S.pillWidth();

  LockLayout L = makeLockLayout(lm, cfg, S.shakeX() * u);
  // If narrow screen shrank uBar, rescale toolbar text proportionally so proportions stay exact.
  if (L.uBar < u * 0.96f) {
    labelF.px = std::max(8.f * scale, 15.f * L.uBar);
    numF.px = labelF.px;
    updateText(out.userText, fi.userText.empty() ? "user" : fi.userText, labelF);
    updateText(out.kbText, dispLayout.empty() ? "en" : dispLayout, labelF);
    if (fi.capsLock) {
      FontSpec cf = labelF;
      cf.px = std::max(7.f * scale, 11.f * L.uBar);
      cf.weight = 650;
      updateText(out.capsBadge, "CAPS", cf);
    }
    if (fi.batteryAvailable)
      updateText(out.batText, std::to_string(std::clamp(fi.batteryPercent, 0, 100)), numF);
    lm.userTextW = inkW(out.userText);
    lm.langTextW = inkW(out.kbText);
    lm.capsTextW = fi.capsLock ? (inkW(out.capsBadge) + 10.f * L.uBar) : 0.f;
    lm.batteryTextW = fi.batteryAvailable ? inkW(out.batText) : 0.f;
    L = makeLockLayout(lm, cfg, S.shakeX() * L.uBar);
  }
  // Ellipsize username cleanly if it hit the responsive anti-clipping cap.
  if (inkW(out.userText) > L.maxUserTextW + 1.f) {
    FontSpec uf = labelF;
    uf.maxWidth = std::max(16, int(L.maxUserTextW));
    updateText(out.userText, fi.userText.empty() ? "user" : fi.userText, uf);
  }
  fi.layout = L;

  drawDigitalClock(out, fi, ac, W, H, scale, u, L.clock.clockBox, S.clockAlpha(),
                   effSubGap, effDateGap);
  if (S.clockAlpha() > 0.002f && cfg.quoteEnable && !cfg.quoteText.empty() &&
      L.clock.quoteBox.valid()) {
    const Box &qb = L.clock.quoteBox;
    const float qy = qb.cy() + S.clockOffsetY() * u;
    Xform xf{qb.cx(), qy, 1.f, 0.f};
    blitTextRaised(pText_, out.quoteText, qb.cx() - float(out.quoteText.w) * 0.5f,
                   qy - float(out.quoteText.h) * 0.5f, xf, ac.colOnLayer0, ac.colShadow,
                   S.clockAlpha(), u, W, H);
  }
  drawNotifications(out, fi, ac, W, H, scale, u);
  drawToolbars(out, fi, ac, W, H, scale, u, L);

  glDisable(GL_BLEND);
}

void Renderer::drawWindowSlices(OutputGL &out, const FrameInfo &fi, int W, int H, float scale) {
  if (!pWinSlice_ || !out.deskTex || out.deskW <= 0 || out.deskH <= 0 || out.windows.empty())
    return;
  const Scene &S = *fi.scene;
  const bool exiting = S.unlocking();
  const float enterElapsed = S.enterElapsedSec();
  if (!exiting && enterElapsed >= kScatterFadeDurationSec)
    return;
  const float exitProg = S.exitProgress();

  float dcx = 1.f, dcy = 1.f;
  coverFor(out.deskW, out.deskH, W, H, dcx, dcy);

  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, out.deskTex);
  glUseProgram(pWinSlice_);
  setU1i(pWinSlice_, "uDesk", 0);
  setU2(pWinSlice_, "uDeskCover", dcx, dcy);
  setU2(pWinSlice_, "uDeskSize", float(out.deskW), float(out.deskH));

  for (const WindowSlice &ws : out.windows) {
    const ScatterTransform st =
        evalWindowScatter(ws, enterElapsed, exiting, exitProg, float(W), float(H), scale);
    if (st.alpha <= 0.002f || st.w <= 0.5f || st.h <= 0.5f)
      continue;
    setU4(pWinSlice_, "uUvRect", ws.u0, ws.v0, ws.u1, ws.v1);
    setU2(pWinSlice_, "uHalfSize", st.w * 0.5f, st.h * 0.5f);
    setU1(pWinSlice_, "uRadius", st.cornerRadiusPx);
    setU1(pWinSlice_, "uAlpha", st.alpha);
    drawQuad(pWinSlice_, st.x, st.y, st.w, st.h, W, H, false);
  }
}

void Renderer::drawDigitalClock(OutputGL &out, const FrameInfo &fi, const AppearanceColors &ac,
                                int W, int H, float scale, float u, const Box &box, float alpha,
                                float subGap, float dateGap) {
  (void)scale;
  if (alpha <= 0.002f)
    return;
  const Scene &S = *fi.scene;
  const LockConfig &cfg = *fi.cfg;
  const ClockPresetSpec &preset = digitalClockPresetById(cfg.digital.preset);
  const float sizeMul = kDigitalClockSizeMultiplier;
  Rgba fg = clockColor(*fi.pal, cfg.digital.colorRole);
  Rgba dateFg = withAlpha(fg, 0.86f);
  const float clkScale = S.clockScale();
  const float clkY = S.clockOffsetY() * u;
  Xform xf{box.cx(), box.cy(), clkScale, clkY};

  float y = box.y;
  if (preset.layout == ClockPresetLayout::Stacked) {
    float effSubH = (!fi.clockSubText.empty() && out.clockSub.tex)
                        ? (subGap + inkH(out.clockSub))
                        : 0.f;
    float effDateH = (cfg.digital.showDate && !fi.dateLongText.empty() && out.dateLong.tex)
                         ? (dateGap + inkH(out.dateLong))
                         : 0.f;
    float timeStackH = std::max(0.f, box.h - effSubH - effDateH);
    float lineGap = std::max(2.f * u, timeStackH - inkH(out.clockHour) - inkH(out.clockMin));

    Xform hxf = xf;
    hxf.ty += S.clockHourAnim().offsetY * u;
    float hAlpha = alpha * std::clamp(S.clockHourAnim().opacity, 0.f, 1.f);
    blitTextRaised(pText_, out.clockHour, box.cx() - float(out.clockHour.w) * 0.5f,
                   y - texPad(out.clockHour), hxf, fg, ac.colShadow, hAlpha, u, W, H);
    y += inkH(out.clockHour) + lineGap;

    Xform mxf = xf;
    mxf.ty += S.clockMinAnim().offsetY * u;
    float mAlpha = alpha * std::clamp(S.clockMinAnim().opacity, 0.f, 1.f);
    blitTextRaised(pText_, out.clockMin, box.cx() - float(out.clockMin.w) * 0.5f,
                   y - texPad(out.clockMin), mxf, fg, ac.colShadow, mAlpha, u, W, H);
    y += inkH(out.clockMin);

    if (effSubH > 0.f) {
      y += subGap;
      blitTextRaised(pText_, out.clockSub, box.cx() - float(out.clockSub.w) * 0.5f,
                     y - texPad(out.clockSub), xf, withAlpha(fg, 0.88f), ac.colShadow, alpha, u,
                     W, H);
      y += inkH(out.clockSub);
    }

    if (effDateH > 0.f) {
      y += dateGap;
      blitTextRaised(pText_, out.dateLong, box.cx() - float(out.dateLong.w) * 0.5f,
                     y - texPad(out.dateLong), xf, dateFg, ac.colShadow, alpha, u, W, H);
    }
  } else if (preset.layout == ClockPresetLayout::EditorialSide && cfg.digital.showDate &&
             (out.dateWeekday.tex || out.dateShort.tex)) {
    float sideGap = dateGap;
    float dividerW = std::max(1.f, 1.25f * u);
    float sideLineGap = 5.f * sizeMul * u;
    float sideColW = std::max(inkW(out.dateWeekday), inkW(out.dateShort));
    float sideColH = inkH(out.dateWeekday) + sideLineGap + inkH(out.dateShort);
    float totalW = inkW(out.clockTime) + sideGap + dividerW + sideGap + sideColW;
    float startX = box.cx() - totalW * 0.5f;

    Xform txf = xf;
    txf.ty += S.clockTimeAnim().offsetY * u;
    float tAlpha = alpha * std::clamp(S.clockTimeAnim().opacity, 0.f, 1.f);
    blitTextRaised(pText_, out.clockTime, startX - texPad(out.clockTime),
                   box.cy() - float(out.clockTime.h) * 0.5f, txf, fg, ac.colShadow, tAlpha, u, W, H);

    float divX = startX + inkW(out.clockTime) + sideGap + dividerW * 0.5f;
    float divH = std::max(sideColH + 8.f * u, inkH(out.clockTime) * 0.68f);
    float divCx = box.cx() + (divX - box.cx()) * clkScale;
    drawRRect(W, H, divCx, box.cy() + clkY, dividerW * 0.5f * clkScale,
              divH * 0.5f * clkScale, dividerW * 0.5f * clkScale, withAlpha(fg, 0.42f),
              {0, 0, 0, 0}, 0.f, 0.f, 0.f, {0, 0, 0, 0}, 0.f, alpha);

    float sideX = divX + dividerW * 0.5f + sideGap;
    float sideY = box.cy() - sideColH * 0.5f;
    if (out.dateWeekday.tex) {
      blitTextRaised(pText_, out.dateWeekday, sideX - texPad(out.dateWeekday),
                     sideY - texPad(out.dateWeekday), xf, fg, ac.colShadow, alpha, u, W, H);
      sideY += inkH(out.dateWeekday) + sideLineGap;
    }
    if (out.dateShort.tex) {
      blitTextRaised(pText_, out.dateShort, sideX - texPad(out.dateShort),
                     sideY - texPad(out.dateShort), xf, withAlpha(fg, 0.78f), ac.colShadow, alpha,
                     u, W, H);
    }
  } else {
    Xform txf = xf;
    txf.ty += S.clockTimeAnim().offsetY * u;
    float tAlpha = alpha * std::clamp(S.clockTimeAnim().opacity, 0.f, 1.f);
    blitTextRaised(pText_, out.clockTime, box.cx() - float(out.clockTime.w) * 0.5f,
                   y - texPad(out.clockTime), txf, fg, ac.colShadow, tAlpha, u, W, H);
    y += inkH(out.clockTime);
    if (cfg.digital.showDate && !fi.dateLongText.empty() && out.dateLong.tex) {
      y += dateGap;
      blitTextRaised(pText_, out.dateLong, box.cx() - float(out.dateLong.w) * 0.5f,
                     y - texPad(out.dateLong), xf, dateFg, ac.colShadow, alpha, u, W, H);
    }
  }
}

void Renderer::drawToolbars(OutputGL &out, const FrameInfo &fi, const AppearanceColors &ac, int W,
                            int H, float scale, float u, LockLayout &L) {
  (void)scale;
  const Scene &S = *fi.scene;
  const LockConfig &cfg = *fi.cfg;
  const float tbAlpha = std::clamp(S.toolbarOpacity(), 0.f, 1.f);
  const float tbScale = std::max(0.5f, S.toolbarScale());
  const float tbY = S.toolbarOffsetY() * u;
  if (tbAlpha <= 0.002f)
    return;

  const float ub = L.uBar;
  const float barR = L.mainIsland.h * 0.5f;
  const float shSigma = 9.f * ub;
  const Rgba noCol{0, 0, 0, 0};

  auto drawIslandBg = [&](const Box &b) {
    if (!b.valid())
      return;
    drawRRect(W, H, b.cx(), b.cy() + tbY, b.w * 0.5f * tbScale, b.h * 0.5f * tbScale,
              barR * tbScale, ac.colSurfaceContainer, ac.colShadow, 1.f * ub, shSigma, 1.f * ub,
              noCol, 0.f, tbAlpha);
  };

  // ---- 1. Left Island (Username + Keyboard layout) ----
  if (L.leftIsland.valid()) {
    drawIslandBg(L.leftIsland);
    Xform xf{L.leftIsland.cx(), L.leftIsland.cy(), tbScale, tbY};

    updateSymbol(out.userIcon, "account_circle", 22.f * ub, true);
    float uStartX = L.userPair.x + 10.f * ub;
    blitText(pText_, out.userIcon, uStartX, L.userPair.cy() - float(out.userIcon.h) * 0.5f, xf,
             ac.colOnSurfaceVariant, tbAlpha, W, H);
    blitText(pText_, out.userText, uStartX + inkW(out.userIcon) + 4.f * ub - texPad(out.userText),
             L.userPair.cy() - float(out.userText.h) * 0.5f, xf, ac.colOnSurfaceVariant, tbAlpha, W,
             H);

    updateSymbol(out.kbIcon, "keyboard_alt", 22.f * ub, true);
    float kStartX = L.layoutPair.x;
    blitText(pText_, out.kbIcon, kStartX - texPad(out.kbIcon),
             L.layoutPair.cy() - float(out.kbIcon.h) * 0.5f, xf, ac.colOnSurfaceVariant, tbAlpha, W,
             H);
    Xform kxf = xf;
    kxf.ty += S.layoutAnim().offsetY * ub;
    float kAlpha = tbAlpha * std::clamp(S.layoutAnim().opacity, 0.f, 1.f);
    blitText(pText_, out.kbText, kStartX + inkW(out.kbIcon) + 8.f * ub - texPad(out.kbText),
             L.layoutPair.cy() - float(out.kbText.h) * 0.5f, kxf, ac.colOnSurfaceVariant, kAlpha, W,
             H);
    if (fi.capsLock && out.capsBadge.tex) {
      float cx = kStartX + inkW(out.kbIcon) + 8.f * ub + inkW(out.kbText) + 6.f * ub;
      float cw = inkW(out.capsBadge) + 8.f * ub;
      float ch = inkH(out.capsBadge) + 4.f * ub;
      float scx = L.leftIsland.cx() + (cx + cw * 0.5f - L.leftIsland.cx()) * tbScale;
      float scy = L.leftIsland.cy() + tbY + (L.layoutPair.cy() - L.leftIsland.cy()) * tbScale;
      drawRRect(W, H, scx, scy, cw * 0.5f * tbScale, ch * 0.5f * tbScale, 6.f * ub * tbScale,
                ac.colSecondaryContainer, noCol, 0.f, 0.f, 0.f, noCol, 0.f, tbAlpha);
      blitText(pText_, out.capsBadge, cx + 4.f * ub - texPad(out.capsBadge),
               L.layoutPair.cy() - float(out.capsBadge.h) * 0.5f, xf, ac.colOnSecondaryContainer,
               tbAlpha, W, H);
    }
  }

  // ---- 2. Main Island (optional fingerprint + passwordBox + confirmButton) ----
  if (L.mainIsland.valid()) {
    drawIslandBg(L.mainIsland);
    Xform xf{L.mainIsland.cx(), L.mainIsland.cy(), tbScale, tbY};

    if (fi.fingerprintsConfigured && L.fingerprint.valid()) {
      updateSymbol(out.fpIcon, "fingerprint", 23.f * ub, true);
      blitText(pText_, out.fpIcon, L.fingerprint.cx() - float(out.fpIcon.w) * 0.5f,
               L.fingerprint.cy() - float(out.fpIcon.h) * 0.5f, xf, ac.colOnSurfaceVariant,
               tbAlpha, W, H);
    }

    // Recessed passwordBox pill (colLayer1, shifted by ErrorShake)
    float pCx, pCy, pW, pH;
    xf.rect(L.passwordBox.x, L.passwordBox.y, L.passwordBox.w, L.passwordBox.h, pCx, pCy, pW, pH);
    drawRRect(W, H, pCx + pW * 0.5f, pCy + pH * 0.5f, pW * 0.5f, pH * 0.5f, pH * 0.5f,
              ac.colLayer1, noCol, 0.f, 0.f, 0.f, noCol, 0.f, tbAlpha);

    if (fi.passwordEmpty && S.slots().empty()) {
      FontSpec pf;
      pf.family = cfg.fontMain;
      pf.px = std::max(10.f * scale, 15.f * ub);
      pf.weight = 450;
      pf.width = 100;
      pf.variable = true;
      pf.padding = 2;
      pf.maxWidth = std::max(20, int(L.passwordBox.w - 20.f * ub));
      const char *ph = S.unlockFailed() ? "Incorrect password" : "Enter password";
      updateText(out.placeholderText, ph, pf);
      blitText(pText_, out.placeholderText, L.passwordBox.x + 10.f * ub,
               L.passwordBox.cy() - float(out.placeholderText.h) * 0.5f, xf, ac.colSubtext,
               tbAlpha, W, H);
    } else {
      drawPasswordChars(out, fi, ac, W, H, scale, ub, L.passwordBox, tbAlpha, tbScale,
                        L.mainIsland.cx(), L.mainIsland.cy(), tbY);
    }

    // Confirm button (colPrimary, disabled 0.4 opacity while verifying)
    const char *cIcon = "arrow_right_alt";
    if (S.targetAction() == TargetAction::Poweroff)
      cIcon = "power_settings_new";
    else if (S.targetAction() == TargetAction::Reboot)
      cIcon = "restart_alt";
    else if (S.ctrlHeld())
      cIcon = "coffee";
    updateSymbol(out.confirmIcon, cIcon, 24.f * ub, false);

    float cHov = std::clamp(S.hover(DockButton::Confirm), 0.f, 1.f);
    Rgba cFill = mix(ac.colPrimary, ac.colPrimaryHover, cHov);
    float cAlpha = tbAlpha * (S.verifying() ? 0.4f : 1.f);
    Rgba cFg = S.verifying() ? ac.colSubtext : ac.colOnPrimary;
    float bx, by, bw, bh;
    xf.rect(L.confirmBtn.x, L.confirmBtn.y, L.confirmBtn.w, L.confirmBtn.h, bx, by, bw, bh);
    drawRRect(W, H, bx + bw * 0.5f, by + bh * 0.5f, bw * 0.5f, bh * 0.5f, bh * 0.5f, cFill, noCol,
              0.f, 0.f, 0.f, noCol, 0.f, cAlpha, &S.ripple(DockButton::Confirm),
              ac.colPrimaryActive);
    blitText(pText_, out.confirmIcon, L.confirmBtn.cx() - float(out.confirmIcon.w) * 0.5f,
             L.confirmBtn.cy() - float(out.confirmIcon.h) * 0.5f, xf, cFg, cAlpha, W, H);
  }

  // ---- 3. Right Island (Battery + Sleep + Poweroff + Reboot) ----
  if (L.rightIsland.valid()) {
    drawIslandBg(L.rightIsland);
    Xform xf{L.rightIsland.cx(), L.rightIsland.cy(), tbScale, tbY};

    if (fi.batteryAvailable && L.batteryPair.valid()) {
      updateSymbol(out.batIcon, fi.batteryCharging ? "bolt" : "battery_android_full", 22.f * ub,
                   true);
      Rgba bCol = (fi.batteryLow && !fi.batteryCharging) ? ac.colError : ac.colOnSurfaceVariant;
      float bStartX = L.batteryPair.x + 10.f * ub;
      blitText(pText_, out.batIcon, bStartX, L.batteryPair.cy() - float(out.batIcon.h) * 0.5f, xf,
               bCol, tbAlpha, W, H);
      blitText(pText_, out.batText, bStartX + float(out.batIcon.w) + 4.f * ub,
               L.batteryPair.cy() - float(out.batText.h) * 0.5f, xf, bCol, tbAlpha, W, H);
    }

    auto drawIconBtn = [&](const Box &b, DockButton id, TextTex &ic, const char *sym) {
      if (!b.valid())
        return;
      updateSymbol(ic, sym, 22.f * ub, false);
      float hov = std::clamp(S.hover(id), 0.f, 1.f);
      float tog = std::clamp(S.toggled(id), 0.f, 1.f);
      Rgba offBg = mix(withAlpha(ac.colLayer1Hover, 0.f), ac.colLayer1Hover, hov);
      Rgba onBg = mix(ac.colSecondaryContainer, ac.colSecondaryContainerHover, hov);
      Rgba fill = mix(offBg, onBg, tog);
      Rgba rip = mix(ac.colLayer1Active, ac.colSecondaryContainerActive, tog);
      Rgba fg = mix(ac.colOnSurfaceVariant, ac.colOnSecondaryContainer, tog);
      float bx, by, bw, bh;
      xf.rect(b.x, b.y, b.w, b.h, bx, by, bw, bh);
      drawRRect(W, H, bx + bw * 0.5f, by + bh * 0.5f, bw * 0.5f, bh * 0.5f, bh * 0.5f, fill, noCol,
                0.f, 0.f, 0.f, noCol, 0.f, tbAlpha, &S.ripple(id), rip);
      blitText(pText_, ic, b.cx() - float(ic.w) * 0.5f, b.cy() - float(ic.h) * 0.5f, xf, fg,
               tbAlpha, W, H);
    };

    if (cfg.showPower) {
      drawIconBtn(L.sleepBtn, DockButton::Sleep, out.sleepIcon, "dark_mode");
      drawIconBtn(L.powerBtn, DockButton::Poweroff, out.powerIcon, "power_settings_new");
      drawIconBtn(L.rebootBtn, DockButton::Reboot, out.rebootIcon, "restart_alt");
    }
  }
}

void Renderer::drawPasswordChars(OutputGL &out, const FrameInfo &fi, const AppearanceColors &ac,
                                 int W, int H, float scale, float uBar, const Box &passBox,
                                 float tbAlpha, float tbScale, float pivotX, float pivotY,
                                 float offsetY) {
  (void)out;
  (void)fi;
  (void)scale;
  const Scene &S = *fi.scene;
  const auto &slots = S.slots();
  const float charSize = Scene::kCharSize * uBar * tbScale;
  const float groupStart = S.groupStartX() * uBar * tbScale;
  const float dotDiameter = Scene::kShapeRestSize * uBar * tbScale;

  float bx = pivotX + (passBox.x - pivotX) * tbScale;
  float by = pivotY + (passBox.y - pivotY) * tbScale + offsetY;
  float bw = passBox.w * tbScale;
  float bh = passBox.h * tbScale;

  float ua[kMaxShapeInstances * 4] = {};
  float ubArr[kMaxShapeInstances * 4] = {};
  const size_t total = slots.size();
  const size_t start = total > size_t(kMaxShapeInstances) ? total - kMaxShapeInstances : 0;
  int n = 0;
  for (size_t i = start; i < total && n < kMaxShapeInstances; ++i, ++n) {
    const PasswordCharSlot &sl = slots[i];
    const float slotScale = std::max(sl.scale(), 0.f);
    const float hs = dotDiameter * 0.5f * slotScale;
    ua[n * 4 + 0] = groupStart + float(sl.pos) * charSize + charSize * 0.5f;
    ua[n * 4 + 1] = bh * 0.5f;
    ua[n * 4 + 2] = hs;
    ua[n * 4 + 3] = sl.rotationRad();
    ubArr[n * 4 + 0] = float(sl.shape);
    ubArr[n * 4 + 1] = std::clamp(sl.opacity.val, 0.f, 1.f);
    ubArr[n * 4 + 2] = std::clamp(sl.colorT.val, 0.f, 1.f);
    ubArr[n * 4 + 3] = sl.morph();
  }

  glUseProgram(pShapes_);
  setU1i(pShapes_, "uN", n);
  glUniform4fv(glGetUniformLocation(pShapes_, "uA"), kMaxShapeInstances, ua);
  glUniform4fv(glGetUniformLocation(pShapes_, "uB"), kMaxShapeInstances, ubArr);
  setUC(pShapes_, "uColStart", ac.colPrimary);
  setUC(pShapes_, "uColEnd", ac.colOnLayer1);
  // OpacityMask matching LockSurface.qml: width = passwordBox.width - 8, radius = height / 2
  float clipW = std::max(1.f, bw - 8.f * uBar * tbScale);
  setU4(pShapes_, "uClipBox", bw * 0.5f, bh * 0.5f, clipW * 0.5f, bh * 0.5f);
  setU1(pShapes_, "uClipR", bh * 0.5f);
  setU1(pShapes_, "uAlpha", tbAlpha);
  drawQuad(pShapes_, bx, by, bw, bh, W, H, false);
}

void Renderer::drawNotifications(OutputGL &out, const FrameInfo &fi, const AppearanceColors &ac,
                                 int W, int H, float scale, float u) {
  const Scene &S = *fi.scene;
  const Palette &pal = *fi.pal;
  const LockConfig &cfg = *fi.cfg;
  const float alpha = S.notifAlpha();
  if (!cfg.showNotifications || alpha <= 0.002f || fi.notifications.empty())
    return;

  const size_t shown = std::min<size_t>(fi.notifications.size(), size_t(kMaxNotificationGroups));
  const int extra = int(fi.notifications.size()) - int(shown);

  // Top-center borderless, shadowless tonal M3 Expressive pills matching the bottom password bar.
  const Rgba noCol{0, 0, 0, 0};
  const float pillW = std::min(float(W) - 32.f * u,
                               std::max(260.f * scale,
                                        std::clamp(0.22f * float(W), 280.f * u, 380.f * u)));
  const float pillHh = std::max(20.f * scale, 24.f * u);
  const float pillR = pillHh;
  const float padInset = std::max(6.f * scale, 7.f * u);
  const float iconR = std::max(10.f * scale, pillHh - padInset);
  const float padRight = 14.f * u;
  const float gap = 8.f * u;
  const float cx = float(W) * 0.5f;
  const float pillLeft = cx - pillW * 0.5f;
  const float pillRight = cx + pillW * 0.5f;
  const float top = std::clamp(0.032f * float(H), 20.f * u, 40.f * u) + S.notifOffsetY() * u;

  FontSpec appF;
  appF.family = cfg.fontMain;
  appF.px = std::clamp(14.f * u, 11.f * scale, 17.f * scale);
  appF.weight = 550;
  appF.variable = false;
  appF.padding = 2;

  FontSpec metaF = appF;
  metaF.weight = 450;
  metaF.px = std::clamp(12.f * u, 10.f * scale, 14.f * scale);

  FontSpec monoF = appF;
  monoF.weight = 600;
  monoF.px = std::clamp(13.5f * u, 10.f * scale, 17.f * scale);

  FontSpec badgeF = metaF;
  badgeF.weight = 650;
  badgeF.px = std::clamp(11.f * u, 9.f * scale, 13.f * scale);

  updateSymbol(out.notifFallback, "notifications", std::round(iconR * 1.15f), false);

  for (size_t i = 0; i < shown; ++i) {
    const NotifGroup &g = fi.notifications[i];
    const float cardCy = top + pillHh + float(i) * (pillHh * 2.f + gap);

    // Outer pill surface: strictly borderless & shadowless.
    drawRRect(W, H, cx, cardCy, pillW * 0.5f, pillHh, pillR, ac.colSurfaceContainer, noCol, 0.f,
              0.f, 0.f, noCol, 0.f, alpha);

    // Leading circular app icon badge (concentric with outer pill radius).
    const float iconCx = pillLeft + padInset + iconR;
    drawRRect(W, H, iconCx, cardCy, iconR, iconR, iconR, ac.colSecondaryContainer, noCol, 0.f,
              0.f, 0.f, noCol, 0.f, alpha);

    const int iconPx = std::max(12, int(std::round(iconR * 1.25f)));
    updateIcon(out.notifIcon[i], g.icon, iconPx);
    if (out.notifIcon[i].tex && out.notifIcon[i].w > 0) {
      const float sz = float(iconPx);
      glActiveTexture(GL_TEXTURE0);
      glBindTexture(GL_TEXTURE_2D, out.notifIcon[i].tex);
      glUseProgram(pIcon_);
      setU1i(pIcon_, "uTex", 0);
      setU4(pIcon_, "uTint", 1.f, 1.f, 1.f, 1.f);
      setU1(pIcon_, "uAlpha", alpha);
      drawQuad(pIcon_, iconCx - sz * 0.5f, cardCy - sz * 0.5f, sz, sz, W, H, false);
    } else if (!g.monogram.empty()) {
      updateText(out.notifMono[i], g.monogram, monoF);
      Xform mxf{iconCx, cardCy, 1.f, 0.f};
      blitText(pText_, out.notifMono[i], iconCx - float(out.notifMono[i].w) * 0.5f,
               cardCy - float(out.notifMono[i].h) * 0.5f, mxf, ac.colOnSecondaryContainer, alpha, W,
               H);
    } else {
      Xform ixf{iconCx, cardCy, 1.f, 0.f};
      blitText(pText_, out.notifFallback, iconCx - float(out.notifFallback.w) * 0.5f,
               cardCy - float(out.notifFallback.h) * 0.5f, ixf, ac.colOnSecondaryContainer, alpha,
               W, H);
    }

    // Trailing age label on the single horizontal centerline.
    updateText(out.notifMeta[i], g.ageLabel, metaF);
    const float ageRight = pillRight - padRight;
    const float ageLeft = ageRight - inkW(out.notifMeta[i]);
    Xform txf{cx, cardCy, 1.f, 0.f};
    blitText(pText_, out.notifMeta[i], ageLeft - texPad(out.notifMeta[i]),
             cardCy - float(out.notifMeta[i].h) * 0.5f, txf, ac.colOnSurfaceVariant, alpha, W, H);

    // Optional inline tonal count pill immediately left of the age label.
    float nameMaxRight = ageLeft - 10.f * u;
    if (g.count > 1) {
      std::string cnt = g.count > 9 ? "9+" : std::to_string(g.count);
      updateText(out.notifCount[i], cnt, badgeF);
      const float bHh = std::max(9.f * scale, 10.f * u);
      const float bHw = std::max(bHh, inkW(out.notifCount[i]) * 0.5f + 7.f * u);
      const float bRight = ageLeft - 8.f * u;
      const float bCx = bRight - bHw;
      drawRRect(W, H, bCx, cardCy, bHw, bHh, bHh, pal.primaryContainer, noCol, 0.f, 0.f, 0.f,
                noCol, 0.f, alpha);
      Xform bxf{bCx, cardCy, 1.f, 0.f};
      blitText(pText_, out.notifCount[i], bCx - float(out.notifCount[i].w) * 0.5f,
               cardCy - float(out.notifCount[i].h) * 0.5f, bxf, pal.onPrimaryContainer, alpha, W,
               H);
      nameMaxRight = (bRight - bHw * 2.f) - 10.f * u;
    }

    // Redacted app name left-aligned on the same centerline, ellipsized before badges.
    const float textX = iconCx + iconR + 10.f * u;
    FontSpec nameF = appF;
    nameF.maxWidth = std::max(32, int(nameMaxRight - textX));
    updateText(out.notifApp[i], g.app, nameF);
    blitText(pText_, out.notifApp[i], textX - texPad(out.notifApp[i]),
             cardCy - float(out.notifApp[i].h) * 0.5f, txf, pal.onSurface, alpha, W, H);
  }

  if (extra > 0) {
    FontSpec moreF = metaF;
    moreF.weight = 500;
    updateText(out.notifMore, "+" + std::to_string(extra) + " more", moreF);
    const float moreHh = std::max(12.f * scale, inkH(out.notifMore) * 0.5f + 5.f * u);
    const float moreHw = inkW(out.notifMore) * 0.5f + 12.f * u;
    const float moreCy = top + float(shown) * (pillHh * 2.f + gap) + moreHh;
    drawRRect(W, H, cx, moreCy, moreHw, moreHh, moreHh, ac.colSurfaceContainer, noCol, 0.f, 0.f,
              0.f, noCol, 0.f, alpha);
    Xform mxf{cx, moreCy, 1.f, 0.f};
    blitText(pText_, out.notifMore, cx - float(out.notifMore.w) * 0.5f,
             moreCy - float(out.notifMore.h) * 0.5f, mxf, ac.colOnSurfaceVariant, alpha, W, H);
  }
}

} // namespace llock
