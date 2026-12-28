// Damped harmonic oscillator, Material 3 Expressive Bezier curves, tweens & ErrorShake.
#pragma once
#include <algorithm>
#include <cmath>

#include "config.h"

namespace llock {

struct SpringSpec {
  float stiffness;
  float dampingRatio;
};

// Official M3 Expressive motion-scheme tokens.
namespace motion {
inline constexpr SpringSpec spatialFast{1400.f, 0.6f};
inline constexpr SpringSpec spatialDefault{700.f, 0.8f};
inline constexpr SpringSpec spatialSlow{300.f, 0.8f};
inline constexpr SpringSpec effectsFast{3800.f, 1.0f};
inline constexpr SpringSpec effectsDefault{1600.f, 1.0f};
inline constexpr SpringSpec effectsSlow{800.f, 1.0f};
} // namespace motion

// Global tuning derived from the animation preset / bounciness toggle.
struct MotionProfile {
  float speed = 1.f;      // time multiplier
  float bounceBias = 0.f; // added to spatial damping ratio (>0 = less bounce)
  bool spatialOvershoot = true;
  bool animateBlur = true;
  bool morph = true;

  static MotionProfile from(const LockConfig &c) {
    MotionProfile m;
    double sp = std::isfinite(c.speed) ? std::clamp(c.speed, 0.25, 3.0) : 1.0;
    m.speed = float(sp);
    m.animateBlur = c.blurAnimation;
    m.morph = c.morphShapes;
    switch (c.preset) {
    case AnimPreset::Expressive: m.bounceBias = 0.f; break;
    case AnimPreset::Balanced: m.bounceBias = 0.22f; break;
    case AnimPreset::Minimal:
      m.bounceBias = 0.6f;
      m.spatialOvershoot = false;
      m.morph = false;
      m.speed *= 1.25f;
      break;
    }
    if (!c.bouncy) {
      m.bounceBias = std::max(m.bounceBias, 0.5f);
      m.spatialOvershoot = false;
    }
    return m;
  }
};

struct Spring {
  float x = 0.f, v = 0.f, target = 0.f;
  float k = 700.f, c = 2.f * std::sqrt(700.f) * 0.8f;

  void configure(SpringSpec s, bool spatial, const MotionProfile &m) {
    float stiffness = (std::isfinite(s.stiffness) && s.stiffness > 0.f) ? s.stiffness : 700.f;
    float zeta = (std::isfinite(s.dampingRatio) && s.dampingRatio >= 0.f) ? s.dampingRatio : 1.f;
    if (spatial) {
      float bias = std::isfinite(m.bounceBias) ? m.bounceBias : 0.f;
      zeta = m.spatialOvershoot ? std::clamp(zeta + bias, 0.05f, 1.f) : std::max(zeta, 1.f);
    }
    k = stiffness;
    c = std::max(0.f, 2.f * zeta * std::sqrt(k));
  }
  void snap(float value) {
    float safe = std::isfinite(value) ? value : 0.f;
    x = target = safe;
    v = 0.f;
  }
  void step(float dt) {
    if (!std::isfinite(dt) || dt <= 0.f)
      return;
    dt = std::min(dt, 0.05f);
    if (!std::isfinite(target))
      target = 0.f;
    if (!std::isfinite(x) || !std::isfinite(v)) {
      x = target;
      v = 0.f;
      return;
    }
    float safeK = (std::isfinite(k) && k > 0.f) ? k : 700.f;
    float safeC = (std::isfinite(c) && c >= 0.f) ? c : 0.f;
    // Semi-implicit Euler; callers use fixed sub-steps (see kStep).
    float a = -safeK * (x - target) - safeC * v;
    v += a * dt;
    x += v * dt;
    if (!std::isfinite(x) || !std::isfinite(v)) {
      x = target;
      v = 0.f;
    }
  }
  bool settled(float eps = 0.0008f) const {
    if (!std::isfinite(x) || !std::isfinite(v) || !std::isfinite(target))
      return true;
    return std::fabs(x - target) < eps && std::fabs(v) < eps * 10.f;
  }
};

inline constexpr float kStep = 1.f / 240.f;

// ------------------------------------------------------------------ Bezier easing
// Matches Appearance.qml animationCurves (Qt Easing.BezierSpline).
struct CubicBezier {
  float x0 = 0.f, y0 = 0.f;
  float x1 = 0.f, y1 = 0.f;
  float x2 = 1.f, y2 = 1.f;
  float x3 = 1.f, y3 = 1.f;

