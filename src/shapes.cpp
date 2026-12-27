#include "shapes.h"

#include <algorithm>
#include <cmath>

namespace llock {

namespace {
constexpr float kPi = 3.14159265358979f;
constexpr float kHalfPi = 1.57079632679489f;

float sminPoly(float a, float b, float k) {
  k = std::max(k, 1e-4f);
  float h = std::clamp(0.5f + 0.5f * (b - a) / k, 0.f, 1.f);
  return b * (1.f - h) + a * h - k * h * (1.f - h);
}

float sdRoundBox2D(float px, float py, float bx, float by, float r) {
  float safeR = std::clamp(r, 0.f, std::min(bx, by));
  float qx = std::fabs(px) - bx + safeR;
  float qy = std::fabs(py) - by + safeR;
  float out = std::hypot(std::max(qx, 0.f), std::max(qy, 0.f));
  float in = std::min(std::max(qx, qy), 0.f);
  return out + in - safeR;
}

float sdTriangle2D(float px, float py, float ax, float ay, float bx, float by, float cx, float cy) {
  auto edgeDistSq = [&](float x0, float y0, float x1, float y1, float &s) {
    float ex = x1 - x0, ey = y1 - y0;
    float wx = px - x0, wy = py - y0;
    float ee = std::max(ex * ex + ey * ey, 1e-8f);
    float t = std::clamp((wx * ex + wy * ey) / ee, 0.f, 1.f);
    float dx = wx - ex * t, dy = wy - ey * t;
    s = (ex * wy - ey * wx);
    return dx * dx + dy * dy;
  };
  float s0 = 0.f, s1 = 0.f, s2 = 0.f;
  float d0 = edgeDistSq(ax, ay, bx, by, s0);
  float d1 = edgeDistSq(bx, by, cx, cy, s1);
  float d2 = edgeDistSq(cx, cy, ax, ay, s2);
  float d = std::sqrt(std::min({d0, d1, d2}));
  float o = (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
  float sgn = o >= 0.f ? 1.f : -1.f;
  float m = std::min({s0 * sgn, s1 * sgn, s2 * sgn});
  return m >= 0.f ? -d : d;
}

float sdRhombus2D(float px, float py, float bx, float by) {
  px = std::fabs(px);
  py = std::fabs(py);
  float nd = (bx - 2.f * px) * bx - (by - 2.f * py) * by;
  float h = std::clamp(nd / std::max(bx * bx + by * by, 1e-6f), -1.f, 1.f);
  float dx = px - 0.5f * bx * (1.f - h);
  float dy = py - 0.5f * by * (1.f + h);
  float d = std::hypot(dx, dy);
  float side = (px * by + py * bx - bx * by);
  return side < 0.f ? -d : d;
}

float sdRegularPentagon(float px, float py, float r) {
  // Vertex pointing up (-Y in screen coordinates, flat base at +Y = r).
  constexpr float kKx = 0.809016994f; // cos(pi/5)
  constexpr float kKy = 0.587785252f; // sin(pi/5)
  constexpr float kKz = 0.726542528f; // tan(pi/5)
  px = std::fabs(px);
  float dot1 = -kKx * px + kKy * py;
  float m1 = 2.f * std::min(dot1, 0.f);
  px -= m1 * (-kKx);
  py -= m1 * kKy;
  float dot2 = kKx * px + kKy * py;
  float m2 = 2.f * std::min(dot2, 0.f);
  px -= m2 * kKx;
  py -= m2 * kKy;
  px -= std::clamp(px, -r * kKz, r * kKz);
  py -= r;
  return std::hypot(px, py) * (py < 0.f ? -1.f : 1.f);
}

float squircleR(float t, float n) {
  float c = std::fabs(std::cos(t)), s = std::fabs(std::sin(t));
  float denom = std::pow(c, n) + std::pow(s, n);
  return denom > 1e-8f ? std::pow(denom, -1.f / n) : 1.f;
}

float polygonR(float t, int n, float round) {
  float seg = 2.f * kPi / float(n);
  float a = std::fmod(t + seg * 0.5f + 100.f * kPi * 2.f, seg) - seg * 0.5f;
  float ca = std::cos(a);
  float poly = std::fabs(ca) > 1e-4f ? (std::cos(kPi / float(n)) / ca) : 1.f;
  return poly + (1.f - poly) * round;
}
} // namespace

int passwordShapeForIndex(int index) {
  return ((index % 7) + 7) % 7;
}

float shapeSignedDistance(int shapeId, float px, float py, float halfSize) {
  if (!std::isfinite(px) || !std::isfinite(py) || !std::isfinite(halfSize) || halfSize <= 1e-4f)
    return 1.f;
  // Normalize to unit half-size coordinates for exact proportions.
  const float x = px / halfSize;
  const float y = py / halfSize;
  float d = 1.f;

  switch (shapeId) {
  case PwClover4Leaf: {
    // 4 soft diagonal lobes smooth-unioned together.
    constexpr float o = 0.36f;
    constexpr float r = 0.44f;
    float d0 = std::hypot(x - o, y - o) - r;
    float d1 = std::hypot(x + o, y - o) - r;
    float d2 = std::hypot(x - o, y + o) - r;
    float d3 = std::hypot(x + o, y + o) - r;
    d = sminPoly(sminPoly(d0, d1, 0.22f), sminPoly(d2, d3, 0.22f), 0.22f);
    break;
  }
  case PwArrow: {
    // M3 Expressive rounded upward dart/arrow with concave bottom notch.
    float tri = sdTriangle2D(x, y, 0.f, -0.72f, -0.62f, 0.44f, 0.62f, 0.44f) - 0.14f;
    float notch = std::hypot(x, y - 0.88f) - 0.56f;
    // Smooth subtraction: max(tri, -notch)
    d = -sminPoly(-tri, notch, 0.16f);
    break;
  }
  case PwPill: {
    // Capsule rotated -45 degrees.
    constexpr float kInvSqrt2 = 0.70710678f;
    float rx = (x - y) * kInvSqrt2;
    float ry = (x + y) * kInvSqrt2;
    d = sdRoundBox2D(rx, ry, 0.80f, 0.42f, 0.42f);
    break;
  }
  case PwSoftBurst: {
    // 10-pointed soft rounded starburst with gradient correction.
    float r = std::hypot(x, y);
    float ang = std::atan2(y, x);
    float R = 0.84f + 0.14f * std::cos(10.f * ang);
    float dR = -1.4f * std::sin(10.f * ang);
    float grad = std::sqrt(1.f + std::pow(dR / std::max(r, 0.35f), 2.f));
    d = (r - R) / grad;
    break;
  }
  case PwDiamond: {
    // Rounded tall diamond (rhombus).
    d = sdRhombus2D(x, y, 0.54f, 0.74f) - 0.14f;
    break;
  }
  case PwClamShell: {
    // Soft horizontal clamshell pillow with gentle center waist.
    float left = std::hypot(x + 0.34f, y) - 0.46f;
    float right = std::hypot(x - 0.34f, y) - 0.46f;
    float body = sdRoundBox2D(x, y, 0.50f, 0.36f, 0.34f);
    d = sminPoly(sminPoly(left, right, 0.18f), body, 0.16f);
    break;
  }
  case PwPentagon: {
    // Rounded regular pentagon, vertex up.
    d = sdRegularPentagon(x, y, 0.64f) - 0.16f;
    break;
  }
  case PwSimpleDot:
  default:
    d = std::hypot(x, y) - 0.52f;
    break;
  }
  float res = d * halfSize;
  return std::isfinite(res) ? res : halfSize;
}

float cookieSignedDistance(float px, float py, float radius, int sides, bool useSineCookie,
                           float rotationRad) {
  if (!std::isfinite(px) || !std::isfinite(py) || !std::isfinite(radius) ||
      !std::isfinite(rotationRad) || radius <= 1e-4f)
    return 1.f;
  float r = std::hypot(px, py);
  if (sides <= 1)
    return r - radius;

  float n = float(std::clamp(sides, 2, 40));
  float ang = std::atan2(py, px) - rotationRad;
  float R = radius;
  float dR = 0.f;

  if (useSineCookie) {
    // SineCookie.qml: amp = implicitSize / 50 = radius / 25
    float amp = radius / 25.f;
    float rBase = radius - amp;
    float phase = ang * n + kHalfPi;
    R = rBase + std::sin(phase) * amp;
    dR = n * amp * std::cos(phase);
  } else {
    // MaterialCookie.qml: rotated 30 deg, plump rounded star lobes (inner ~0.8, soft rounding).
    float phase = (ang - (kPi / 6.f)) * n;
    float amp = radius * (n <= 12.f ? 0.095f : 0.072f);
    float rBase = radius - amp;
    float c = std::cos(phase);
    // Softly plump outer crests matching MaterialShapes rounded cookies.
    float lobe = c + 0.14f * (c * c - 0.5f);
    float dlobe = (-std::sin(phase) * (1.f + 0.28f * c)) * n;
    R = rBase + amp * lobe;
    dR = amp * dlobe;
  }
  float safeR = std::max(r, radius * 0.25f);
  float grad = std::sqrt(1.f + (dR / safeR) * (dR / safeR));
  float d = (r - R) / grad;
  return std::isfinite(d) ? d : radius;
}

// ------------------------------------------------------------------ legacy helpers
float shapeRadius(int shape, float t) {
  switch (shape) {
  case ShapeCircle: return 1.f;
  case ShapeSquircle: return squircleR(t, 4.f) / 1.19f;
  case ShapeBurst: return (0.86f + 0.14f * std::cos(12.f * t));
  case ShapeCookie: return (0.92f + 0.08f * std::cos(9.f * t));
  case ShapeClover: return (0.74f + 0.26f * std::cos(4.f * t));
  case ShapeFlower: return (0.78f + 0.22f * std::cos(8.f * t));
  case ShapePentagonLegacy: return polygonR(t + kPi * 0.5f, 5, 0.45f) * 0.95f;
  case ShapeTiltedSquare: return squircleR(t - 0.45f, 3.2f) / 1.22f;
  }
  return 1.f;
}

int popShapeForIndex(int i) {
  static constexpr int seq[] = {ShapeBurst, ShapeClover, ShapeFlower, ShapeCookie,
                                ShapePentagonLegacy};
  return seq[((i % 5) + 5) % 5];
}
int settleShapeForIndex(int i) {
  static constexpr int seq[] = {ShapeCircle, ShapeSquircle, ShapeTiltedSquare, ShapeCircle};
  return seq[((i % 4) + 4) % 4];
}

} // namespace llock
