// Shared logical-pixel layout for rendering and Wayland pointer hit testing.
// Matches ii/modules/ii/lock/LockSurface.qml, Toolbar.qml, and ClockWidget.qml.
#pragma once
#include <vector>

#include "config.h"

namespace llock {

struct Box {
  float x = 0, y = 0, w = 0, h = 0;
  float cx() const { return x + w * 0.5f; }
  float cy() const { return y + h * 0.5f; }
  bool valid() const { return w > 0.f && h > 0.f; }
  bool contains(float px, float py) const {
    return w > 0.f && h > 0.f && px >= x && px < x + w && py >= y && py < y + h;
  }
};

enum class DockHit { None, Password, Confirm, Submit = Confirm, Sleep, Poweroff, Reboot };

struct DockButtonBox {
  DockHit id = DockHit::None;
  Box box;
  float radius = 0;
};

struct ClockLayout {
  Box clockBox;
  Box quoteBox;
  Box statusRowBox;
};

struct LockLayout {
  float u = 1.f;
  float uBar = 1.f;
  float maxUserTextW = 200.f;
  Box leftIsland;
  Box mainIsland;
  Box rightIsland;
  Box fingerprint;
  Box passwordBox;
  Box confirmBtn;
  Box userPair;
  Box layoutPair;
  Box batteryPair;
  Box sleepBtn;
  Box powerBtn;
  Box rebootBtn;
  ClockLayout clock;
  std::vector<DockButtonBox> buttons;

  DockHit hit(float x, float y) const;
};

struct LockMetrics {
  float W = 0;          // logical (or device-scaled) output width
  float H = 0;          // logical (or device-scaled) output height
  float scale = 1.f;    // device pixels per logical pixel (1.0 when working in logical px)
  float userTextW = 0;
  float langTextW = 0;
  float capsTextW = 0;  // >0 when Caps Lock badge is active
  float batteryTextW = 0;
  bool batteryAvailable = false;
  bool fingerprintsConfigured = false;
  // Clock content sizes in working units (0 = derive default from clock style)
  float clockW = 0;
  float clockH = 0;
  float quoteW = 0;
  float quoteH = 0;
  float statusRowW = 0;
  float statusRowH = 0;
};

// Reference 1920x1080 -> 1.0, safely clamped for 640x480 .. 5120x1440 & portrait.
float responsiveUnit(float logicalW, float logicalH);
float responsiveUnit(float logicalHeight);

LockLayout makeLockLayout(const LockMetrics &m, const LockConfig &cfg, float shakeX = 0.f);

// Transitional shim for legacy single-bar renderer until Step 10/11 migration.
struct DockLayout {
  Box dock;
  Box password;
  std::vector<DockButtonBox> buttons;
  DockHit hit(float x, float y) const;
};

struct DockMetrics {
  float W = 0, H = 0, u = 1.f, userTextW = 0, langTextW = 0, pillW = 0;
};

DockLayout makeDockLayout(const DockMetrics &m, const LockConfig &cfg, float shakeX);

} // namespace llock
