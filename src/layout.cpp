#include "layout.h"

#include <algorithm>
#include <cmath>

namespace llock {

float responsiveUnit(float logicalHeight) {
  return std::clamp(logicalHeight / 1440.f, 0.68f, 1.25f);
}

DockHit DockLayout::hit(float x, float y) const {
  for (const auto &b : buttons) {
    // Circular / rounded hit areas match the drawn silhouette.
    float dx = x - b.box.cx(), dy = y - b.box.cy();
    float r = b.radius;
    if (r <= 0 || r >= std::min(b.box.w, b.box.h) * 0.5f) {
      if (b.box.contains(x, y))
        return b.id;
      continue;
    }
    float hx = std::max(std::fabs(dx) - (b.box.w * 0.5f - r), 0.f);
    float hy = std::max(std::fabs(dy) - (b.box.h * 0.5f - r), 0.f);
    if (hx * hx + hy * hy <= r * r)
      return b.id;
  }
  if (password.contains(x, y))
    return DockHit::Password;
  return DockHit::None;
}

DockLayout makeDockLayout(const DockMetrics &m, const LockConfig &cfg,
                          float shakeX) {
  DockLayout L;
  const float u = m.u;
  const float pad = 7.f * u;
  const float hh = 21.f * u;
  const float gap = 7.f * u;
  const float dockHh = hh + pad;
  const float dockCy = m.H * 0.895f;

  const float userW = std::max(76.f * u, m.userTextW + 30.f * u);
  const float langW = std::max(42.f * u, m.langTextW + 22.f * u);
  const float passW = std::max(230.f * u, m.pillW * u + 36.f * u);
  const float btnW = hh * 2.f;

  const float powBtn = 30.f * u;
  const float powGap = 4.f * u;
  const float powPad = 5.f * u;
  const float powW = powBtn * 3.f + powGap * 2.f + powPad * 2.f;

  float innerTotal = userW + gap + langW + gap + passW + gap + btnW;
  if (cfg.showPower)
    innerTotal += gap + powW;
  const float dockHw = innerTotal * 0.5f + pad;
  const float dockCx = m.W * 0.5f + shakeX;

  L.dock = {dockCx - dockHw, dockCy - dockHh, dockHw * 2.f, dockHh * 2.f};

  float x = dockCx - innerTotal * 0.5f;
  x += userW + gap; // user chip
  x += langW + gap; // layout chip
  L.password = {x, dockCy - hh, passW, hh * 2.f};
  x += passW + gap;

  L.buttons.push_back({DockHit::Submit, {x, dockCy - hh, btnW, btnW}, hh});
  x += btnW + gap;

  if (cfg.showPower) {
    float px = x + powPad;
    const float r = powBtn * 0.5f;
    L.buttons.push_back(
        {DockHit::Sleep, {px, dockCy - r, powBtn, powBtn}, r});
    px += powBtn + powGap;
    L.buttons.push_back(
        {DockHit::Reboot, {px, dockCy - r, powBtn, powBtn}, r});
    px += powBtn + powGap;
    L.buttons.push_back(
        {DockHit::Poweroff, {px, dockCy - r, powBtn, powBtn}, r});
  }
  return L;
}

} // namespace llock
