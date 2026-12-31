// Pure parallel handoff state machine coordinating TOP pre-lock/post-unlock
// scatter curtains with ext-session-lock-v1. Zero Wayland or GL dependencies.
#pragma once

namespace llock {

enum class LockPhase {
  Idle,
  PreLockTop,
  HandoffToSessionLock,
  SessionLocked,
  PostUnlockPrepare,
  PostUnlockTop,
  UnlockingDirect,
  Done,
};

class LockHandoffState {
public:
  static constexpr double kPreLockHandoffSec = 0.220;
  static constexpr double kLockHandoffSafetySec = 0.500;
  static constexpr double kUnlockPrepareTimeoutSec = 0.080;

  LockPhase enter(double now, bool panelsAccepted, bool hasLayerShell,
                  bool hasOutputs) {
    handoffSafetyDeadline_ = -1.0;
    unlockPrepareDeadline_ = -1.0;
    if (panelsAccepted && hasLayerShell && hasOutputs) {
      phase_ = LockPhase::PreLockTop;
      preLockStartedAt_ = now;
      preLockDeadline_ = now + kPreLockHandoffSec;
    } else {
      phase_ = LockPhase::SessionLocked;
      preLockStartedAt_ = -1.0;
      preLockDeadline_ = -1.0;
    }
    return phase_;
  }

  bool shouldBeginSessionLockHandoff(double now) const {
    return phase_ == LockPhase::PreLockTop && preLockDeadline_ >= 0.0 &&
           now >= preLockDeadline_;
  }

  void beginSessionLockHandoff(double now) {
    if (phase_ != LockPhase::PreLockTop)
      return;
    phase_ = LockPhase::HandoffToSessionLock;
    preLockDeadline_ = -1.0;
    handoffSafetyDeadline_ = now + kLockHandoffSafetySec;
  }

  void onPreLockError(double now) {
    if (phase_ == LockPhase::PreLockTop)
      beginSessionLockHandoff(now);
  }

  bool shouldForceCompleteLockHandoff(double now) const {
    return phase_ == LockPhase::HandoffToSessionLock &&
           handoffSafetyDeadline_ >= 0.0 && now >= handoffSafetyDeadline_;
  }

  void onAllLockSurfacesCommitted() {
    if (phase_ != LockPhase::HandoffToSessionLock)
      return;
    phase_ = LockPhase::SessionLocked;
    handoffSafetyDeadline_ = -1.0;
  }

  LockPhase onAuthVerified(double now, bool panelsAccepted, bool hasLayerShell,
                           bool hasOutputs, bool hasSessionLock) {
    if (phase_ == LockPhase::PreLockTop && !hasSessionLock) {
      phase_ = LockPhase::PostUnlockTop;
      preLockDeadline_ = -1.0;
      handoffSafetyDeadline_ = -1.0;
      unlockPrepareDeadline_ = -1.0;
    } else if (panelsAccepted && hasLayerShell && hasOutputs &&
               hasSessionLock) {
      phase_ = LockPhase::PostUnlockPrepare;
      preLockDeadline_ = -1.0;
      handoffSafetyDeadline_ = -1.0;
      unlockPrepareDeadline_ = now + kUnlockPrepareTimeoutSec;
    } else {
      phase_ = LockPhase::UnlockingDirect;
      preLockDeadline_ = -1.0;
      handoffSafetyDeadline_ = -1.0;
      unlockPrepareDeadline_ = -1.0;
    }
    return phase_;
  }

  bool shouldFallbackUnlockPrepare(double now) const {
    return phase_ == LockPhase::PostUnlockPrepare &&
           unlockPrepareDeadline_ >= 0.0 && now >= unlockPrepareDeadline_;
  }

  void fallbackUnlockPrepareToDirect() {
    if (phase_ != LockPhase::PostUnlockPrepare)
      return;
    phase_ = LockPhase::UnlockingDirect;
    unlockPrepareDeadline_ = -1.0;
  }

  void onPostUnlockTopActivated() {
    if (phase_ != LockPhase::PostUnlockPrepare)
      return;
    phase_ = LockPhase::PostUnlockTop;
    unlockPrepareDeadline_ = -1.0;
  }

  void onExitCompleted() {
    phase_ = LockPhase::Done;
    preLockDeadline_ = -1.0;
    handoffSafetyDeadline_ = -1.0;
    unlockPrepareDeadline_ = -1.0;
  }

  double nextDeadline() const {
    switch (phase_) {
    case LockPhase::PreLockTop:
      return preLockDeadline_;
    case LockPhase::HandoffToSessionLock:
      return handoffSafetyDeadline_;
    case LockPhase::PostUnlockPrepare:
      return unlockPrepareDeadline_;
    default:
      return -1.0;
    }
  }

  LockPhase phase() const { return phase_; }
  double preLockStartedAt() const { return preLockStartedAt_; }

private:
  LockPhase phase_ = LockPhase::Idle;
  double preLockStartedAt_ = -1.0;
  double preLockDeadline_ = -1.0;
  double handoffSafetyDeadline_ = -1.0;
  double unlockPrepareDeadline_ = -1.0;
};

} // namespace llock
