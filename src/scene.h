// Pure animation & interaction state machine matching ii/ lockscreen QML 1:1.
// Zero GL or Wayland dependencies.
#pragma once
#include <string>
#include <vector>

#include "config.h"
#include "shapes.h"
#include "spring.h"

namespace llock {

enum class TargetAction { Unlock = 0, Poweroff = 1, Reboot = 2 };
enum class DockButton { Confirm = 0, Submit = Confirm, Sleep = 1, Poweroff = 2, Reboot = 3, Count = 4 };

struct RippleState {
  bool active = false;
  float x = 0.f; // normalized button-local offset [-1, 1]
  float y = 0.f;
  Tween radiusT;
  Tween opacity;
};

struct ButtonFeedback {
  Tween hover;
  Tween press;
  Tween toggled;
  RippleState ripple;
};

// Material 3 Expressive password dot (keyframes: pop -> hold shape -> morph/shrink to circle).
struct PasswordCharSlot {
  static constexpr float kSpawnPopSec = 0.080f;    // 0 -> 1.15 shape overshoot
  static constexpr float kSpawnSettleSec = 0.140f; // 1.15 -> 1.0 shape settle
  static constexpr float kHoldSec = 0.160f;        // clear hold at full shaped size
  static constexpr float kMorphStartSec = kSpawnSettleSec + kHoldSec; // 300ms
  static constexpr float kMorphSec = 0.220f;
  static constexpr float kMorphEndSec = kMorphStartSec + kMorphSec; // 520ms

  // Diameters in responsive unit space. Spawn stays visibly juicy, holds,
  // then smoothly SDF-morphs and shrinks into a compact Android resting dot.
  static constexpr float kRestDiameter = 8.f;      // 7.5-9u resting circle
  static constexpr float kShapeDiameter = 14.f;    // ~1.75x resting shaped dot
  static constexpr float kPopOvershoot = 1.15f;    // spring peak ~16.1u
  static constexpr float kShapeScale = kShapeDiameter / kRestDiameter;
  static constexpr float kPopScale = kShapeScale * kPopOvershoot;

  int index = 0;
  int pos = 0;   // stable horizontal slot position so rapid Backspace+type never jumps
  int shape = PwSquircle;
  float age = 0.f; // seconds since spawn (scaled by motion speed)
  float startRotationDeg = 0.f;
  Tween opacity; // 0 -> 1 (50ms expressiveEffects)
  Tween colorT;  // 0 (colPrimary) -> 1 (colOnLayer1) (1000ms expressiveEffects)
  Tween death;   // 0 -> 1 (120ms) when removed
  bool dying = false;

  void advance(float dt);
  float scale() const;
  float rotationDeg() const;
  float rotationRad() const;
  float morph() const;
};

// Matches StyledText.qml animateChange (150ms inSine out -> swap -> 150ms outSine in).
struct TextChangeAnim {
  std::string currentText;
  std::string pendingText;
  int phase = 0; // 0 = idle, 1 = fading out (-6px), 2 = fading in (+6px -> 0)
  float elapsed = 0.f;
  float offsetY = 0.f;
  float opacity = 1.f;

  void init(const std::string &t);
  void set(const std::string &next, bool animate);
  void advance(float dt);
  bool active() const { return phase != 0; }
};

class Scene {
public:
  static constexpr float kCharSize = 18.f;            // pitch: 8 dot + 10 gap (1.25x diameter)
  static constexpr float kShapeRestSize = PasswordCharSlot::kRestDiameter;
  static constexpr float kShapeSpawnSize = PasswordCharSlot::kShapeDiameter;
  static constexpr float kPillPad = 10.f;             // horizontal inset inside password pill
  static constexpr float kMinPillW = 150.f;           // fits placeholder text when empty
  static constexpr float kMaxPillW = 200.f;           // 180 inner content + 20 pad
  static constexpr float kPasswordBoxInnerW = 180.f;
  static constexpr float kShakeDistance = 39.f;        // 30px baseline scaled to larger dots
  static constexpr float kEnterDurationSec = 0.450f;      // total 450ms (420-480ms)
  static constexpr float kBlurRampDurationSec = 0.280f;   // Stage 1: blur & veil 0..280ms
  static constexpr float kClockEnterDelaySec = 0.120f;    // Stage 2: clock starts at 120ms
  static constexpr float kClockEnterDurationSec = 0.300f; // scale settles by 420ms
  static constexpr float kClockFadeDurationSec = 0.240f;  // opacity 0->1 over 120..360ms
  static constexpr float kToolbarEnterDelaySec = 0.135f;  // +15ms stagger after clock
  static constexpr float kToolbarEnterDurationSec = 0.315f;
  static constexpr float kToolbarFadeDurationSec = 0.240f;
  static constexpr float kNotifEnterDelaySec = 0.145f;    // +25ms stagger after clock
  static constexpr float kNotifEnterDurationSec = 0.305f;
  static constexpr float kNotifFadeDurationSec = 0.240f;
  static constexpr float kExitDurationSec = 0.200f;       // unlock exit 200ms (180-220ms)
  static constexpr double kUnlockDurationSec = 0.200;     // unlock when exit reaches 1.0
  static constexpr float kEnterClockScale = 1.07f;        // zoom-out settle 1.07 -> 1.00
  static constexpr float kEnterClockOffsetPx = 0.f;       // centered pivot, no layout jump
  static constexpr float kEnterToolbarOffsetPx = 32.f;    // slide up +32px -> 0px
  static constexpr float kEnterNotifOffsetPx = -28.f;     // slide down -28px -> 0px
  static constexpr float kExitClockScale = 1.04f;         // exit clock 1.00 -> 1.04
  static constexpr float kExitClockOffsetPx = 0.f;
  static constexpr float kExitToolbarOffsetPx = 28.f;     // bottom controls drift down
  static constexpr float kExitNotifOffsetPx = -24.f;      // notifications drift up
  static constexpr int kMaxVisible = 64;

