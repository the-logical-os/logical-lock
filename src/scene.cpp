#include "scene.h"

#include <algorithm>
#include <cmath>

namespace llock {

Scene::Scene(const LockConfig &cfg) : cfg_(cfg), profile_(MotionProfile::from(cfg)) {
  const auto &m = profile_;
  lockT_.configure(motion::effectsSlow, false, m);
  clockIn_.configure(motion::spatialDefault, true, m);
  clockA_.configure(motion::effectsDefault, false, m);
  pillOpen_.configure(motion::spatialFast, true, m);
  pillWidth_.configure(motion::spatialDefault, true, m);
  pillWidth_.snap(44.f);
  glow_.configure(motion::effectsDefault, false, m);
  flash_.configure(motion::effectsSlow, false, m);
  unlockT_.configure(motion::effectsFast, false, m);
  // Shake: deliberately under-damped (a visible horizontal wobble).
  shake_.k = 900.f;
  shake_.c = 2.f * (m.spatialOvershoot ? 0.16f : 0.5f) * std::sqrt(900.f);
  for (auto &b : buttons_) {
    b.hover.configure(motion::effectsFast, false, m);
    b.press.configure(motion::spatialFast, false, m);
  }
}

void Scene::setHover(DockButton b, bool on) {
  buttons_[int(b)].hover.target = on ? 1.f : 0.f;
}

void Scene::setPressed(DockButton b, bool on) {
  buttons_[int(b)].press.target = on ? 1.f : 0.f;
}

void Scene::resetPointers() {
  for (auto &b : buttons_) {
    b.hover.target = 0.f;
    b.press.target = 0.f;
  }
}

void Scene::start(double now) {
  started_ = true;
  last_ = now;
  lastInput_ = now;
  lockT_.target = 1.f;
  clockStartAt_ = now + 0.06;
  if (!profile_.animateBlur)
    lockT_.snap(1.f);
}

int Scene::liveCount() const {
  int n = 0;
  for (auto &s : slots_)
    if (!s.dying)
      ++n;
  return n;
}

void Scene::relayout() {
  int n = liveCount();
  float step = kShapeStep;
  float maxInner = kPillMaxWidth - 2.f * kPillPad;
  if (n * step > maxInner)
    step = maxInner / float(n);
  int i = 0;
  for (auto &s : slots_) {
    if (s.dying)
      continue;
    s.x.target = (float(i) - float(n - 1) * 0.5f) * step;
    ++i;
  }
  float w = std::max(2.f * kPillPad + float(std::max(n, 1)) * step, 2.f * kPillPad + kShapeStep);
  pillWidth_.target = pillOpen_.target > 0.5f ? std::min(w, kPillMaxWidth) : 44.f;
}

void Scene::typed(double now) {
  if (unlocking_ || verifying_)
    return;
  touch(now);
  closeAt_ = -1;
  if (liveCount() >= kMaxVisible) { // buffer keeps growing; visuals saturate
    ++overflow_;
    return;
  }
  CharSlot s;
  const auto &m = profile_;
  int idx = nextIndex_++;
  s.index = idx;
  s.popShape = popShapeForIndex(idx);
  s.settleShape = settleShapeForIndex(idx);
  if (!m.morph) {
    s.popShape = s.settleShape = ShapeCircle;
  }
  s.pop.configure(motion::spatialFast, true, m);
  s.morph.configure(motion::spatialDefault, true, m);
  s.rot.configure(motion::spatialDefault, true, m);
  s.x.configure(motion::spatialFast, true, m);
  s.err.configure(motion::effectsSlow, false, m);
  s.pop.x = 0.f;
  s.pop.target = 1.f;
  s.morph.x = 0.f;
  s.morph.target = 1.f;
  s.rot.x = (idx % 2 ? 0.9f : -0.9f) * (m.morph ? 1.f : 0.f);
  s.rot.target = 0.f;
  slots_.push_back(s);
  pillOpen_.target = 1.f;
  glow_.target = 1.f;
  relayout();
  // New slot starts at its final x (only the others slide).
  slots_.back().x.x = slots_.back().x.target;
}

void Scene::backspace(double now) {
  if (unlocking_ || verifying_)
    return;
  touch(now);
  if (overflow_ > 0) {
    --overflow_;
    return;
  }
  for (auto it = slots_.rbegin(); it != slots_.rend(); ++it) {
    if (!it->dying) {
      it->dying = true;
      it->pop.target = 0.f;
      it->morph.target = 0.f;
      break;
    }
  }
  relayout();
}

void Scene::submit(double now) {
  if (unlocking_ || verifying_ || liveCount() == 0)
    return;
  touch(now);
  verifying_ = true;
  glow_.target = 1.f;
}

void Scene::killAllSlots(double now, double delay) {
  for (auto &s : slots_)
    if (!s.dying && s.dieAt < 0)
      s.dieAt = now + delay;
}

void Scene::authResult(bool ok, double now) {
  verifying_ = false;
  overflow_ = 0;
  if (ok) {
    beginUnlock(now);
    return;
  }
  shake_.v = 2200.f;
  flash_.x = 1.f;
  flash_.target = 0.f;
  for (auto &s : slots_) {
    s.err.x = 1.f;
    s.err.target = 0.f;
  }
  killAllSlots(now, 0.38);
  closeAt_ = now + 1.0;
  touch(now);
}

void Scene::collapse(double now) {
  if (unlocking_)
    return;
  overflow_ = 0;
  collapsed_ = true;
  for (auto &s : slots_)
    if (!s.dying) {
      s.dying = true;
      s.pop.target = 0.f;
      s.morph.target = 0.f;
    }
  pillOpen_.target = 0.f;
  glow_.target = 0.f;
  closeAt_ = -1;
  relayout();
}

void Scene::beginUnlock(double now) {
  unlocking_ = true;
  verifying_ = false;
  unlockT_.target = 1.f;
  lockT_.target = 0.f;
  pillOpen_.target = 0.f;
  clockA_.target = 0.f;
}

void Scene::wake(double now) {
  if (!active()) {
    last_ = now;
    acc_ = 0;
  }
}

void Scene::stepAll(float dt) {
  lockT_.step(dt);
  clockIn_.step(dt);
  clockA_.step(dt);
  pillOpen_.step(dt);
  pillWidth_.step(dt);
  shake_.step(dt);
  flash_.step(dt);
  glow_.step(dt);
  unlockT_.step(dt);
  for (auto &b : buttons_) {
    b.hover.step(dt);
    b.press.step(dt);
  }
  for (auto &s : slots_) {
    s.pop.step(dt);
    s.morph.step(dt);
    s.rot.step(dt);
    s.x.step(dt);
    s.err.step(dt);
  }
  if (verifying_)
    wave_ += dt * 9.f;
}

void Scene::advance(double now) {
  if (!started_)
    return;
  // Timed events.
  if (clockStartAt_ >= 0 && now >= clockStartAt_) {
    clockIn_.target = 1.f;
    clockA_.target = 1.f;
    clockStartAt_ = -1;
    if (!profile_.spatialOvershoot)
      clockIn_.configure(motion::effectsDefault, false, profile_);
  }
  bool relay = false;
  for (auto &s : slots_)
    if (!s.dying && s.dieAt >= 0 && now >= s.dieAt) {
      s.dying = true;
      s.dieAt = -1;
      s.pop.target = 0.f;
      s.morph.target = 0.f;
      relay = true;
    }
  if (relay)
    relayout();
  if (closeAt_ >= 0 && now >= closeAt_) {
    closeAt_ = -1;
    collapse(now);
  }
  if (!unlocking_ && !verifying_ && pillOpen_.target > 0.5f &&
      now - lastInput_ >= cfg_.idleTimeoutSec)
    collapse(now);

  double dt = now - last_;
  last_ = now;
  if (dt > 0) {
    acc_ += std::min(dt, 0.1) * profile_.speed;
    while (acc_ >= kStep) {
      stepAll(kStep);
      acc_ -= kStep;
    }
  }
  slots_.erase(std::remove_if(slots_.begin(), slots_.end(),
                              [](const CharSlot &s) {
                                return s.dying && s.pop.x < 0.01f && std::fabs(s.pop.v) < 0.5f;
                              }),
               slots_.end());
}

bool Scene::active() const {
  if (!started_)
    return false;
  if (verifying_ || clockStartAt_ >= 0)
    return true;
  const Spring *sp[] = {&lockT_, &clockIn_, &clockA_, &pillOpen_, &pillWidth_,
                        &shake_, &flash_,   &glow_,   &unlockT_};
  for (auto *s : sp)
    if (!s->settled())
      return true;
  for (auto &b : buttons_)
    if (!b.hover.settled() || !b.press.settled())
      return true;
  for (auto &s : slots_) {
    if (s.dieAt >= 0 || s.dying)
      return true;
    if (!s.pop.settled() || !s.morph.settled() || !s.rot.settled() || !s.x.settled() ||
        !s.err.settled())
      return true;
  }
  return false;
}

double Scene::nextDeadline() const {
  double d = -1;
  auto consider = [&](double t) {
    if (t >= 0 && (d < 0 || t < d))
      d = t;
  };
  consider(clockStartAt_);
  consider(closeAt_);
  for (auto &s : slots_)
    consider(s.dieAt);
  if (!unlocking_ && !verifying_ && pillOpen_.target > 0.5f)
    consider(lastInput_ + cfg_.idleTimeoutSec);
  return d;
}

float Scene::blurAmount() const {
  float un = std::clamp(unlockT_.x, 0.f, 1.f);
  if (!profile_.animateBlur)
    return un > 0.5f ? 0.f : cfg_.backgroundBlur;
  return cfg_.backgroundBlur * std::clamp(lockT_.x, 0.f, 1.f) * (1.f - un);
}
float Scene::scrimAlpha() const {
  float un = std::clamp(unlockT_.x, 0.f, 1.f);
  float t = profile_.animateBlur ? std::clamp(lockT_.x, 0.f, 1.f) : 1.f;
  return cfg_.backgroundScrim * t * (1.f - un);
}
float Scene::zoom() const { return 1.f + 0.04f * std::clamp(unlockT_.x, 0.f, 1.f); }
float Scene::clockAlpha() const {
  return std::clamp(clockA_.x, 0.f, 1.f) * (1.f - std::clamp(unlockT_.x, 0.f, 1.f));
}
float Scene::clockScale() const {
  float un = std::clamp(unlockT_.x, 0.f, 1.f);
  return (0.84f + 0.16f * clockIn_.x) * (1.f + 0.05f * un);
}
float Scene::clockOffsetY() const {
  float un = std::clamp(unlockT_.x, 0.f, 1.f);
  return (1.f - clockIn_.x) * 56.f - 36.f * un;
}
float Scene::pillAlpha() const {
  float un = std::clamp(unlockT_.x, 0.f, 1.f);
  return std::clamp(pillOpen_.x * 1.4f, 0.f, 1.f) * (1.f - un);
}

} // namespace llock
