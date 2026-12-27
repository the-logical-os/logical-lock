// Shared logical-pixel layout for rendering and Wayland pointer hit testing.
#pragma once
#include <vector>

#include "config.h"

namespace llock {

struct Box {
  float x = 0, y = 0, w = 0, h = 0;
  float cx() const { return x + w * 0.5f; }
  float cy() const { return y + h * 0.5f; }
  bool contains(float px, float py) const {
    return px >= x && px < x + w && py >= y && py < y + h;
  }
};

enum class DockHit { None, Password, Submit, Sleep, Reboot, Poweroff };

struct DockButtonBox {
  DockHit id = DockHit::None;
  Box box;
  float radius = 0;
};

struct DockLayout {
  Box dock;
  Box password;
  std::vector<DockButtonBox> buttons;
  DockHit hit(float x, float y) const;
};

struct DockMetrics {
  float W = 0;       // logical output width
  float H = 0;       // logical output height
  float u = 1;       // responsive unit
  float userTextW = 0; // logical width of the username label
  float langTextW = 0; // logical width of the layout label
  float pillW = 0;     // logical width of the password shape row
};

float responsiveUnit(float logicalHeight);
DockLayout makeDockLayout(const DockMetrics &m, const LockConfig &cfg,
                          float shakeX);

} // namespace llock
