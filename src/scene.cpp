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
  float s = 1.f;
  if (t < kSpawnPopSec) {
    s = kPopScale * easeOutCubic(t / kSpawnPopSec);
  } else if (t < kSpawnSettleSec) {
    float p = (t - kSpawnPopSec) / (kSpawnSettleSec - kSpawnPopSec);
    s = kPopScale + (kShapeScale - kPopScale) * smooth01(p);
  } else if (t < kMorphStartSec) {
    s = kShapeScale;
  } else if (t < kMorphEndSec) {
    float p = (t - kMorphStartSec) / kMorphSec;
    float m = clamp01(evalCurve(CurveId::ExpressiveEffects, p));
    s = kShapeScale + (1.f - kShapeScale) * m;
  }
  float die = clamp01(death.val);
  return std::max(0.f, s * (1.f - die));
}

float PasswordCharSlot::morph() const {
  float t = std::isfinite(age) ? std::max(0.f, age) : 0.f;
  if (t <= kMorphStartSec)
    return 0.f;
  if (t >= kMorphEndSec)
    return 1.f;
  float p = (t - kMorphStartSec) / kMorphSec;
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
  groupStartSp_.configure(motion::spatialDefault, true, profile_);
  groupStartSp_.snap(rowStartTarget());
  toolbarOffsetSp_.configure(motion::spatialDefault, true, profile_);
  clockOffsetSp_.configure(motion::spatialDefault, true, profile_);
  toolbarOffsetSp_.snap(kEnterOffsetPx);
  clockOffsetSp_.snap(kEnterOffsetPx);
  shake_.distance = kShakeDistance;
  toolbarOpacity_.snap(0.f);
  blurT_.snap(0.f);
  scrimT_.snap(0.f);
  clockOpacity_.snap(0.f);
  exitDrift_.snap(0.f);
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
  groupStartSp_.configure(motion::spatialDefault, true, profile_);
  groupStartSp_.target = rowStartTarget();
  toolbarOffsetSp_.configure(motion::spatialDefault, true, profile_);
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
  groupStartSp_.target = rowStartTarget();
  syncToggleTweens();

  // Enter: frame 0 shows the sharp wallpaper at scale 1.0 (blur/scrim 0).
  // Over ~350ms blur and scrim ramp continuously while clock/controls fade
  // in and glide upward from +18u on spatial springs.
  enterElapsed_ = 0.f;
  unlockElapsed_ = 0.f;
  clockOpacity_.snap(0.f);
  toolbarOpacity_.snap(0.f);
  clockOpacity_.startFromTo(0.f, 1.f, kEnterDurationSec, CurveId::ExpressiveEffects);
  toolbarOpacity_.startFromTo(0.f, 1.f, kEnterDurationSec, CurveId::ExpressiveEffects);
  toolbarOffsetSp_.configure(motion::spatialDefault, true, profile_);
  clockOffsetSp_.configure(motion::spatialDefault, true, profile_);
  toolbarOffsetSp_.snap(kEnterOffsetPx);
  toolbarOffsetSp_.target = 0.f;
  clockOffsetSp_.snap(kEnterOffsetPx);
  clockOffsetSp_.target = 0.f;
  blurT_.snap(0.f);
  if (cfg_.blurEnable)
    blurT_.startFromTo(0.f, 1.f, kEnterDurationSec, CurveId::Linear);
  scrimT_.startFromTo(0.f, 1.f, kEnterDurationSec, CurveId::Linear);
  exitDrift_.snap(0.f);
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

float Scene::rowStartTarget() const {
  // Center the row in the slot; once it outgrows the 180u inner window,
  // keep the newest dot pinned at the right edge with a smooth scroll.
  const float count = float(std::max(1, liveCount()));
  const float content = count * kCharSize;
  const float pillW = pillTargetWidth();
  if (content <= kPasswordBoxInnerW)
    return (pillW - content) * 0.5f;
  return (pillW + kPasswordBoxInnerW) * 0.5f - content;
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

void Scene::updateRowLayout() {
  pillSpring_.target = pillTargetWidth();
  groupStartSp_.target = rowStartTarget();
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
  s.startRotationDeg = profile_.morph ? float(dir) * 18.f : 0.f; // gentle +-18 deg twist
  s.opacity.startFromTo(0.f, 1.f, 0.050f, CurveId::ExpressiveEffects);
  s.colorT.startFromTo(0.f, 1.f, 1.000f, CurveId::ExpressiveEffects);
  slots_.push_back(s);
  updateRowLayout();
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
  updateRowLayout();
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
  updateRowLayout();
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
  updateRowLayout();
  touch(now);
}

void Scene::resetContext(double now) {
  targetAction_ = TargetAction::Unlock;
  syncToggleTweens();
  collapse(now);
}

void Scene::beginUnlock(double now) {
  touch(now);
  if (std::isfinite(now))
    last_ = now;
  unlocking_ = true;
  verifying_ = false;
  unlockElapsed_ = 0.f;
  // Smooth exit (~300ms): blur melts to sharp, scrim clears, and clock/pill
  // fade out with a gentle ~10u upward drift. Wallpaper stays locked at 1.0.
  blurT_.animateTo(0.f, kExitDurationSec, CurveId::Linear);
  scrimT_.animateTo(0.f, kExitDurationSec, CurveId::Linear);
  toolbarOpacity_.animateTo(0.f, kExitDurationSec, CurveId::ExpressiveEffects);
  clockOpacity_.animateTo(0.f, kExitDurationSec, CurveId::ExpressiveEffects);
  toolbarOffsetSp_.target = 0.f;
  clockOffsetSp_.target = 0.f;
  exitDrift_.startFromTo(0.f, 1.f, kExitDurationSec, CurveId::ExpressiveEffects);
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
  if (started_ && !unlocking_ && enterElapsed_ < kEnterDurationSec)
    enterElapsed_ = std::min(kEnterDurationSec, enterElapsed_ + dt);

  toolbarOpacity_.advance(dt);
  blurT_.advance(dt);
  scrimT_.advance(dt);
  clockOpacity_.advance(dt);
  exitDrift_.advance(dt);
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
    groupStartSp_.step(sub);
    toolbarOffsetSp_.step(sub);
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
  if (entering() || verifying_ || shake_.active() || layoutAnim_.active() ||
      clockTimeAnim_.active() || clockHourAnim_.active() || clockMinAnim_.active())
    return true;
  if (cfg_.cookie.constantlyRotate)
    return true;
  const Tween *ts[] = {&toolbarOpacity_, &blurT_,       &scrimT_,       &clockOpacity_,
                       &exitDrift_,     &hourAngleDeg_, &minuteAngleDeg_};
  for (auto *t : ts)
    if (t->running)
      return true;
  for (const auto &b : buttons_) {
    if (b.hover.running || b.press.running || b.toggled.running || b.ripple.active)
      return true;
  }
  if (!pillSpring_.settled(0.01f) || !groupStartSp_.settled(0.02f) ||
      !toolbarOffsetSp_.settled(0.02f) || !clockOffsetSp_.settled(0.02f))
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
  return std::clamp(cfg_.veilOpacity, 0.f, 0.9f) * clamp01(scrimT_.val);
}

float Scene::zoom() const {
  // Wallpaper stays 1:1 during enter and exit so it lines up with the desktop.
  return 1.f;
}

float Scene::enterProgress() const {
  if (kEnterDurationSec <= 0.f)
    return 1.f;
  return clamp01(enterElapsed_ / kEnterDurationSec);
}

float Scene::wallpaperScale() const { return 1.f; }

float Scene::clockAlpha() const { return std::clamp(clockOpacity_.val, 0.f, 1.f); }

float Scene::clockScale() const { return 1.f; }

float Scene::clockOffsetY() const {
  return clockOffsetSp_.x - kExitLiftPx * clamp01(exitDrift_.val);
}

float Scene::toolbarScale() const { return 1.f; }

float Scene::toolbarOffsetY() const {
  return toolbarOffsetSp_.x - kExitLiftPx * clamp01(exitDrift_.val);
}

float Scene::pillWidth() const {
  float w = std::isfinite(pillSpring_.x) ? pillSpring_.x : kMinPillW;
  return std::clamp(w, kMinPillW, kMaxPillW);
}

float Scene::groupStartX() const {
  float x = std::isfinite(groupStartSp_.x) ? groupStartSp_.x : rowStartTarget();
  return x;
}

} // namespace llock
