#include "scene.h"

#include <algorithm>
#include <cmath>

namespace llock {

void TextChangeAnim::init(const std::string &t) {
  currentText = t;
  pendingText.clear();
  phase = 0;
  elapsed = 0.f;
  offsetY = 0.f;
  opacity = 1.f;
}

void TextChangeAnim::set(const std::string &next, bool animate) {
  if (phase == 0 && next == currentText)
    return;
  if (phase == 1 && next == pendingText)
    return;
  if (phase == 2 && next == currentText)
    return;
  if (!animate || currentText.empty()) {
    init(next);
    return;
  }
  pendingText = next;
  phase = 1;
  elapsed = 0.f;
}

void TextChangeAnim::advance(float dt) {
  if (phase == 0 || !std::isfinite(dt) || dt <= 0.f)
    return;
  constexpr float kHalfSec = 0.150f;
  constexpr float kDist = 6.f;
  elapsed += std::min(dt, 0.05f);
  if (phase == 1) {
    if (elapsed >= kHalfSec) {
      currentText = std::move(pendingText);
      pendingText.clear();
      phase = 2;
      elapsed = 0.f;
      offsetY = kDist;
      opacity = 0.f;
    } else {
      float e = evalCurve(CurveId::InSine, elapsed / kHalfSec);
      offsetY = -kDist * e;
      opacity = 1.f - e;
    }
  } else if (phase == 2) {
    if (elapsed >= kHalfSec) {
      phase = 0;
      elapsed = 0.f;
      offsetY = 0.f;
      opacity = 1.f;
    } else {
      float e = evalCurve(CurveId::OutSine, elapsed / kHalfSec);
      offsetY = kDist * (1.f - e);
      opacity = e;
    }
  }
}

Scene::Scene(const LockConfig &cfg) : cfg_(cfg), profile_(MotionProfile::from(cfg)) {
  toolbarScale_.snap(0.9f);
  toolbarOpacity_.snap(0.f);
  blurT_.snap(0.f);
  zoomT_.snap(0.f);
  clockOpacity_.snap(0.f);
  scrollX_.snap(0.f);
  cursorX_.snap(0.f);
  hourAngleDeg_.snap(-90.f);
  minuteAngleDeg_.snap(-90.f);
  for (auto &b : buttons_) {
    b.hover.snap(0.f);
    b.press.snap(0.f);
    b.toggled.snap(0.f);
    b.ripple.radiusT.snap(0.f);
    b.ripple.opacity.snap(0.f);
  }
  buttons_[int(DockButton::Confirm)].toggled.snap(1.f);
  layoutAnim_.init("");
  clockTimeAnim_.init("");
  clockHourAnim_.init("");
  clockMinAnim_.init("");
}

void Scene::applyConfig(const LockConfig &cfg) {
  cfg_ = cfg;
  profile_ = MotionProfile::from(cfg);
  if (!cfg_.cookie.constantlyRotate)
    cookieRotationDeg_ = 0.f;
}

void Scene::start(double now) {
  started_ = true;
  last_ = std::isfinite(now) ? now : 0.0;
  lastInput_ = last_;
  unlocking_ = false;
  verifying_ = false;
  unlockFailed_ = false;
  targetAction_ = TargetAction::Unlock;
  syncToggleTweens();

  toolbarScale_.startFromTo(0.9f, 1.0f, 0.500f, spatialCurve(CurveId::ExpressiveFastSpatial));
  toolbarOpacity_.startFromTo(0.f, 1.0f, 0.200f, CurveId::ExpressiveEffects);
  clockOpacity_.startFromTo(0.f, 1.0f, 0.200f, CurveId::ExpressiveEffects);
  if (profile_.animateBlur && cfg_.blurEnable) {
    blurT_.startFromTo(0.f, 1.0f, 0.400f, CurveId::ExpressiveEffects);
    zoomT_.startFromTo(0.f, 1.0f, 0.400f, spatialCurve(CurveId::ExpressiveDefaultSpatial));
  } else {
    blurT_.snap(cfg_.blurEnable ? 1.f : 0.f);
    zoomT_.snap(cfg_.blurEnable ? 1.f : 0.f);
  }
}

void Scene::touch(double now) {
  if (std::isfinite(now))
    lastInput_ = now;
}

void Scene::setClockTime(int hour, int minute) {
  int h = ((hour % 12) + 12) % 12;
  int m = ((minute % 60) + 60) % 60;
  float targetM = -90.f + 6.f * float(m);
  float targetH = -90.f + 30.f * (float(h) + float(m) / 60.f);
  if (!clockInit_) {
    clockInit_ = true;
    hourAngleDeg_.snap(targetH);
    minuteAngleDeg_.snap(targetM);
    return;
  }
  auto clockwiseDelta = [](float cur, float target) {
    float curMod = std::fmod(cur, 360.f);
    float tgtMod = std::fmod(target, 360.f);
    float d = tgtMod - curMod;
    while (d < 0.f)
      d += 360.f;
    while (d >= 360.f)
      d -= 360.f;
    return d;
  };
  float dm = clockwiseDelta(minuteAngleDeg_.val, targetM);
  float dh = clockwiseDelta(hourAngleDeg_.val, targetH);
  if (dm > 0.05f)
    minuteAngleDeg_.animateTo(minuteAngleDeg_.val + dm, 0.300f, CurveId::Emphasized);
  if (dh > 0.05f)
    hourAngleDeg_.animateTo(hourAngleDeg_.val + dh, 0.300f, CurveId::Emphasized);
}

void Scene::setDigitalClockText(const std::string &timeText, const std::string &hourText,
                                const std::string &minText) {
  const bool animate = cfg_.digital.animateChange && started_ && !unlocking_;
  clockTimeAnim_.set(timeText, animate);
  clockHourAnim_.set(hourText, animate);
  clockMinAnim_.set(minText, animate);
}

void Scene::setLayoutCode(const std::string &code) {
  layoutAnim_.set(code, started_ && !unlocking_);
}

void Scene::setCtrlHeld(bool held) { ctrlHeld_ = held; }

void Scene::syncToggleTweens() {
  buttons_[int(DockButton::Confirm)].toggled.animateTo(1.f, 0.200f, CurveId::ExpressiveEffects);
  buttons_[int(DockButton::Sleep)].toggled.animateTo(0.f, 0.200f, CurveId::ExpressiveEffects);
  buttons_[int(DockButton::Poweroff)].toggled.animateTo(
      targetAction_ == TargetAction::Poweroff ? 1.f : 0.f, 0.200f, CurveId::ExpressiveEffects);
  buttons_[int(DockButton::Reboot)].toggled.animateTo(
      targetAction_ == TargetAction::Reboot ? 1.f : 0.f, 0.200f, CurveId::ExpressiveEffects);
}

void Scene::setTargetAction(TargetAction action, double now) {
  touch(now);
  targetAction_ = action;
  syncToggleTweens();
}

void Scene::toggleTargetAction(TargetAction action, double now) {
  touch(now);
  if (targetAction_ == action)
    targetAction_ = TargetAction::Unlock;
  else
    targetAction_ = action;
  syncToggleTweens();
}

void Scene::setHover(DockButton b, bool on) {
  if (int(b) < 0 || int(b) >= int(DockButton::Count))
    return;
  buttons_[int(b)].hover.animateTo(on ? 1.f : 0.f, 0.200f, CurveId::ExpressiveEffects);
}

void Scene::setPressed(DockButton b, bool on) {
  if (int(b) < 0 || int(b) >= int(DockButton::Count))
    return;
  buttons_[int(b)].press.animateTo(on ? 1.f : 0.f, 0.120f, CurveId::ExpressiveEffects);
}

void Scene::startRipple(DockButton b, float normX, float normY) {
  if (int(b) < 0 || int(b) >= int(DockButton::Count))
    return;
  auto &rp = buttons_[int(b)].ripple;
  rp.active = true;
  rp.x = std::clamp(std::isfinite(normX) ? normX : 0.f, -1.f, 1.f);
  rp.y = std::clamp(std::isfinite(normY) ? normY : 0.f, -1.f, 1.f);
  rp.radiusT.startFromTo(0.f, 1.f, 0.600f, CurveId::StandardDecel);
  rp.opacity.snap(1.f);
}

void Scene::endRipple(DockButton b) {
  if (int(b) < 0 || int(b) >= int(DockButton::Count))
    return;
  auto &rp = buttons_[int(b)].ripple;
  if (rp.active)
    rp.opacity.animateTo(0.f, 0.400f, CurveId::StandardDecel);
}

void Scene::resetPointers() {
  for (int i = 0; i < int(DockButton::Count); ++i) {
    buttons_[i].hover.animateTo(0.f, 0.200f, CurveId::ExpressiveEffects);
    buttons_[i].press.animateTo(0.f, 0.120f, CurveId::ExpressiveEffects);
    endRipple(DockButton(i));
  }
}

int Scene::liveCount() const {
  int n = 0;
  for (const auto &s : slots_)
    if (!s.dying)
      ++n;
  return n;
}

void Scene::updateScrollAndCursor() {
  int n = liveCount();
  float contentW = float(n) * kCharSize;
  float targetScroll = std::max(0.f, contentW - kPasswordBoxInnerW);
  float targetCursor = float(n) * kCharSize;
  scrollX_.animateTo(targetScroll, 0.400f, CurveId::EmphasizedDecel);
  cursorX_.animateTo(targetCursor, 0.400f, CurveId::EmphasizedDecel);
}

void Scene::typed(double now) {
  if (unlocking_ || verifying_)
    return;
  touch(now);
  unlockFailed_ = false;
  if (liveCount() >= kMaxVisible) {
    ++overflow_;
    return;
  }
  PasswordCharSlot s;
  int idx = nextIndex_++;
  s.index = idx;
  s.pos = liveCount();
  s.shape = profile_.morph ? passwordShapeForIndex(idx) : PwSimpleDot;
  s.opacity.startFromTo(0.f, 1.f, 0.050f, CurveId::ExpressiveEffects);
  s.scale.startFromTo(0.5f, 1.f, 0.200f, spatialCurve(CurveId::ExpressiveFastSpatial));
  s.size.startFromTo(0.f, kShapeTargetSize, 0.250f, spatialCurve(CurveId::ExpressiveFastSpatial));
  s.colorT.startFromTo(0.f, 1.f, 1.000f, CurveId::ExpressiveEffects);
  slots_.push_back(s);
  updateScrollAndCursor();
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
      it->scale.animateTo(0.f, 0.120f, CurveId::EmphasizedAccel);
      it->opacity.animateTo(0.f, 0.120f, CurveId::EmphasizedAccel);
      break;
    }
  }
  updateScrollAndCursor();
}

