#include "renderer.h"
#include "clock_presets.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "shapes.h"

namespace llock {

namespace {
constexpr float kPi = 3.14159265358979f;
constexpr float kDeg2Rad = kPi / 180.f;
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
float sdPentagon(vec2 p, float r) {
  const vec3 k = vec3(0.809016994, 0.587785252, 0.726542528);
  p.x = abs(p.x);
  p -= 2.0 * min(dot(vec2(-k.x, k.y), p), 0.0) * vec2(-k.x, k.y);
  p -= 2.0 * min(dot(vec2(k.x, k.y), p), 0.0) * vec2(k.x, k.y);
  p -= vec2(clamp(p.x, -r * k.z, r * k.z), r);
  return length(p) * sign(p.y);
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
  } else if (id == 4) { // PwSimpleDot
    d = length(q) - 1.0;
  } else if (id == 5) { // PwPentagon
    d = sdPentagon(q, 0.64) - 0.16;
  } else { // PwCookiePill
    vec2 rq = vec2(q.x - q.y, q.x + q.y) * 0.70710678;
    d = sdRoundBox(rq, vec2(0.80, 0.42), 0.42);
  }
  if (id <= 4) {
    float dCircle = length(q) - 1.0;
    d = mix(d, dCircle, clamp(morph, 0.0, 1.0));
  }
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

// CookieClock.qml shader: pass 0 = body + shadow + MinuteMarks + optional HourMarks + hollow hour hand
// pass 1 = minute hand + fill/classic hour hand + second hand + center dot
const char *kCookieFS = R"(#version 300 es
precision highp float;
uniform vec2 uCenter;
uniform float uR;          // implicitSize * 0.5 (115*u)
uniform float uScale;      // u unit in device px
uniform int uSides;
uniform int uUseSine;
uniform float uCookieRot;  // radians
uniform int uDialStyle;    // 0=none, 1=dots, 2=full, 3=numbers
uniform int uHourMarks;    // 0/1
uniform int uHourStyle;    // 0=hide, 1=fill, 2=hollow, 3=classic
uniform int uMinStyle;     // 0=hide, 1=bold, 2=medium, 3=thin, 4=classic
uniform int uSecStyle;     // 0=hide, 1=dot, 2=line, 3=classic
uniform float uHourAng;    // radians (0 = +X, QML -90 = top)
uniform float uMinAng;
uniform float uSecAng;
uniform int uPass;
uniform vec4 uBgCol;
uniform vec4 uOnBgCol;
uniform vec4 uShadowCol;
uniform vec4 uHourMarkBg;
uniform vec4 uHourMarkFg;
uniform vec4 uHourCol;
uniform vec4 uMinCol;
uniform vec4 uSecCol;
uniform vec4 uCenterCol;
uniform float uAlpha;
in vec2 vLocal;
out vec4 o;
const float PI = 3.14159265;
const float HALF_PI = 1.57079633;

float sdSeg(vec2 p, vec2 a, vec2 b, float r) {
  vec2 pa = p - a, ba = b - a;
  float h = clamp(dot(pa, ba) / max(dot(ba, ba), 1e-6), 0.0, 1.0);
  return length(pa - ba * h) - r;
}
float sdRoundBox(vec2 p, vec2 b, float r) {
  float rr = clamp(r, 0.0, min(b.x, b.y));
  vec2 q = abs(p) - b + rr;
  return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - rr;
}
vec2 rot2(vec2 p, float a) {
  float c = cos(a), s = sin(a);
  return vec2(c * p.x + s * p.y, -s * p.x + c * p.y);
}
float sdCookie(vec2 p) {
  float r = length(p);
  if (uSides <= 1)
    return r - uR;
  float n = float(clamp(uSides, 2, 40));
  float ang = atan(p.y, p.x) - uCookieRot;
  float R = uR;
  float dR = 0.0;
  if (uUseSine != 0) {
    float amp = uR / 25.0;
    float phase = ang * n + HALF_PI;
    R = (uR - amp) + sin(phase) * amp;
    dR = n * amp * cos(phase);
  } else {
    float phase = (ang - PI / 6.0) * n;
    float amp = uR * (n <= 12.0 ? 0.095 : 0.072);
    float c = cos(phase);
    float lobe = c + 0.14 * (c * c - 0.5);
    float dlobe = (-sin(phase) * (1.0 + 0.28 * c)) * n;
    R = (uR - amp) + amp * lobe;
    dR = amp * dlobe;
  }
  float safeR = max(r, uR * 0.25);
  float grad = sqrt(1.0 + pow(dR / safeR, 2.0));
  return (r - R) / grad;
}
vec4 over(vec4 dst, vec4 src, float cov) {
  float a = cov * src.a;
  return vec4(src.rgb * a, a) + dst * (1.0 - a);
}
float drawHourHandDist(vec2 p, out float halfW) {
  vec2 rp = rot2(p, uHourAng);
  float len = 72.0 * uScale;
  float w = (uHourStyle == 3 ? 8.0 : 20.0) * uScale;
  halfW = w * 0.5;
  float startX = -10.0 * uScale - (uHourStyle == 3 ? 15.0 * uScale : 0.0);
  float rad = (uHourStyle == 3 ? 2.0 * uScale : halfW);
  return sdRoundBox(rp - vec2(startX + len * 0.5, 0.0), vec2(len * 0.5, halfW), rad);
}
void main() {
  vec2 p = vLocal - uCenter;
  vec4 acc = vec4(0.0);

  if (uPass == 0) {
    float d = sdCookie(p);
    float aa = max(fwidth(d), 1e-4);
    float shSigma = 8.0 * uScale;
    float sh = exp(-max(d, 0.0) / max(shSigma * 0.55, 1e-3)) *
               (1.0 - smoothstep(0.0, shSigma * 2.0, max(d, 0.0))) * step(0.0, d);
    acc = vec4(uShadowCol.rgb * (sh * uShadowCol.a), sh * uShadowCol.a);

    float bodyCov = clamp(0.5 - d / aa, 0.0, 1.0);
    acc = over(acc, uBgCol, bodyCov);

    // MinuteMarks (Dots / Full) at margin 22*u inward from edge (10 + 12)
    if (uDialStyle == 1) {
      float seg = 2.0 * PI / 12.0;
      float ang = atan(p.y, p.x);
      float aLoc = mod(ang + seg * 0.5, seg) - seg * 0.5;
      float r = length(p);
      vec2 tp = vec2(r * cos(aLoc), r * sin(aLoc));
      float dotR = 6.0 * uScale;
      float dd = length(tp - vec2(uR - 22.0 * uScale - dotR, 0.0)) - dotR;
      acc = over(acc, uOnBgCol, clamp(0.5 - dd / max(fwidth(dd), 1e-4), 0.0, 1.0) * bodyCov);
    } else if (uDialStyle == 2) {
      float ang = atan(p.y, p.x);
      float r = length(p);
      float segM = 2.0 * PI / 60.0;
      float aM = mod(ang + segM * 0.5, segM) - segM * 0.5;
      vec2 mp = vec2(r * cos(aM), r * sin(aM));
      float ml = 7.0 * uScale, mw = 2.0 * uScale;
      float dm = sdRoundBox(mp - vec2(uR - 22.0 * uScale - ml * 0.5, 0.0), vec2(ml * 0.5, mw * 0.5), mw * 0.5);
      acc = over(acc, uOnBgCol, clamp(0.5 - dm / max(fwidth(dm), 1e-4), 0.0, 1.0) * bodyCov);

      float segH = 2.0 * PI / 12.0;
      float aH = mod(ang + segH * 0.5, segH) - segH * 0.5;
      vec2 hp = vec2(r * cos(aH), r * sin(aH));
      float hl = 18.0 * uScale, hw = 4.0 * uScale;
      float dh = sdRoundBox(hp - vec2(uR - 22.0 * uScale - hl * 0.5, 0.0), vec2(hl * 0.5, hw * 0.5), hw * 0.5);
      acc = over(acc, uOnBgCol, clamp(0.5 - dh / max(fwidth(dh), 1e-4), 0.0, 1.0) * bodyCov);
    }

    // Optional inner HourMarks ring (135*u diameter)
    if (uHourMarks != 0) {
      float hr = 67.5 * uScale;
      float dRing = length(p) - hr;
      float rCov = clamp(0.5 - dRing / max(fwidth(dRing), 1e-4), 0.0, 1.0);
      acc = over(acc, uHourMarkBg, rCov);
      float segH = 2.0 * PI / 12.0;
      float aH = mod(atan(p.y, p.x) + segH * 0.5, segH) - segH * 0.5;
      vec2 hp = vec2(length(p) * cos(aH), length(p) * sin(aH));
      float tl = 12.0 * uScale, tw = 4.0 * uScale;
      float dt = sdRoundBox(hp - vec2(hr - 8.0 * uScale - tl * 0.5, 0.0), vec2(tl * 0.5, tw * 0.5), tw * 0.5);
      acc = over(acc, uHourMarkFg, clamp(0.5 - dt / max(fwidth(dt), 1e-4), 0.0, 1.0) * rCov);
    }

    // Hollow hour hand sits at z: 0 (behind digits) per CookieClock.qml line 164
    if (uHourStyle == 2) {
      float hw;
      float dh = drawHourHandDist(p, hw);
      float bw = 4.0 * uScale;
      float ringD = abs(dh + bw * 0.5) - bw * 0.5;
      acc = over(acc, uHourCol, clamp(0.5 - ringD / max(fwidth(ringD), 1e-4), 0.0, 1.0));
    }
  } else {
    // Minute hand (z: 1)
    if (uMinStyle != 0) {
      vec2 rp = rot2(p, uMinAng);
      float w = (uMinStyle == 1 ? 20.0 : (uMinStyle == 2 ? 12.0 : 5.0)) * uScale;
      float len = 95.0 * uScale;
      float startX = -w * 0.5 - (uMinStyle == 4 ? 15.0 * uScale : 0.0);
      float rad = (uMinStyle == 4 ? 2.0 * uScale : w * 0.5);
      float dm = sdRoundBox(rp - vec2(startX + len * 0.5, 0.0), vec2(len * 0.5, w * 0.5), rad);
      acc = over(acc, uMinCol, clamp(0.5 - dm / max(fwidth(dm), 1e-4), 0.0, 1.0));
    }

    // Solid/classic hour hand (z: 2)
    if (uHourStyle == 1 || uHourStyle == 3) {
      float hw;
      float dh = drawHourHandDist(p, hw);
      acc = over(acc, uHourCol, clamp(0.5 - dh / max(fwidth(dh), 1e-4), 0.0, 1.0));
    }

    // Second hand (z: 2/3)
    if (uSecStyle != 0) {
      vec2 rp = rot2(p, uSecAng - PI); // align sec=0 to 12 o'clock (-Y)
      if (uSecStyle == 1) { // dot (20u circle near rim)
        float ds = length(rp - vec2(-uR + 40.0 * uScale, 0.0)) - 10.0 * uScale;
        acc = over(acc, uSecCol, clamp(0.5 - ds / max(fwidth(ds), 1e-4), 0.0, 1.0));
      } else { // line / classic
        float sl = 95.0 * uScale, sw = 2.0 * uScale;
        float ds = sdRoundBox(rp - vec2(-uR + 10.0 * uScale + sl * 0.5, 0.0),
                              vec2(sl * 0.5, sw * 0.5), sw * 0.5);
        acc = over(acc, uSecCol, clamp(0.5 - ds / max(fwidth(ds), 1e-4), 0.0, 1.0));
        if (uSecStyle == 3) {
          float cd = sdRoundBox(rp - vec2(-uR + 47.0 * uScale, 0.0),
                                vec2(7.0 * uScale, 7.0 * uScale), 7.0 * uScale);
          acc = over(acc, uSecCol, clamp(0.5 - cd / max(fwidth(cd), 1e-4), 0.0, 1.0));
        }
      }
    }

    // Center dot (z: 4, hidden when minuteHandStyle == bold or hide)
    if (uMinStyle != 0 && uMinStyle != 1) {
      float dc = length(p) - 3.0 * uScale;
      acc = over(acc, uCenterCol, clamp(0.5 - dc / max(fwidth(dc), 1e-4), 0.0, 1.0));
    }
  }
  o = acc * uAlpha;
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

int dialStyleId(const std::string &s) {
  if (s == "dots")
    return 1;
  if (s == "full")
    return 2;
  if (s == "numbers")
    return 3;
  return 0;
}
int hourStyleId(const std::string &s) {
  if (s == "fill")
    return 1;
  if (s == "hollow")
    return 2;
  if (s == "classic")
    return 3;
  return 0;
}
int minStyleId(const std::string &s) {
  if (s == "bold")
    return 1;
  if (s == "medium")
    return 2;
  if (s == "thin")
    return 3;
  if (s == "classic")
    return 4;
  return 0;
}
int secStyleId(const std::string &s) {
  if (s == "dot")
    return 1;
  if (s == "line")
    return 2;
  if (s == "classic")
    return 3;
  return 0;
}

std::vector<std::string> splitUtf8Chars(const std::string &s, size_t maxChars) {
  std::vector<std::string> out;
  size_t i = 0;
  while (i < s.size() && out.size() < maxChars) {
    unsigned char b = static_cast<unsigned char>(s[i]);
    size_t len = 1;
    if ((b & 0xE0u) == 0xC0u)
      len = 2;
    else if ((b & 0xF0u) == 0xE0u)
      len = 3;
    else if ((b & 0xF8u) == 0xF0u)
      len = 4;
    len = std::min(len, s.size() - i);
    out.push_back(s.substr(i, len));
    i += len;
  }
  return out;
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

  for (TextTex *t :
       {&clockTime, &clockHour, &clockMin, &clockAmPm, &dateLong, &dateWeekday, &dateShort,
        &dayBubble, &monthBubble, &rectDate, &quoteIcon, &quoteText,
        &userIcon, &userText, &kbIcon, &kbText, &capsBadge, &fpIcon, &placeholderText,
        &confirmIcon, &batIcon, &batText, &sleepIcon, &powerIcon, &rebootIcon, &notifFallback,
        &notifMore}) {
    deleteTex(*t);
  }
  for (auto &t : bigNum)
    deleteTex(t);
  for (auto &t : borderChar)
    deleteTex(t);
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
                     &pRRect_, &pShapes_, &pCookie_, &pIcon_};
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
    if (eglMakeCurrent(dpy_, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx_))
      destroyGLObjects();
    eglMakeCurrent(dpy_, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroyContext(dpy_, ctx_);
    ctx_ = EGL_NO_CONTEXT;
  }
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
      {&pShapes_, kShapesFS, "shapes"}, {&pCookie_, kCookieFS, "cookie"},
      {&pIcon_, kIconFS, "icon"},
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
  if (s != EGL_NO_SURFACE && dpy_ != EGL_NO_DISPLAY)
    eglDestroySurface(dpy_, s);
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
  const bool hasDesk = out.deskTex != 0 && out.deskW > 0 && out.deskH > 0;
  if (hasDesk && blurEnable) {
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

void Renderer::render(OutputGL &out, int W, int H, float scale, const FrameInfo &fi) {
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

  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glViewport(0, 0, W, H);
  glDisable(GL_BLEND);

  // ---- background composite (progressive Dual-Kawase blur + desktop/wall crossfade + veil) ----
  const bool hasWallBlur = hasWall && cfg.blurEnable && out.wallBlur.levels > 0;
  const bool hasDeskBlur = hasDesk && cfg.blurEnable && out.deskBlur.levels > 0;
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, hasWall ? wallTex_ : 0);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, hasDesk ? out.deskTex : 0);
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
  setU1(pComp_, "uHasDesk", hasDesk ? 1.f : 0.f);
  setU1(pComp_, "uWallMix", S.wallpaperMix());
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

  // Measure optional quote & status row sizes for ClockLayout.
  float clockW = 230.f * u, clockH = 230.f * u;
  if (cfg.clockStyle == ClockStyle::Digital) {
    const ClockPresetSpec &preset = digitalClockPresetById(cfg.digital.preset);
    const float sizeMul = digitalSizeMultiplier(cfg.digital.size);
    const std::string dispTime =
        S.clockTimeAnim().currentText.empty() ? fi.clockTimeText : S.clockTimeAnim().currentText;
    const std::string dispHour =
        S.clockHourAnim().currentText.empty() ? fi.clockHourText : S.clockHourAnim().currentText;
    const std::string dispMin =
        S.clockMinAnim().currentText.empty() ? fi.clockMinText : S.clockMinAnim().currentText;

    const std::string digitalFont =
        resolveFontFamily(preset.preferredFont, preset.fallbackFont, preset.genericFallback);
    const float datePx = std::max(10.f * scale, preset.datePx * sizeMul * u);
    const float dateGap = preset.dateGapPx * sizeMul * u;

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
    float sideDateColW = 0.f;
    float sideDateColH = 0.f;
    const float sideGap = dateGap;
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

    if (hasSideDate)
      updateSideDate(datePx);

    auto measureDigital = [&]() {
      if (preset.layout == ClockPresetLayout::Stacked) {
        updateText(out.clockHour, dispHour, df);
        updateText(out.clockMin, dispMin, df);
        const float avgLineInk = 0.5f * (inkH(out.clockHour) + inkH(out.clockMin));
        const float lineGap =
            std::max(2.f * u, float(df.px) * preset.lineGapRatio - avgLineInk);
        clockW = std::max(inkW(out.clockHour), inkW(out.clockMin));
        clockH = inkH(out.clockHour) + lineGap + inkH(out.clockMin);
      } else {
        updateText(out.clockTime, dispTime, df);
        clockW = inkW(out.clockTime);
        clockH = inkH(out.clockTime);
        if (hasSideDate) {
          clockW += sideGap + dividerW + sideGap + sideDateColW;
          clockH = std::max(clockH, sideDateColH);
        }
      }
    };

    measureDigital();
    const float maxAllowedW = float(W) * 0.86f;
    if (clockW > maxAllowedW && clockW > 1.f) {
      float shrink = maxAllowedW / clockW;
      df.px = std::max(double(16.f * scale), df.px * double(shrink));
      if (hasSideDate && shrink < 0.95f)
        updateSideDate(datePx * shrink);
      measureDigital();
    }

    if (cfg.digital.showDate && preset.layout != ClockPresetLayout::EditorialSide &&
        !fi.dateLongText.empty()) {
      FontSpec ddf;
      ddf.family = digitalFont;
      ddf.px = datePx;
      ddf.weight = 500;
      ddf.variable = false;
      ddf.padding = 3;
      updateText(out.dateLong, fi.dateLongText, ddf);
      clockW = std::max(clockW, inkW(out.dateLong));
      clockH += dateGap + inkH(out.dateLong);
    }
  }

  float quoteW = 0.f, quoteH = 0.f;
  if (cfg.quoteEnable && !cfg.quoteText.empty()) {
    updateSymbol(out.quoteIcon, "format_quote", 22.f * u, false);
    FontSpec qf;
    qf.family = cfg.clockStyle == ClockStyle::Cookie ? cfg.fontReading : cfg.fontExpressive;
    qf.px = std::max(10.f * scale, (cfg.clockStyle == ClockStyle::Cookie ? 17.f : 16.f) * u);
    qf.weight = 400;
    qf.variable = false;
    qf.padding = 2;
    qf.maxWidth = int(std::max(120.f * scale, float(W) * 0.7f));
    updateText(out.quoteText, cfg.quoteText, qf);
    if (cfg.clockStyle == ClockStyle::Cookie) {
      quoteW = inkW(out.quoteIcon) + inkW(out.quoteText) + 4.f * u + 16.f * u;
      quoteH = std::max(inkH(out.quoteIcon), inkH(out.quoteText)) + 8.f * u;
    } else {
      quoteW = inkW(out.quoteText);
      quoteH = inkH(out.quoteText);
    }
    if (cfg.clockStyle == ClockStyle::Digital)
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

  drawClock(out, fi, ac, W, H, scale, u, L);
  drawNotifications(out, fi, ac, W, H, scale, u);
  drawToolbars(out, fi, ac, W, H, scale, u, L);

  glDisable(GL_BLEND);
}

void Renderer::drawClock(OutputGL &out, const FrameInfo &fi, const AppearanceColors &ac, int W,
                         int H, float scale, float u, const LockLayout &L) {
  const Scene &S = *fi.scene;
  const LockConfig &cfg = *fi.cfg;
  const float alpha = S.clockAlpha();
  if (alpha <= 0.002f)
    return;

  if (cfg.clockStyle == ClockStyle::Cookie)
    drawCookieClock(out, fi, ac, W, H, scale, u, L.clock.clockBox, alpha);
  else
    drawDigitalClock(out, fi, ac, W, H, scale, u, L.clock.clockBox, alpha);

  // CookieQuote (Cookie style draws a shadowed secondaryContainer pill below cookie)
  if (cfg.quoteEnable && !cfg.quoteText.empty() && L.clock.quoteBox.valid()) {
    const Box &qb = L.clock.quoteBox;
    const float qy = qb.cy() + S.clockOffsetY() * u;
    if (cfg.clockStyle == ClockStyle::Cookie) {
      drawRRect(W, H, qb.cx(), qy, qb.w * 0.5f, qb.h * 0.5f, 12.f * u,
                ac.colSecondaryContainer, ac.colShadow, 2.f * u, 12.f * u, 0.f, {0, 0, 0, 0}, 0.f,
                alpha);
      float contentW = inkW(out.quoteIcon) + inkW(out.quoteText) + 4.f * u;
      float startX = qb.cx() - contentW * 0.5f;
      Xform xf{qb.cx(), qy, 1.f, 0.f};
      blitText(pText_, out.quoteIcon, startX - texPad(out.quoteIcon),
               qy - float(out.quoteIcon.h) * 0.5f, xf, ac.colOnSecondaryContainer, alpha, W, H);
      blitText(pText_, out.quoteText,
               startX + inkW(out.quoteIcon) + 4.f * u - texPad(out.quoteText),
               qy - float(out.quoteText.h) * 0.5f, xf, ac.colOnSecondaryContainer, alpha, W, H);
    } else {
      Xform xf{qb.cx(), qy, 1.f, 0.f};
      blitTextRaised(pText_, out.quoteText, qb.cx() - float(out.quoteText.w) * 0.5f,
                     qy - float(out.quoteText.h) * 0.5f, xf, ac.colOnLayer0, ac.colShadow,
                     alpha, u, W, H);
    }
  }

}

void Renderer::drawCookieClock(OutputGL &out, const FrameInfo &fi, const AppearanceColors &ac,
                               int W, int H, float scale, float u, const Box &box, float alpha) {
  (void)scale;
  const Scene &S = *fi.scene;
  const LockConfig &cfg = *fi.cfg;
  const CookieConfig &ck = cfg.cookie;

  const float clkScale = S.clockScale();
  const float clkY = S.clockOffsetY() * u;
  Box sb = box;
  sb.w = box.w * clkScale;
  sb.h = box.h * clkScale;
  sb.x = box.cx() - sb.w * 0.5f;
  sb.y = box.cy() - sb.h * 0.5f + clkY;

  const float size = std::min(sb.w, sb.h);
  const float uClk = size / 230.f;
  const float rad = size * 0.5f;
  const float cx = sb.cx(), cy = sb.cy();
  const float pad = 20.f * uClk;
  const float qSize = (rad + pad) * 2.f;

  const int dStyle = dialStyleId(ck.dialNumberStyle);
  const int hStyle = hourStyleId(ck.hourHandStyle);
  const int mStyle = minStyleId(ck.minuteHandStyle);
  const int sStyle = cfg.secondPrecision ? secStyleId(ck.secondHandStyle) : 0;

  const float hourAng = S.hourAngleDeg() * kDeg2Rad;
  const float minAng = S.minuteAngleDeg() * kDeg2Rad;
  const float secAng = (float(fi.second) * 6.f + 90.f) * kDeg2Rad;
  const Rgba centerDotCol = (ck.minuteHandStyle == "medium") ? ac.cookieBg : ac.cookieMinuteHand;

  auto runCookiePass = [&](int pass) {
    glUseProgram(pCookie_);
    setU2(pCookie_, "uCenter", qSize * 0.5f, qSize * 0.5f);
    setU1(pCookie_, "uR", rad);
    setU1(pCookie_, "uScale", uClk);
    setU1i(pCookie_, "uSides", ck.sides);
    setU1i(pCookie_, "uUseSine", ck.useSineCookie ? 1 : 0);
    setU1(pCookie_, "uCookieRot", S.cookieRotationDeg() * kDeg2Rad);
    setU1i(pCookie_, "uDialStyle", dStyle);
    setU1i(pCookie_, "uHourMarks", ck.hourMarks ? 1 : 0);
    setU1i(pCookie_, "uHourStyle", hStyle);
    setU1i(pCookie_, "uMinStyle", mStyle);
    setU1i(pCookie_, "uSecStyle", sStyle);
    setU1(pCookie_, "uHourAng", hourAng);
    setU1(pCookie_, "uMinAng", minAng);
    setU1(pCookie_, "uSecAng", secAng);
    setU1i(pCookie_, "uPass", pass);
    setUC(pCookie_, "uBgCol", ac.cookieBg);
    setUC(pCookie_, "uOnBgCol", ac.cookieOnBg);
    setUC(pCookie_, "uShadowCol", ac.colShadow);
    setUC(pCookie_, "uHourMarkBg", ac.cookieOnBg);
    setUC(pCookie_, "uHourMarkFg", qMix(ac.cookieInfo, ac.cookieOnBg, 0.5f));
    setUC(pCookie_, "uHourCol", ac.cookieHourHand);
    setUC(pCookie_, "uMinCol", ac.cookieMinuteHand);
    setUC(pCookie_, "uSecCol", ac.cookieSecondHand);
    setUC(pCookie_, "uCenterCol", centerDotCol);
    setU1(pCookie_, "uAlpha", alpha);
    drawQuad(pCookie_, cx - qSize * 0.5f, cy - qSize * 0.5f, qSize, qSize, W, H, false);
  };

  // Pass 0: cookie body, shadow, minute marks, optional hour marks ring, hollow hour hand
  runCookiePass(0);

  // BigHourNumbers (3, 6, 9, 12) when dialNumberStyle == "numbers"
  if (ck.dialNumberStyle == "numbers") {
    FontSpec nf;
    nf.family = cfg.fontReading;
    nf.px = std::max(14.f, 80.f * uClk);
    nf.weight = 900;
    nf.variable = false;
    nf.padding = 2;
    const char *labels[4] = {"3", "6", "9", "12"};
    const float angles[4] = {0.f, kPi * 0.5f, kPi, -kPi * 0.5f};
    const float rOff = rad - 10.f * uClk - 40.f * uClk;
    Xform xf{cx, cy, 1.f, 0.f};
    for (int i = 0; i < 4; ++i) {
      updateText(out.bigNum[i], labels[i], nf);
      float bx = cx + std::cos(angles[i]) * rOff;
      float by = cy + std::sin(angles[i]) * rOff;
      blitText(pText_, out.bigNum[i], bx - float(out.bigNum[i].w) * 0.5f,
               by - float(out.bigNum[i].h) * 0.5f, xf, ac.cookieOnBg, alpha, W, H);
    }
  }

    // TimeColumn digits in the middle (stacked HH / MM / optional AM|PM)
  if (ck.timeIndicators) {
    FontSpec tf;
    tf.family = cfg.fontExpressive;
    tf.px = std::max(12.f * scale, (ck.hourMarks ? 40.f : 68.f) * uClk);
    tf.weight = 700;
    tf.variable = false;
    tf.tabularDigits = true;
    tf.padding = 2;
    updateText(out.clockHour, fi.clockHourText, tf);
    updateText(out.clockMin, fi.clockMinText, tf);
    // Positive ink-to-ink spacing (bitmaps are already tightly cropped to ink bounds).
    float spacing = 4.f * uClk;
    float totalH = inkH(out.clockHour) + spacing + inkH(out.clockMin);
    bool hasAmPm = !fi.clockAmPmText.empty();
    if (hasAmPm) {
      FontSpec af = tf;
      af.px = std::max(10.f * scale, (ck.hourMarks ? 20.f : 26.f) * uClk);
      updateText(out.clockAmPm, fi.clockAmPmText, af);
      totalH += spacing * 0.75f + inkH(out.clockAmPm);
    }
    float y = cy - totalH * 0.5f;
    Xform xf{cx, cy, 1.f, 0.f};
    blitText(pText_, out.clockHour, cx - float(out.clockHour.w) * 0.5f,
             y - texPad(out.clockHour), xf, ac.cookieInfo, alpha, W, H);
    y += inkH(out.clockHour) + spacing;
    blitText(pText_, out.clockMin, cx - float(out.clockMin.w) * 0.5f,
             y - texPad(out.clockMin), xf, ac.cookieInfo, alpha, W, H);
    if (hasAmPm) {
      y += inkH(out.clockMin) + spacing * 0.75f;
      blitText(pText_, out.clockAmPm, cx - float(out.clockAmPm.w) * 0.5f,
               y - texPad(out.clockAmPm), xf, ac.cookieInfo, alpha, W, H);
    }
  }

  // Pass 1: hands + center dot
  runCookiePass(1);

  // DateIndicator (bubble | rect | border | hide)
  if (ck.dateStyle == "bubble") {
    const float bSz = 64.f * uClk;
    auto drawBubble = [&](float bx, float by, int shapeId, Rgba bg, Rgba fg, TextTex &tx,
                          const std::string &str) {
      float ua[kMaxShapeInstances * 4] = {};
      float ub[kMaxShapeInstances * 4] = {};
      ua[0] = bSz * 0.5f;
      ua[1] = bSz * 0.5f;
      ua[2] = bSz * 0.5f;
      ua[3] = 0.f;
      ub[0] = float(shapeId);
      ub[1] = 1.f;
      ub[2] = 0.f;
      ub[3] = 0.f;
      glUseProgram(pShapes_);
      setU1i(pShapes_, "uN", 1);
      glUniform4fv(glGetUniformLocation(pShapes_, "uA"), kMaxShapeInstances, ua);
      glUniform4fv(glGetUniformLocation(pShapes_, "uB"), kMaxShapeInstances, ub);
      setUC(pShapes_, "uColStart", bg);
      setUC(pShapes_, "uColEnd", bg);
      setU4(pShapes_, "uClipBox", bSz * 0.5f, bSz * 0.5f, 1e5f, 1e5f);
      setU1(pShapes_, "uClipR", 0.f);
      setU1(pShapes_, "uAlpha", alpha);
      drawQuad(pShapes_, bx, by, bSz, bSz, W, H, false);

      FontSpec bf;
      bf.family = cfg.fontExpressive;
      bf.px = std::max(10.f, 30.f * uClk);
      bf.weight = 900;
      bf.variable = false;
      bf.padding = 2;
      updateText(tx, str, bf);
      Xform xf{bx + bSz * 0.5f, by + bSz * 0.5f, 1.f, 0.f};
      blitText(pText_, tx, bx + (bSz - float(tx.w)) * 0.5f, by + (bSz - float(tx.h)) * 0.5f, xf,
               fg, alpha, W, H);
    };
    drawBubble(sb.x, sb.y, PwPentagon, ac.colTertiaryContainer, ac.colOnTertiaryContainer,
               out.dayBubble, fi.dayNumText);
    drawBubble(sb.x + sb.w - bSz, sb.y + sb.h - bSz, PwCookiePill, ac.colSecondaryContainer,
               ac.colOnSecondaryContainer, out.monthBubble, fi.monthNumText);
  } else if (ck.dateStyle == "rect") {
    float rw = 45.f * uClk, rh = 30.f * uClk;
    float rcx = sb.x + sb.w - 10.f * uClk - rw * 0.5f;
    float rcy = cy;
    drawRRect(W, H, rcx, rcy, rw * 0.5f, rh * 0.5f, 12.f * uClk, ac.cookieRectDateBg,
              {0, 0, 0, 0}, 0.f, 0.f, 0.f, {0, 0, 0, 0}, 0.f, alpha);
    FontSpec rf;
    rf.family = cfg.fontExpressive;
    rf.px = std::max(10.f, 20.f * uClk);
    rf.weight = 1000;
    rf.variable = false;
    rf.padding = 2;
    updateText(out.rectDate, fi.rectDayText, rf);
    Xform xf{rcx, rcy, 1.f, 0.f};
    blitText(pText_, out.rectDate, rcx - float(out.rectDate.w) * 0.5f,
             rcy - float(out.rectDate.h) * 0.5f, xf, ac.cookieRectDateFg, alpha, W, H);
  } else if (ck.dateStyle == "border" && !fi.borderDateText.empty()) {
    auto chars = splitUtf8Chars(fi.borderDateText, OutputGL::kMaxBorderChars);
    float rText = 90.f * uClk;
    float angleStep = 12.f * kDeg2Rad;
    float baseRot = cfg.secondPrecision
                        ? ((6.f * float(fi.second) + 180.f) * kDeg2Rad -
                           angleStep * float(chars.size()) * 0.5f)
                        : 0.f;
    FontSpec bf;
    bf.family = cfg.fontTitle;
    bf.px = std::max(10.f, 30.f * uClk);
    bf.weight = 550;
    bf.variable = true;
    bf.padding = 2;
    Xform xf{cx, cy, 1.f, 0.f};
    for (size_t i = 0; i < chars.size(); ++i) {
      updateText(out.borderChar[i], chars[i], bf);
      float ang = float(i) * angleStep - kPi * 0.5f + baseRot;
      float bx = cx + rText * std::cos(ang);
      float by = cy + rText * std::sin(ang);
      blitText(pText_, out.borderChar[i], bx - float(out.borderChar[i].w) * 0.5f,
               by - float(out.borderChar[i].h) * 0.5f, xf, ac.cookieInfo, alpha, W, H,
               ang + kPi * 0.5f);
    }
  }
}

void Renderer::drawDigitalClock(OutputGL &out, const FrameInfo &fi, const AppearanceColors &ac,
                                int W, int H, float scale, float u, const Box &box, float alpha) {
  (void)scale;
  const Scene &S = *fi.scene;
  const LockConfig &cfg = *fi.cfg;
  const ClockPresetSpec &preset = digitalClockPresetById(cfg.digital.preset);
  const float sizeMul = digitalSizeMultiplier(cfg.digital.size);
  const float dateGap = preset.dateGapPx * sizeMul * u;
  Rgba fg = clockColor(*fi.pal, cfg.digital.colorRole);
  Rgba dateFg = withAlpha(fg, 0.86f);
  const float clkScale = S.clockScale();
  const float clkY = S.clockOffsetY() * u;
  Xform xf{box.cx(), box.cy(), clkScale, clkY};

  float y = box.y;
  if (preset.layout == ClockPresetLayout::Stacked) {
    float effDateH =
        (cfg.digital.showDate && !fi.dateLongText.empty() && out.dateLong.tex)
            ? (dateGap + inkH(out.dateLong))
            : 0.f;
    float timeStackH = std::max(0.f, box.h - effDateH);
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
    const float scale = std::max(sl.scale(), 0.f);
    const float hs = dotDiameter * 0.5f * scale;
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
  const float alpha = S.clockAlpha();
  if (!cfg.showNotifications || cfg.maxNotifications <= 0 || alpha <= 0.002f ||
      fi.notifications.empty())
    return;

  const size_t shown = std::min<size_t>(fi.notifications.size(),
                                        size_t(std::min(cfg.maxNotifications, OutputGL::kMaxNotifs)));
  const int extra = int(fi.notifications.size()) - int(shown);
  const float cardW = std::clamp(0.22f * float(W), 240.f * u, 340.f * u);
  const float cardHh = 30.f * u;
  const float cardR = 18.f * u;
  const float iconR = 17.f * u;
  const float padX = 12.f * u;
  const float gap = 8.f * u;
  const float right = float(W) - std::min(40.f * u, 0.025f * float(W));
  const float cx = right - cardW * 0.5f;
  const float top = 0.055f * float(H);

  FontSpec appF;
  appF.family = cfg.fontMain;
  appF.px = std::clamp(14.f * u, 10.f * scale, 18.f * scale);
  appF.weight = 600;
  appF.variable = false;
  appF.padding = 2;

  FontSpec metaF = appF;
  metaF.weight = 400;
  metaF.px = std::clamp(11.5f * u, 9.f * scale, 14.f * scale);

  FontSpec monoF = appF;
  monoF.px = std::clamp(14.5f * u, 10.f * scale, 19.f * scale);

  FontSpec badgeF = metaF;
  badgeF.weight = 650;
  badgeF.px = std::clamp(10.f * u, 8.f * scale, 12.f * scale);

  updateSymbol(out.notifFallback, "notifications", 18.f * u, false);

  for (size_t i = 0; i < shown; ++i) {
    const NotifGroup &g = fi.notifications[i];
    const float cardCy = top + cardHh + float(i) * (cardHh * 2.f + gap);
    drawRRect(W, H, cx, cardCy, cardW * 0.5f, cardHh, cardR, ac.colSurfaceContainer, ac.colShadow,
              1.f * u, 9.f * u, 0.f, {0, 0, 0, 0}, 0.f, alpha);

    const float iconCx = cx - cardW * 0.5f + padX + iconR;
    drawRRect(W, H, iconCx, cardCy, iconR, iconR, iconR, ac.colSecondaryContainer, {0, 0, 0, 0},
              0.f, 0.f, 0.f, {0, 0, 0, 0}, 0.f, alpha);

    updateIcon(out.notifIcon[i], g.icon, int(std::ceil(20.f * u)));
    if (out.notifIcon[i].tex && out.notifIcon[i].w > 0) {
      const float sz = 20.f * u;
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

    updateText(out.notifMeta[i], g.ageLabel, metaF);
    const float textX = iconCx + iconR + 10.f * u;
    const float textRight = cx + cardW * 0.5f - padX;
    FontSpec nameF = appF;
    nameF.maxWidth = std::max(32, int(textRight - textX - 4.f * u));
    updateText(out.notifApp[i], g.app, nameF);
    Xform txf{cx, cardCy, 1.f, 0.f};
    blitText(pText_, out.notifMeta[i],
             textRight - inkW(out.notifMeta[i]) - texPad(out.notifMeta[i]),
             cardCy - 10.f * u - float(out.notifMeta[i].h) * 0.5f, txf, ac.colOnSurfaceVariant,
             alpha, W, H);
    blitText(pText_, out.notifApp[i], textX - texPad(out.notifApp[i]),
             cardCy + 7.f * u - float(out.notifApp[i].h) * 0.5f, txf, pal.onSurface, alpha, W, H);

    if (g.count > 1) {
      std::string cnt = g.count > 9 ? "9+" : std::to_string(g.count);
      updateText(out.notifCount[i], cnt, badgeF);
      float bCx = iconCx + iconR * 0.80f, bCy = cardCy - iconR * 0.80f, bR = 8.5f * u;
      drawRRect(W, H, bCx, bCy, bR, bR, bR, ac.colPrimary, {0, 0, 0, 0}, 0.f, 0.f, 0.f,
                {0, 0, 0, 0}, 0.f, alpha);
      Xform bxf{bCx, bCy, 1.f, 0.f};
      blitText(pText_, out.notifCount[i], bCx - float(out.notifCount[i].w) * 0.5f,
               bCy - float(out.notifCount[i].h) * 0.5f, bxf, ac.colOnPrimary, alpha, W, H);
    }
  }

  if (extra > 0) {
    FontSpec moreF = metaF;
    moreF.weight = 500;
    updateText(out.notifMore, "+" + std::to_string(extra) + " more", moreF);
    const float moreCy = top + float(shown) * (cardHh * 2.f + gap) + 12.f * u;
    const float moreHh = inkH(out.notifMore) * 0.5f + 5.f * u;
    const float moreHw = inkW(out.notifMore) * 0.5f + 10.f * u;
    const float moreCx = right - moreHw;
    drawRRect(W, H, moreCx, moreCy, moreHw, moreHh, moreHh, pal.surfaceContainerHigh, ac.colShadow,
              1.f * u, 8.f * u, 0.f, {0, 0, 0, 0}, 0.f, alpha);
    Xform mxf{moreCx, moreCy, 1.f, 0.f};
    blitText(pText_, out.notifMore, moreCx - float(out.notifMore.w) * 0.5f,
             moreCy - float(out.notifMore.h) * 0.5f, mxf, ac.colOnSurfaceVariant, alpha, W, H);
  }
}

} // namespace llock
