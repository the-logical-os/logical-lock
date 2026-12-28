#include "scene.h"

#include <algorithm>
#include <cmath>

namespace llock {

namespace {
float clamp01(float t) { return std::isfinite(t) ? std::clamp(t, 0.f, 1.f) : 0.f; }
float easeOutCubic(float t) {
  float p = clamp01(t);
  float inv = 1.f - p;
  return 1.f - inv * inv * inv;
}
float smooth01(float t) {
  float p = clamp01(t);
  return p * p * (3.f - 2.f * p);
}
} // namespace

void PasswordCharSlot::advance(float dt) {
  if (!std::isfinite(dt) || dt <= 0.f)
    return;
  float step = std::min(dt, 0.05f);
  age += step;
  opacity.advance(step);
  colorT.advance(step);
  death.advance(step);
}

float PasswordCharSlot::scale() const {
  float t = std::isfinite(age) ? std::max(0.f, age) : 0.f;
  float s = 1.0f;
  if (t < kSpawnPeakSec) {
    s = kSpawnScale * easeOutCubic(t / kSpawnPeakSec);
  } else if (t < kHoldSec) {
    float p = (t - kSpawnPeakSec) / (kHoldSec - kSpawnPeakSec);
    s = kSpawnScale + (kHoldScale - kSpawnScale) * smooth01(p);
  } else if (t < kMorphEndSec) {
    float p = (t - kHoldSec) / kMorphSec;
    float m = clamp01(evalCurve(CurveId::ExpressiveEffects, p));
    s = kHoldScale + (1.f - kHoldScale) * m;
  }
  float die = clamp01(death.val);
  return std::max(0.f, s * (1.f - die));
}

float PasswordCharSlot::morph() const {
  float t = std::isfinite(age) ? std::max(0.f, age) : 0.f;
  if (t <= kHoldSec)
    return 0.f;
  if (t >= kMorphEndSec)
    return 1.f;
  float p = (t - kHoldSec) / kMorphSec;
  return clamp01(evalCurve(CurveId::ExpressiveEffects, p));
}

float PasswordCharSlot::rotationDeg() const {
  return startRotationDeg * (1.f - morph());
}

float PasswordCharSlot::rotationRad() const {
  return rotationDeg() * (3.14159265358979f / 180.f);
}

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
  pillSpring_.configure(motion::spatialDefault, true, profile_);
  pillSpring_.snap(kMinPillW);
  toolbarScaleSp_.configure(motion::spatialDefault, true, profile_);
  toolbarOffsetSp_.configure(motion::spatialDefault, true, profile_);
  clockScaleSp_.configure(motion::spatialDefault, true, profile_);
  clockOffsetSp_.configure(motion::spatialDefault, true, profile_);
  toolbarScaleSp_.snap(0.90f);
  toolbarOffsetSp_.snap(24.f);
  clockScaleSp_.snap(0.94f);
  clockOffsetSp_.snap(20.f);
  shake_.distance = kShakeDistance;
  toolbarOpacity_.snap(0.f);
  blurT_.snap(0.f);
  zoomT_.snap(0.f);
  clockOpacity_.snap(0.f);
  enterCrossfade_.snap(0.f);
  exitLift_.snap(0.f);
  exitScale_.snap(0.f);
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
  pillSpring_.configure(motion::spatialDefault, true, profile_);
  pillSpring_.target = pillTargetWidth();
  toolbarScaleSp_.configure(motion::spatialDefault, true, profile_);
  toolbarOffsetSp_.configure(motion::spatialDefault, true, profile_);
  clockScaleSp_.configure(motion::spatialDefault, true, profile_);
  clockOffsetSp_.configure(motion::spatialDefault, true, profile_);
  shake_.distance = kShakeDistance;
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
  pillSpring_.target = pillTargetWidth();
  syncToggleTweens();