  static float sampleCoord(float a, float b, float c, float d, float u) {
    float inv = 1.f - u;
    return inv * inv * inv * a + 3.f * inv * inv * u * b + 3.f * inv * u * u * c +
           u * u * u * d;
  }
  static float sampleDeriv(float a, float b, float c, float d, float u) {
    float inv = 1.f - u;
    return 3.f * inv * inv * (b - a) + 6.f * inv * u * (c - b) + 3.f * u * u * (d - c);
  }

  float evaluate(float x) const {
    if (!std::isfinite(x))
      return y0;
    if (x <= x0)
      return y0;
    if (x >= x3)
      return y3;
    float lo = 0.f, hi = 1.f;
    float u = (x3 - x0 > 1e-6f) ? std::clamp((x - x0) / (x3 - x0), 0.f, 1.f) : 0.f;
    for (int i = 0; i < 8; ++i) {
      float cx = sampleCoord(x0, x1, x2, x3, u);
      float err = cx - x;
      if (std::fabs(err) < 1e-5f)
        break;
      if (err < 0.f)
        lo = u;
      else
        hi = u;
      float dx = sampleDeriv(x0, x1, x2, x3, u);
      float next = (std::fabs(dx) > 1e-5f) ? (u - err / dx) : 0.5f * (lo + hi);
      if (!(next > lo && next < hi))
        next = 0.5f * (lo + hi);
      u = std::clamp(next, 0.f, 1.f);
    }
    float y = sampleCoord(y0, y1, y2, y3, u);
    return std::isfinite(y) ? y : y3;
  }
};

enum class CurveId {
  Linear,
  ExpressiveFastSpatial,
  ExpressiveDefaultSpatial,
  ExpressiveSlowSpatial,
  ExpressiveEffects,
  Emphasized,
  EmphasizedDecel,
  EmphasizedAccel,
  StandardDecel,
  InSine,
  OutSine,
};

inline float evalCurve(CurveId id, float t) {
  if (!std::isfinite(t))
    return 0.f;
  t = std::clamp(t, 0.f, 1.f);
  constexpr float kHalfPi = 1.57079632679f;
  switch (id) {
  case CurveId::Linear:
    return t;
  case CurveId::ExpressiveFastSpatial: {
    static constexpr CubicBezier c{0.f, 0.f, 0.42f, 1.67f, 0.21f, 0.90f, 1.f, 1.f};
    return c.evaluate(t);
  }
  case CurveId::ExpressiveDefaultSpatial: {
    static constexpr CubicBezier c{0.f, 0.f, 0.38f, 1.21f, 0.22f, 1.00f, 1.f, 1.f};
    return c.evaluate(t);
  }
  case CurveId::ExpressiveSlowSpatial: {
    static constexpr CubicBezier c{0.f, 0.f, 0.39f, 1.29f, 0.35f, 0.98f, 1.f, 1.f};
    return c.evaluate(t);
  }
  case CurveId::ExpressiveEffects: {
    static constexpr CubicBezier c{0.f, 0.f, 0.34f, 0.80f, 0.34f, 1.00f, 1.f, 1.f};
    return c.evaluate(t);
  }
  case CurveId::Emphasized: {
    static constexpr float kMidX = 1.f / 6.f;
    static constexpr CubicBezier c0{0.f, 0.f, 0.05f, 0.f, 2.f / 15.f, 0.06f, kMidX, 0.4f};
    static constexpr CubicBezier c1{kMidX, 0.4f, 5.f / 24.f, 0.82f, 0.25f, 1.f, 1.f, 1.f};
    return t <= kMidX ? c0.evaluate(t) : c1.evaluate(t);
  }
  case CurveId::EmphasizedDecel: {
    static constexpr CubicBezier c{0.f, 0.f, 0.05f, 0.7f, 0.1f, 1.f, 1.f, 1.f};
    return c.evaluate(t);
  }
  case CurveId::EmphasizedAccel: {
    static constexpr CubicBezier c{0.f, 0.f, 0.3f, 0.f, 0.8f, 0.15f, 1.f, 1.f};
    return c.evaluate(t);
  }
  case CurveId::StandardDecel: {
    static constexpr CubicBezier c{0.f, 0.f, 0.f, 0.f, 0.f, 1.f, 1.f, 1.f};
    return c.evaluate(t);
  }
  case CurveId::InSine:
    return 1.f - std::cos(t * kHalfPi);
  case CurveId::OutSine:
    return std::sin(t * kHalfPi);
  }
  return t;
}

inline CurveId clampCurveForMotion(CurveId id, bool allowOvershoot) {
  if (allowOvershoot)
    return id;
  switch (id) {
  case CurveId::ExpressiveFastSpatial:
  case CurveId::ExpressiveDefaultSpatial:
  case CurveId::ExpressiveSlowSpatial:
    return CurveId::ExpressiveEffects;
  default:
    return id;
  }
}

struct Tween {
  float from = 0.f;
  float to = 0.f;
  float val = 0.f;
  float elapsed = 0.f;
  float duration = 0.f;
  CurveId curve = CurveId::ExpressiveEffects;
  bool running = false;