void Scene::submit(double now) {
  if (unlocking_ || verifying_)
    return;
  touch(now);
  verifying_ = true;
}

void Scene::authResult(bool ok, double now) {
  verifying_ = false;
  overflow_ = 0;
  if (ok) {
    unlockFailed_ = false;
    beginUnlock(now);
    return;
  }
  // LockContext.qml: clear text, set screenUnlockFailed = true, trigger ErrorShakeAnimation.
  unlockFailed_ = true;
  for (auto &s : slots_) {
    if (!s.dying) {
      s.dying = true;
      s.scale.animateTo(0.f, 0.120f, CurveId::EmphasizedAccel);
      s.opacity.animateTo(0.f, 0.120f, CurveId::EmphasizedAccel);
    }
  }
  nextIndex_ = 0;
  updateScrollAndCursor();
  shake_.trigger();
  touch(now);
}

void Scene::collapse(double now) {
  if (unlocking_)
    return;
  overflow_ = 0;
  nextIndex_ = 0;
  collapsed_ = true;
  for (auto &s : slots_) {
    if (!s.dying) {
      s.dying = true;
      s.scale.animateTo(0.f, 0.120f, CurveId::EmphasizedAccel);
      s.opacity.animateTo(0.f, 0.120f, CurveId::EmphasizedAccel);
    }
  }
  updateScrollAndCursor();
  touch(now);
}