  // Enter: one continuous ~300ms crossfade from a clean tonal scrim to the
  // (optionally blurred) wallpaper, with clock/controls gliding in on staggered springs.
  enterElapsed_ = 0.f;
  unlockElapsed_ = 0.f;
  clockEnterStarted_ = false;
  toolbarEnterStarted_ = false;
  clockOpacity_.snap(0.f);
  toolbarOpacity_.snap(0.f);
  toolbarScaleSp_.snap(0.90f);
  toolbarOffsetSp_.snap(24.f);
  clockScaleSp_.snap(0.94f);
  clockOffsetSp_.snap(20.f);
  enterCrossfade_.startFromTo(0.f, 1.f, kEnterDurationSec, CurveId::Linear);
  exitLift_.snap(0.f);
  exitScale_.snap(0.f);
  if (profile_.animateBlur && cfg_.blurEnable) {
    blurT_.startFromTo(0.f, 1.f, kEnterDurationSec, CurveId::ExpressiveEffects);
  } else {
    blurT_.snap(cfg_.blurEnable ? 1.f : 0.f);
  }
  // Extra zoom is a stable target while the entering wallpaper glides 1.03 -> 1.0.
  zoomT_.snap(cfg_.blurEnable ? 1.f : 0.f);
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

float Scene::pillTargetWidth() const {
  const float content = kPillPad * 2.f + float(liveCount()) * kCharSize;
  return std::clamp(content, kMinPillW, kMaxPillW);
}

void Scene::markDying(PasswordCharSlot &slot) {
  if (slot.dying)
    return;
  slot.dying = true;
  slot.opacity.animateTo(0.f, 0.120f, CurveId::EmphasizedAccel);
  slot.death.animateTo(1.f, 0.120f, CurveId::EmphasizedAccel);
}

void Scene::clearSlots(float duration) {
  (void)duration;
  for (auto &s : slots_)
    markDying(s);
}

void Scene::updateScrollAndCursor() {
  int n = liveCount();
  pillSpring_.target = pillTargetWidth();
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
  const int dir = (idx & 1) ? 1 : -1;
  s.startRotationDeg =
      profile_.morph ? float(dir) * (15.f + 2.5f * float(idx % 3)) : 0.f; // +-15..20 deg
  s.opacity.startFromTo(0.f, 1.f, 0.050f, CurveId::ExpressiveEffects);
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
      markDying(*it);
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
  clearSlots();
  nextIndex_ = 0;
  updateScrollAndCursor();
  shake_.distance = kShakeDistance;
  shake_.trigger();
  touch(now);
}

void Scene::collapse(double now) {
  if (unlocking_)
    return;
  overflow_ = 0;
  nextIndex_ = 0;
  collapsed_ = true;
  clearSlots();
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
  unlockElapsed_ = 0.f;
  // Fast crisp diffuse exit (~220ms): alpha dissolves with a gentle upward lift
  // and a restrained 1.0 -> 1.02 scale, while blur/scrim clear rapidly.
  blurT_.animateTo(0.f, 0.180f, CurveId::EmphasizedAccel);
  zoomT_.animateTo(0.f, 0.180f, CurveId::EmphasizedAccel);
  toolbarOpacity_.animateTo(0.f, kExitDurationSec, CurveId::EmphasizedAccel);
  toolbarScaleSp_.target = 1.f;
  toolbarOffsetSp_.target = 0.f;
  clockOpacity_.animateTo(0.f, kExitDurationSec, CurveId::EmphasizedAccel);
  clockScaleSp_.target = 1.f;
  clockOffsetSp_.target = 0.f;
  exitLift_.startFromTo(0.f, 1.f, kExitDurationSec, CurveId::ExpressiveEffects);
  exitScale_.startFromTo(0.f, 1.f, kExitDurationSec, CurveId::ExpressiveEffects);
}

void Scene::wake(double now) {
  if (!std::isfinite(now))
    return;
  if (!active())
    last_ = now;
}

void Scene::stepAll(float dt) {
  if (unlocking_)
    unlockElapsed_ += dt;

  // Staggered enter reveal: clock first, then toolbar controls.
  if (started_ && enterElapsed_ < 1.f) {
    enterElapsed_ += dt;
    if (!clockEnterStarted_ && enterElapsed_ >= kClockRevealDelaySec) {
      clockEnterStarted_ = true;
      clockScaleSp_.target = 1.f;
      clockOffsetSp_.target = 0.f;
      clockOpacity_.startFromTo(0.f, 1.f, 0.220f, CurveId::ExpressiveEffects);
    }
    if (!toolbarEnterStarted_ && enterElapsed_ >= kToolbarRevealDelaySec) {
      toolbarEnterStarted_ = true;
      toolbarScaleSp_.target = 1.f;
      toolbarOffsetSp_.target = 0.f;
      toolbarOpacity_.startFromTo(0.f, 1.f, 0.220f, CurveId::ExpressiveEffects);
    }
  }

  toolbarOpacity_.advance(dt);
  blurT_.advance(dt);
  zoomT_.advance(dt);
  clockOpacity_.advance(dt);
  enterCrossfade_.advance(dt);
  exitLift_.advance(dt);
  exitScale_.advance(dt);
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
  for (auto &s : slots_)
    s.advance(dt);
  float springRem = dt;
  while (springRem > 0.f) {
    float sub = std::min(springRem, kStep);
    pillSpring_.step(sub);
    toolbarScaleSp_.step(sub);
    toolbarOffsetSp_.step(sub);
    clockScaleSp_.step(sub);
    clockOffsetSp_.step(sub);
    springRem -= sub;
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
                                return s.dying && !s.opacity.running && s.opacity.val <= 0.005f &&
                                       !s.death.running;
                              }),
               slots_.end());
}