  void snap(float v) {
    float safe = std::isfinite(v) ? v : 0.f;
    from = to = val = safe;
    elapsed = 0.f;
    duration = 0.f;
    running = false;
  }
  void animateTo(float newTarget, float durationSec, CurveId c) {
    float safeTarget = std::isfinite(newTarget) ? newTarget : 0.f;
    float safeCur = std::isfinite(val) ? val : safeTarget;
    if (running && std::fabs(to - safeTarget) < 1e-5f)
      return;
    if (!running && std::fabs(safeCur - safeTarget) < 1e-5f) {
      snap(safeTarget);
      return;
    }
    if (!std::isfinite(durationSec) || durationSec <= 1e-5f) {
      snap(safeTarget);
      return;
    }
    from = safeCur;
    to = safeTarget;
    elapsed = 0.f;
    duration = durationSec;
    curve = c;
    running = true;
  }
  void startFromTo(float startVal, float endVal, float durationSec, CurveId c) {
    float s = std::isfinite(startVal) ? startVal : 0.f;
    float e = std::isfinite(endVal) ? endVal : 0.f;
    if (!std::isfinite(durationSec) || durationSec <= 1e-5f) {
      snap(e);
      return;
    }
    from = val = s;
    to = e;
    elapsed = 0.f;
    duration = durationSec;
    curve = c;
    running = true;
  }
  void advance(float dt) {
    if (!running)
      return;
    if (!std::isfinite(dt) || dt <= 0.f)
      return;
    dt = std::min(dt, 0.05f);
    if (!std::isfinite(duration) || duration <= 1e-5f) {
      snap(to);
      return;
    }
    elapsed += dt;
    if (elapsed >= duration) {
      val = to;
      running = false;
      return;
    }
    float t = std::clamp(elapsed / duration, 0.f, 1.f);
    float eased = evalCurve(curve, t);
    float next = from + (to - from) * eased;
    val = std::isfinite(next) ? next : to;
  }
};

// Matches ii/modules/common/widgets/ErrorShakeAnimation.qml exactly:
// 0 -> -30 (50ms) -> +30 (50ms) -> -15 (40ms) -> +15 (40ms) -> 0 (30ms)
struct ErrorShake {
  static constexpr float kDistance = 30.f;
  static constexpr float kTotalSec = 0.210f;
  float distance = kDistance;
  float elapsed = 0.f;
  bool running = false;

  void trigger() {
    elapsed = 0.f;
    running = true;
  }
  void stop() {
    elapsed = 0.f;
    running = false;
  }
  void advance(float dt) {
    if (!running || !std::isfinite(dt) || dt <= 0.f)
      return;
    elapsed += std::min(dt, 0.05f);
    if (elapsed >= kTotalSec) {
      elapsed = 0.f;
      running = false;
    }
  }
  bool active() const { return running; }
  float offset() const {
    if (!running || !std::isfinite(elapsed))
      return 0.f;
    const float t = elapsed;
    const float d = (std::isfinite(distance) && distance > 0.f) ? distance : kDistance;
    if (t < 0.050f)
      return -d * (t / 0.050f);
    if (t < 0.100f)
      return -d + 2.f * d * ((t - 0.050f) / 0.050f);
    if (t < 0.140f)
      return d - 1.5f * d * ((t - 0.100f) / 0.040f);
    if (t < 0.180f)
      return -0.5f * d + d * ((t - 0.140f) / 0.040f);
    if (t < kTotalSec)
      return 0.5f * d * (1.f - (t - 0.180f) / 0.030f);
    return 0.f;
  }
};

} // namespace llock