  explicit Scene(const LockConfig &cfg);

  void applyConfig(const LockConfig &cfg);
  void start(double now);
  void typed(double now);
  void backspace(double now);
  void submit(double now);
  void cancelVerifying(double now);
  void authResult(bool ok, double now);
  void collapse(double now);
  void resetContext(double now);
  void beginUnlock(double now);
  void touch(double now);

  void setDigitalClockText(const std::string &timeText, const std::string &hourText,
                           const std::string &minText, const std::string &minuteKey = "");
  void setLayoutCode(const std::string &code);
  void setCtrlHeld(bool held);
  void setTargetAction(TargetAction action, double now);
  void toggleTargetAction(TargetAction action, double now);

  void setHover(DockButton b, bool on);
  void setPressed(DockButton b, bool on);
  void startRipple(DockButton b, float normX, float normY);
  void endRipple(DockButton b);
  void resetPointers();

  bool consumeCollapsed() {
    bool c = collapsed_;
    collapsed_ = false;
    return c;
  }

  void wake(double now);
  void advance(double now);
  bool active() const;
  bool unlocking() const { return unlocking_; }
  bool entering() const {
    return started_ && !unlocking_ && enterElapsed_ < kEnterDurationSec;
  }
  bool unlockFinished() const {
    return unlocking_ && unlockElapsed_ >= float(kUnlockDurationSec) - 1e-4f;
  }
  double nextDeadline() const;

  // ---- render state ----
  float blurAmount() const;
  float scrimAlpha() const;
  float zoom() const;
  float enterProgress() const;
  float enterElapsedSec() const { return enterElapsed_; }
  float exitProgress() const;
  float wallpaperMix() const; // 0 = captured live desktop, 1 = wallpaper
  float wallpaperAlpha() const { return 1.f; }
  float wallpaperScale() const;
  float toolbarScale() const;
  float toolbarOffsetY() const;
  float toolbarOpacity() const;
  float clockAlpha() const;
  float clockIn() const { return clockAlpha(); }
  float clockScale() const;
  float clockOffsetY() const;
  float notifAlpha() const;
  float notifOffsetY() const;
  float pillWidth() const;
  float groupStartX() const;
  float pillOpen() const { return liveCount() > 0 ? 1.f : 0.f; }
  float shakeX() const { return shake_.offset(); }
  float errorFlash() const { return unlockFailed_ ? 1.f : 0.f; }
  float glow() const { return liveCount() > 0 ? 1.f : 0.f; }

  bool unlockFailed() const { return unlockFailed_; }
  bool verifying() const { return verifying_; }
  bool ctrlHeld() const { return ctrlHeld_; }
  TargetAction targetAction() const { return targetAction_; }
  const TextChangeAnim &layoutAnim() const { return layoutAnim_; }
  const TextChangeAnim &clockTimeAnim() const { return clockTimeAnim_; }
  const TextChangeAnim &clockHourAnim() const { return clockHourAnim_; }
  const TextChangeAnim &clockMinAnim() const { return clockMinAnim_; }

  float hover(DockButton b) const { return buttons_[int(b)].hover.val; }
  float pressed(DockButton b) const { return buttons_[int(b)].press.val; }
  float toggled(DockButton b) const { return buttons_[int(b)].toggled.val; }
  const RippleState &ripple(DockButton b) const { return buttons_[int(b)].ripple; }

  const std::vector<PasswordCharSlot> &slots() const { return slots_; }
  int liveCount() const;
  const MotionProfile &profile() const { return profile_; }
  const LockConfig &config() const { return cfg_; }

private:
  float pillTargetWidth() const;
  float rowStartTarget() const;
  float enterTimeline() const;
  float exitTimeline() const;
  void markDying(PasswordCharSlot &slot);
  void clearSlots();
  void updateRowLayout();
  void syncToggleTweens();
  void stepAll(float dt);
  CurveId spatialCurve(CurveId c) const {
    return clampCurveForMotion(c, profile_.spatialOvershoot);
  }

  LockConfig cfg_;
  MotionProfile profile_;
  std::vector<PasswordCharSlot> slots_;

  Spring pillSpring_;
  Spring groupStartSp_;
  ErrorShake shake_;
  ButtonFeedback buttons_[int(DockButton::Count)];
  TextChangeAnim layoutAnim_;
  TextChangeAnim clockTimeAnim_;
  TextChangeAnim clockHourAnim_;
  TextChangeAnim clockMinAnim_;
  std::string lastMinuteKey_;

  bool started_ = false;
  bool unlocking_ = false;
  bool verifying_ = false;
  bool unlockFailed_ = false;
  bool ctrlHeld_ = false;
  bool collapsed_ = false;
  TargetAction targetAction_ = TargetAction::Unlock;

  double last_ = 0.0;
  double lastInput_ = 0.0;
  float unlockElapsed_ = 0.f;
  float enterElapsed_ = 0.f;
  float exitStartClockAlpha_ = 0.f;
  float exitStartToolbarAlpha_ = 0.f;
  float exitStartNotifAlpha_ = 0.f;
  float exitStartBlur_ = 0.f;
  float exitStartScrimAlpha_ = 0.f;
  float exitStartClockOffset_ = 0.f;
  float exitStartToolbarOffset_ = 0.f;
  float exitStartNotifOffset_ = 0.f;
  float exitStartClockScale_ = 1.f;
  float exitStartWallpaperMix_ = 1.f;
  int nextIndex_ = 0;
  int overflow_ = 0;
};

} // namespace llock