void Scene::resetContext(double now) {
  targetAction_ = TargetAction::Unlock;
  syncToggleTweens();
  collapse(now);
}

void Scene::beginUnlock(double now) {
  touch(now);
  unlocking_ = true;
  verifying_ = false;
  blurT_.animateTo(0.f, 0.250f, CurveId::ExpressiveEffects);
  zoomT_.animateTo(0.f, 0.250f, CurveId::ExpressiveEffects);
  toolbarOpacity_.animateTo(0.f, 0.200f, CurveId::ExpressiveEffects);
  toolbarScale_.animateTo(0.9f, 0.200f, CurveId::EmphasizedAccel);
  clockOpacity_.animateTo(0.f, 0.200f, CurveId::ExpressiveEffects);
}

void Scene::wake(double now) {
  if (!std::isfinite(now))
    return;
  if (!active())
    last_ = now;
}

void Scene::stepAll(float dt) {
  toolbarScale_.advance(dt);
  toolbarOpacity_.advance(dt);
  blurT_.advance(dt);
  zoomT_.advance(dt);
  clockOpacity_.advance(dt);
  scrollX_.advance(dt);
  cursorX_.advance(dt);
  hourAngleDeg_.advance(dt);
  minuteAngleDeg_.advance(dt);
  shake_.advance(dt);
  layoutAnim_.advance(dt);
  clockTimeAnim_.advance(dt);
  clockHourAnim_.advance(dt);
  clockMinAnim_.advance(dt);

  for (auto &b : buttons_) {
    b.hover.advance(dt);
    b.press.advance(dt);
    b.toggled.advance(dt);
    if (b.ripple.active) {
      b.ripple.radiusT.advance(dt);
      b.ripple.opacity.advance(dt);
      if (!b.ripple.opacity.running && b.ripple.opacity.val <= 0.001f)
        b.ripple.active = false;
    }
  }
  for (auto &s : slots_) {
    s.opacity.advance(dt);
    s.scale.advance(dt);
    s.size.advance(dt);
    s.colorT.advance(dt);
  }
  if (cfg_.cookie.constantlyRotate && started_ && !unlocking_) {
    // 360 deg over 30s (RotationAnimation from: 360 to: 0 duration: 30000)
    cookieRotationDeg_ -= dt * 12.f;
    while (cookieRotationDeg_ < 0.f)
      cookieRotationDeg_ += 360.f;
  }
}

