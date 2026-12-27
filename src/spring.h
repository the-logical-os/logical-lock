// Damped harmonic oscillator + Material 3 Expressive motion tokens.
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
    m.speed = float(c.speed);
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
    float zeta = s.dampingRatio;
    if (spatial) {
      zeta = m.spatialOvershoot ? std::min(1.f, zeta + m.bounceBias) : std::max(zeta, 1.f);
    }
    k = s.stiffness;
    c = 2.f * zeta * std::sqrt(k);
  }
  void snap(float value) {
    x = target = value;
    v = 0.f;
  }
  void step(float dt) {
    // Semi-implicit Euler; callers use fixed sub-steps (see kStep).
    float a = -k * (x - target) - c * v;
    v += a * dt;
    x += v * dt;
  }
  bool settled(float eps = 0.0008f) const {
    return std::fabs(x - target) < eps && std::fabs(v) < eps * 10.f;
  }
};

inline constexpr float kStep = 1.f / 240.f;

} // namespace llock
