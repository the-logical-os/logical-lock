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
} // namespace

int passwordShapeForIndex(int index) {
  return ((index % kPasswordExpressiveShapeCount) + kPasswordExpressiveShapeCount) %
         kPasswordExpressiveShapeCount;
}

float shapeSignedDistanceMorph(int shapeId, float px, float py, float halfSize, float morph,
                               float rotationRad) {
  if (!std::isfinite(px) || !std::isfinite(py) || !std::isfinite(halfSize) || halfSize <= 1e-4f)
    return 1.f;
  const float safeMorph = std::isfinite(morph) ? std::clamp(morph, 0.f, 1.f) : 0.f;
  const float rot = std::isfinite(rotationRad) ? rotationRad : 0.f;
  const float c = std::cos(rot);
  const float s = std::sin(rot);
  const float rx = c * px + s * py;
  const float ry = -s * px + c * py;
  const float x = rx / halfSize;
  const float y = ry / halfSize;
  float d = 1.f;

  switch (shapeId) {
  case PwSquircle: {
    // Soft rounded square (squircle-like superellipse).
    d = sdRoundBox2D(x, y, 0.98f, 0.98f, 0.64f);
    break;
  }
  case PwClover4Leaf: {
    // Soft four-leaf clover with connected center.
    constexpr float o = 0.36f;
    constexpr float r = 0.48f;
    float d0 = std::hypot(x - o, y - o) - r;
    float d1 = std::hypot(x + o, y - o) - r;
    float d2 = std::hypot(x - o, y + o) - r;
    float d3 = std::hypot(x + o, y + o) - r;
    d = sminPoly(sminPoly(d0, d1, 0.24f), sminPoly(d2, d3, 0.24f), 0.24f);
    break;
  }
  case PwRoundedDiamond: {
    d = sdRhombus2D(x, y, 0.68f, 0.82f) - 0.18f;
    break;
  }
  case PwSoftPill: {
    // Upright soft pill / arch.
    d = sdRoundBox2D(x, y, 0.62f, 0.95f, 0.62f);
    break;
  }
  case PwSimpleDot: {
    d = std::hypot(x, y) - 1.0f;
    break;
  }
  case PwPentagon: {
    // Cookie day bubble (preserves the original compact pentagon token).
    d = sdRegularPentagon(x, y, 0.64f) - 0.16f;
    break;
  }
  case PwCookiePill:
  default: {
    // Cookie month bubble: diagonal rounded pill token.
    constexpr float kInvSqrt2 = 0.70710678f;
    float rxq = (x - y) * kInvSqrt2;
    float ryq = (x + y) * kInvSqrt2;
    d = sdRoundBox2D(rxq, ryq, 0.80f, 0.42f, 0.42f);
    break;
  }
  }

  if (shapeId <= PwSimpleDot) {
    const float dCircle = std::hypot(x, y) - 1.0f;
    d = d + (dCircle - d) * safeMorph;
  }
  float res = d * halfSize;
  return std::isfinite(res) ? res : halfSize;
}

float shapeSignedDistance(int shapeId, float px, float py, float halfSize) {
  return shapeSignedDistanceMorph(shapeId, px, py, halfSize, 0.f, 0.f);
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
    float amp = radius / 25.f;
    float rBase = radius - amp;
    float phase = ang * n + kHalfPi;
    R = rBase + std::sin(phase) * amp;
    dR = n * amp * std::cos(phase);
  } else {
    float phase = (ang - (kPi / 6.f)) * n;
    float amp = radius * (n <= 12.f ? 0.095f : 0.072f);
    float rBase = radius - amp;
    float c = std::cos(phase);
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

} // namespace llock