void Scene::advance(double now) {
  if (!started_ || !std::isfinite(now))
    return;

  // LockContext.qml passwordClearTimer (default 10s).
  if (!unlocking_ && !verifying_ && (liveCount() > 0 || targetAction_ != TargetAction::Unlock) &&
      (now - lastInput_) >= cfg_.idleTimeoutSec) {
    resetContext(now);
  }

  double rawDt = now - last_;
  last_ = now;
  if (!std::isfinite(rawDt) || rawDt < 0.0)
    rawDt = 0.0;
  double speed = std::isfinite(double(profile_.speed)) ? std::clamp(double(profile_.speed), 0.25, 3.75) : 1.0;
  double dt = std::min(rawDt, 0.05) * speed;
  while (dt > 0.0) {
    float sub = static_cast<float>(std::min(dt, 0.05));
    stepAll(sub);
    dt -= sub;
  }

  slots_.erase(std::remove_if(slots_.begin(), slots_.end(),
                              [](const PasswordCharSlot &s) {
                                return s.dying && !s.opacity.running && s.opacity.val <= 0.005f;
                              }),
               slots_.end());
}

bool Scene::active() const {
  if (!started_)
    return false;
  if (verifying_ || shake_.active() || layoutAnim_.active() || clockTimeAnim_.active() ||
      clockHourAnim_.active() || clockMinAnim_.active())
    return true;
  if (cfg_.cookie.constantlyRotate && !unlocking_)
    return true;
  const Tween *ts[] = {&toolbarScale_, &toolbarOpacity_, &blurT_,        &zoomT_,
                       &clockOpacity_, &scrollX_,        &cursorX_,      &hourAngleDeg_,
                       &minuteAngleDeg_};
  for (auto *t : ts)
    if (t->running)
      return true;
  for (const auto &b : buttons_) {
    if (b.hover.running || b.press.running || b.toggled.running || b.ripple.active)
      return true;
  }
  for (const auto &s : slots_) {
    if (s.dying || s.opacity.running || s.scale.running || s.size.running || s.colorT.running)
      return true;
  }
  return false;
}

double Scene::nextDeadline() const {
  if (!started_ || unlocking_ || verifying_)
    return -1.0;
  if (liveCount() > 0 || targetAction_ != TargetAction::Unlock)
    return lastInput_ + cfg_.idleTimeoutSec;
  return -1.0;
}

float Scene::blurAmount() const {
  if (!cfg_.blurEnable)
    return 0.f;
  return std::clamp(cfg_.blurRadius / 100.f, 0.f, 1.f) * std::clamp(blurT_.val, 0.f, 1.f);
}

float Scene::scrimAlpha() const {
  return std::clamp(cfg_.veilOpacity, 0.f, 0.9f) * std::clamp(blurT_.val, 0.f, 1.f);
}

float Scene::zoom() const {
  float ez = std::clamp(cfg_.extraZoom, 1.f, 1.5f);
  return 1.f + (ez - 1.f) * std::clamp(zoomT_.val, 0.f, 1.f);
}

float Scene::clockAlpha() const { return std::clamp(clockOpacity_.val, 0.f, 1.f); }

float Scene::pillWidth() const { return std::max(200.f, float(liveCount()) * kCharSize); }

} // namespace llock
