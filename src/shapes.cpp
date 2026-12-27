#include "shapes.h"

#include <algorithm>
#include <cmath>

namespace llock {

namespace {
constexpr float kPi = 3.14159265358979f;

float squircleR(float t, float n) {
  float c = std::fabs(std::cos(t)), s = std::fabs(std::sin(t));
  return std::pow(std::pow(c, n) + std::pow(s, n), -1.f / n);
}
float polygonR(float t, int n, float round) {
  float seg = 2.f * kPi / float(n);
  float a = std::fmod(t + seg * 0.5f + 100.f * kPi * 2.f, seg) - seg * 0.5f;
  float poly = std::cos(kPi / float(n)) / std::cos(a);
  return poly + (1.f - poly) * round; // blend to circle for soft corners
}
} // namespace

float shapeRadius(int shape, float t) {
  switch (shape) {
  case ShapeCircle: return 1.f;
  case ShapeSquircle: return squircleR(t, 4.f) / 1.19f; // normalise corner reach
  case ShapeBurst: return (0.86f + 0.14f * std::cos(12.f * t)) ;
  case ShapeCookie: return (0.92f + 0.08f * std::cos(9.f * t));
  case ShapeClover: return (0.74f + 0.26f * std::cos(4.f * t));
  case ShapeFlower: return (0.78f + 0.22f * std::cos(8.f * t));
  case ShapePentagon: return polygonR(t + kPi * 0.5f, 5, 0.45f) / 1.0f * 0.95f;
  case ShapeTiltedSquare: return squircleR(t - 0.45f, 3.2f) / 1.22f;
  }
  return 1.f;
}

int popShapeForIndex(int i) {
  static constexpr int seq[] = {ShapeBurst, ShapeClover, ShapeFlower, ShapeCookie, ShapePentagon};
  return seq[((i % 5) + 5) % 5];
}
int settleShapeForIndex(int i) {
  static constexpr int seq[] = {ShapeCircle, ShapeSquircle, ShapeTiltedSquare, ShapeCircle};
  return seq[((i % 4) + 4) % 4];
}

} // namespace llock
