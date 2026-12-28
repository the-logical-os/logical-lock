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

// Matches ii/modules/ii/lock/PasswordChars.qml per-character animations.
struct PasswordCharSlot {
  int index = 0;
  int pos = 0;   // stable horizontal slot position so rapid Backspace+type never jumps
  int shape = PwClover4Leaf;
  Tween opacity; // 0 -> 1 (50ms expressiveEffects)
  Tween scale;   // 0.5 -> 1.0 (200ms expressiveFastSpatial)
  Tween size;    // 0 -> 18.0 (250ms expressiveFastSpatial)
  Tween colorT;  // 0 (colPrimary) -> 1 (colOnLayer1) (1000ms expressiveEffects)
  bool dying = false;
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
  static constexpr float kCharSize = 20.f;        // PasswordChars.qml charSize
  static constexpr float kShapeTargetSize = 18.f; // PasswordChars.qml implicitSize target
  static constexpr float kPasswordBoxInnerW = 180.f;
  static constexpr int kMaxVisible = 64;

  explicit Scene(const LockConfig &cfg);

  void applyConfig(const LockConfig &cfg);
  void start(double now);
  void typed(double now);
  void backspace(double now);
  void submit(double now);
  void authResult(bool ok, double now);
  void collapse(double now);
  void resetContext(double now);
  void beginUnlock(double now);
  void touch(double now);

  void setClockTime(int hour, int minute);
  void setDigitalClockText(const std::string &timeText, const std::string &hourText,
                           const std::string &minText);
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
  bool unlockFinished() const { return unlocking_ && blurT_.val < 0.02f && toolbarOpacity_.val < 0.02f; }
  double nextDeadline() const;

  // ---- render state ----
  float blurAmount() const;
  float scrimAlpha() const;
  float zoom() const;
  float toolbarScale() const { return toolbarScale_.val; }
  float toolbarOpacity() const { return toolbarOpacity_.val; }
  float clockAlpha() const;
  float clockIn() const { return clockOpacity_.val; }
  float clockScale() const { return 1.f; }
  float clockOffsetY() const { return 0.f; }
  float pillWidth() const;
  float pillOpen() const { return liveCount() > 0 ? 1.f : 0.f; }
  float scrollX() const { return scrollX_.val; }
  float cursorX() const { return cursorX_.val; }
  float shakeX() const { return shake_.offset(); }
  float errorFlash() const { return unlockFailed_ ? 1.f : 0.f; }
  float glow() const { return liveCount() > 0 ? 1.f : 0.f; }
  float hourAngleDeg() const { return hourAngleDeg_.val; }
  float minuteAngleDeg() const { return minuteAngleDeg_.val; }
  float cookieRotationDeg() const { return cookieRotationDeg_; }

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
  void updateScrollAndCursor();
  void syncToggleTweens();
  void stepAll(float dt);
  CurveId spatialCurve(CurveId c) const {
    return clampCurveForMotion(c, profile_.spatialOvershoot);
  }

  LockConfig cfg_;
  MotionProfile profile_;
  std::vector<PasswordCharSlot> slots_;

  Tween toolbarScale_;
  Tween toolbarOpacity_;
  Tween blurT_;
  Tween zoomT_;
  Tween clockOpacity_;
  Tween scrollX_;
  Tween cursorX_;
  Tween hourAngleDeg_;
  Tween minuteAngleDeg_;
  ErrorShake shake_;
  ButtonFeedback buttons_[int(DockButton::Count)];
  TextChangeAnim layoutAnim_;
  TextChangeAnim clockTimeAnim_;
  TextChangeAnim clockHourAnim_;
  TextChangeAnim clockMinAnim_;

  float cookieRotationDeg_ = 0.f;
  bool clockInit_ = false;
  bool started_ = false;
  bool unlocking_ = false;
  bool verifying_ = false;
  bool unlockFailed_ = false;
  bool ctrlHeld_ = false;
  bool collapsed_ = false;
  TargetAction targetAction_ = TargetAction::Unlock;

  double last_ = 0.0;
  double lastInput_ = 0.0;
  int nextIndex_ = 0;
  int overflow_ = 0;
};

} // namespace llock