bool Scene::active() const {
  if (!started_)
    return false;
  if (unlocking_)
    return !unlockFinished();
  if (verifying_ || shake_.active() || layoutAnim_.active() || clockTimeAnim_.active() ||
      clockHourAnim_.active() || clockMinAnim_.active())
    return true;
  if (cfg_.cookie.constantlyRotate)
    return true;
  const Tween *ts[] = {&toolbarOpacity_, &blurT_,        &zoomT_,        &clockOpacity_,
                       &enterCrossfade_, &exitLift_,     &exitScale_,    &scrollX_,
                       &cursorX_,       &hourAngleDeg_,  &minuteAngleDeg_};
  for (auto *t : ts)
    if (t->running)
      return true;
  for (const auto &b : buttons_) {
    if (b.hover.running || b.press.running || b.toggled.running || b.ripple.active)
      return true;
  }
  if (!pillSpring_.settled(0.01f) || !toolbarScaleSp_.settled(0.001f) ||
      !toolbarOffsetSp_.settled(0.02f) || !clockScaleSp_.settled(0.001f) ||
      !clockOffsetSp_.settled(0.02f))
    return true;
  for (const auto &s : slots_) {
    if (s.dying || s.opacity.running || s.colorT.running || s.death.running ||
        s.age < PasswordCharSlot::kMorphEndSec)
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
  return std::clamp(blurT_.val, 0.f, 1.f);
}

float Scene::scrimAlpha() const {
  return std::clamp(cfg_.veilOpacity, 0.f, 0.9f) * std::clamp(blurT_.val, 0.f, 1.f);
}

float Scene::zoom() const {
  float ez = std::clamp(cfg_.extraZoom, 1.f, 1.5f);
  return 1.f + (ez - 1.f) * std::clamp(zoomT_.val, 0.f, 1.f);
}

float Scene::enterProgress() const {
  float t = clamp01(enterCrossfade_.val);
  return smooth01(t);
}

float Scene::wallpaperScale() const {
  return zoom() * (1.03f - 0.03f * enterProgress());
}

float Scene::clockAlpha() const { return std::clamp(clockOpacity_.val, 0.f, 1.f); }

float Scene::clockScale() const {
  float s = std::clamp(clockScaleSp_.x, 0.5f, 2.f);
  return s * (1.f + kExitScaleMax * clamp01(exitScale_.val));
}

float Scene::clockOffsetY() const {
  return clockOffsetSp_.x - kExitLiftPx * clamp01(exitLift_.val);
}

float Scene::toolbarScale() const {
  float s = std::clamp(toolbarScaleSp_.x, 0.5f, 2.f);
  return s * (1.f + kExitScaleMax * clamp01(exitScale_.val));
}

float Scene::toolbarOffsetY() const {
  return toolbarOffsetSp_.x - kExitLiftPx * clamp01(exitLift_.val);
}

float Scene::pillWidth() const {
  float w = std::isfinite(pillSpring_.x) ? pillSpring_.x : kMinPillW;
  return std::clamp(w, kMinPillW, kMaxPillW);
}

} // namespace llock
