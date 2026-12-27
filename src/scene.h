// Pure animation / interaction state machine for the lock screen (no GL, no Wayland).
#pragma once
#include <vector>

#include "config.h"
#include "shapes.h"
#include "spring.h"

namespace llock {

enum class DockButton { Submit = 0, Sleep, Reboot, Poweroff, Count };

struct ButtonFeedback {
  Spring hover;
  Spring press;
};

struct CharSlot {
  Spring pop;     // scale 0..1 (overshoots)
  Spring morph;   // 0 = pop silhouette, 1 = settled silhouette
  Spring rot;     // radians
  Spring x;       // horizontal offset from pill centre (px)
  Spring err;     // error pulse 0..1
  int index = 0;
  int popShape = ShapeBurst;
  int settleShape = ShapeCircle;
  bool dying = false;
  double dieAt = -1; // scheduled shrink-out time (seconds), <0 = none
};

class Scene {
public:
  // Layout constants shared with the renderer (logical px).
  static constexpr float kPillHeight = 68.f;
  static constexpr float kPillPad = 30.f;
  static constexpr float kShapeSize = 26.f;
  static constexpr float kShapeStep = 38.f;
  static constexpr float kPillMaxWidth = 560.f;
  static constexpr int kMaxVisible = 32; // renderer instance limit

  explicit Scene(const LockConfig &cfg);

  void start(double now);
  void typed(double now);
  void backspace(double now);
  void submit(double now);
  void authResult(bool ok, double now);
  void collapse(double now);
  void beginUnlock(double now);
  void touch(double now) { lastInput_ = now; }
  void setHover(DockButton b, bool on);
  void setPressed(DockButton b, bool on);
  void resetPointers();
  float hover(DockButton b) const { return buttons_[int(b)].hover.x; }
  float pressed(DockButton b) const { return buttons_[int(b)].press.x; }
  bool consumeCollapsed() {
    bool c = collapsed_;
    collapsed_ = false;
    return c;
  }

  void wake(double now); // call before advance() when frames were idle
  void advance(double now);
  bool active() const;
  bool unlocking() const { return unlocking_; }
  bool unlockFinished() const { return unlocking_ && unlockT_.x > 0.985f; }
  // Absolute time (seconds, CLOCK_MONOTONIC) of the next timed event, or <0.
  double nextDeadline() const;

  // ---- render state ----
  float blurAmount() const;
  float scrimAlpha() const;
  float zoom() const;
  float clockAlpha() const;
  float clockIn() const { return clockIn_.x; }
  float clockScale() const;
  float clockOffsetY() const; // px
  float statusAlpha() const { return clockAlpha(); }
  float pillOpen() const { return pillOpen_.x; }
  float pillWidth() const { return pillWidth_.x; }
  float pillAlpha() const;
  float shakeX() const { return shake_.x; }
  float errorFlash() const { return flash_.x; }
  float glow() const { return glow_.x; }
  bool verifying() const { return verifying_; }
  float wavePhase() const { return wave_; }
  const std::vector<CharSlot> &slots() const { return slots_; }
  int liveCount() const;
  const MotionProfile &profile() const { return profile_; }

private:
  void stepAll(float dt);
  void relayout();
  void killAllSlots(double now, double delay);

  LockConfig cfg_;
  MotionProfile profile_;
  std::vector<CharSlot> slots_;

  Spring lockT_, clockIn_, clockA_, pillOpen_, pillWidth_, shake_, flash_, glow_, unlockT_;
  ButtonFeedback buttons_[int(DockButton::Count)];
  bool unlocking_ = false, verifying_ = false, started_ = false;
  double last_ = 0, acc_ = 0, lastInput_ = 0;
  double clockStartAt_ = -1, closeAt_ = -1;
  float wave_ = 0;
  int nextIndex_ = 0;
  int overflow_ = 0;
  bool collapsed_ = false;
};

} // namespace llock
