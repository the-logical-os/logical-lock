#include "layout.h"

#include <algorithm>
#include <cmath>

namespace llock {

namespace {
bool hitRoundedBox(const Box &b, float radius, float px, float py) {
  if (!b.valid() || !std::isfinite(px) || !std::isfinite(py))
    return false;
  float hw = b.w * 0.5f;
  float hh = b.h * 0.5f;
  float r = std::clamp(std::isfinite(radius) ? radius : 0.f, 0.f, std::min(hw, hh));
  float dx = std::fabs(px - b.cx());
  float dy = std::fabs(py - b.cy());
  if (r <= 0.f)
    return b.contains(px, py);
  float hx = std::max(dx - (hw - r), 0.f);
  float hy = std::max(dy - (hh - r), 0.f);
  return hx * hx + hy * hy <= r * r + 1e-4f;
}

float safePos(float v) { return (std::isfinite(v) && v > 0.f) ? v : 0.f; }
} // namespace

float responsiveUnit(float logicalW, float logicalH) {
  if (!std::isfinite(logicalW) || !std::isfinite(logicalH) || logicalW <= 0.f || logicalH <= 0.f)
    return 1.f;
  return std::clamp(std::min(logicalH / 1080.f, logicalW / 960.f), 0.55f, 1.35f);
}

float responsiveUnit(float logicalHeight) {
  if (!std::isfinite(logicalHeight) || logicalHeight <= 0.f)
    return 1.f;
  return responsiveUnit(logicalHeight * (16.f / 9.f), logicalHeight);
}

DockHit LockLayout::hit(float x, float y) const {
  if (!std::isfinite(x) || !std::isfinite(y))
    return DockHit::None;
  for (const auto &b : buttons) {
    if (hitRoundedBox(b.box, b.radius, x, y))
      return b.id;
  }
  if (hitRoundedBox(passwordBox, passwordBox.h * 0.5f, x, y))
    return DockHit::Password;
  return DockHit::None;
}

LockLayout makeLockLayout(const LockMetrics &m, const LockConfig &cfg, float shakeX) {
  LockLayout L;
  if (!std::isfinite(m.W) || !std::isfinite(m.H) || m.W <= 0.f || m.H <= 0.f)
    return L;
  const float devScale = (std::isfinite(m.scale) && m.scale > 0.f) ? m.scale : 1.f;
  const float logW = m.W / devScale;
  const float logH = m.H / devScale;
  const float u = responsiveUnit(logW, logH) * devScale;
  L.u = u;

  const float safeShake = std::isfinite(shakeX) ? std::clamp(shakeX, -100.f * u, 100.f * u) : 0.f;

  // Base toolbar metrics from Toolbar.qml & LockSurface.qml (unscaled multiples of uBar).
  const float barPad = 8.f;
  const float barSp = 4.f;
  const float barH = 56.f;
  const float innerH = 40.f;
  const float bottomMargin = 20.f;
  const float islandGap = 10.f;
  const float iconSz = 22.f;

  const float userTextW = safePos(m.userTextW);
  const float langTextW = safePos(m.langTextW);
  const float capsTextW = safePos(m.capsTextW);
  const float batTextW = safePos(m.batteryTextW);

  const float fpFixed = m.fingerprintsConfigured ? (10.f + 23.f + 6.f + barSp) : 0.f;
  const float mainFixed = barPad * 2.f + fpFixed + 200.f + barSp + innerH;

  const float userFixed = 8.f + 10.f + iconSz + 4.f + 10.f;
  const float langFixed = iconSz + 8.f + 8.f + (capsTextW > 0.f ? 6.f : 0.f);
  const float leftFixedNoUser = barPad * 2.f + userFixed + barSp + langFixed;

  const bool hasBattery = m.batteryAvailable;
  const bool hasPower = cfg.showPower;
  const bool hasRight = hasBattery || hasPower;
  const float rightFixed =
      hasRight ? (barPad * 2.f + (hasBattery ? (10.f + iconSz + 4.f + 10.f) : 0.f) +
                  (hasBattery && hasPower ? barSp : 0.f) +
                  (hasPower ? (innerH * 3.f + barSp * 2.f) : 0.f))
               : 0.f;

  // Cap username width first so long usernames ellipsize instead of shrinking the whole bar.
  const float edgePad = 8.f * u;
  const float maxHalf = std::max(1.f, m.W * 0.5f - edgePad);
  const float availLeftUser = maxHalf - (mainFixed * 0.5f + islandGap + leftFixedNoUser) * u;
  const float maxUser = std::max(28.f * u, availLeftUser - langTextW - capsTextW);
  const float effUserW = std::min(userTextW, maxUser);
  L.maxUserTextW = maxUser;

  float uBar = u;
  auto calcHalfSpan = [&](float ub) {
    float mw = mainFixed * ub;
    float lw = leftFixedNoUser * ub + effUserW + langTextW + capsTextW;
    float rw = hasRight ? (rightFixed * ub + (hasBattery ? batTextW : 0.f)) : 0.f;
    float leftSide = mw * 0.5f + islandGap * ub + lw;
    float rightSide = hasRight ? (mw * 0.5f + islandGap * ub + rw) : (mw * 0.5f);
    return std::max(leftSide, rightSide);
  };

  float halfSpan = calcHalfSpan(uBar);
  if (halfSpan > maxHalf && halfSpan > 1e-4f) {
    // Shrink toolbar scale proportionally so all three islands fit cleanly inside [edgePad, W-edgePad].
    float fixedPart =
        std::max(mainFixed * 0.5f + islandGap + leftFixedNoUser,
                 hasRight ? (mainFixed * 0.5f + islandGap + rightFixed) : (mainFixed * 0.5f));
    float textPart = std::max(effUserW + langTextW + capsTextW, hasBattery ? batTextW : 0.f);
    float availForFixed = maxHalf - textPart;
    if (availForFixed > fixedPart * 0.25f && fixedPart > 1e-4f) {
      uBar = std::clamp(availForFixed / fixedPart, 0.25f * devScale, u);
    } else {
      uBar = std::max(0.25f * devScale, u * (maxHalf / halfSpan));
    }
    // Re-check username cap against final uBar.
    float effMaxUser =
        std::max(16.f * uBar, maxHalf - (mainFixed * 0.5f + islandGap + leftFixedNoUser) * uBar -
                                  langTextW - capsTextW);
    L.maxUserTextW = effMaxUser;
  }
  L.uBar = uBar;

  const float clampedUserW = std::min(userTextW, L.maxUserTextW);
  const float bH = barH * uBar;
  const float iH = innerH * uBar;
  const float pad = barPad * uBar;
  const float sp = barSp * uBar;
  const float gap = islandGap * uBar;
  const float barY = std::max(0.f, m.H - bottomMargin * uBar - bH);
  const float innerY = barY + pad;

  const float mainW = mainFixed * uBar;
  const float leftW = leftFixedNoUser * uBar + clampedUserW + langTextW + capsTextW;
  const float rightW =
      hasRight ? (rightFixed * uBar + (hasBattery ? batTextW : 0.f)) : 0.f;

  // Main island (horizontally centered).
  L.mainIsland = {m.W * 0.5f - mainW * 0.5f, barY, mainW, bH};
  {
    float x = L.mainIsland.x + pad;
    if (m.fingerprintsConfigured) {
      L.fingerprint = {x + 10.f * uBar, innerY, 23.f * uBar, iH};
      x += (10.f + 23.f + 6.f) * uBar + sp;
    }
    const float passW = 200.f * uBar;
    L.passwordBox = {x + safeShake, innerY, passW, iH};
    x += passW + sp;
    L.confirmBtn = {x, innerY, iH, iH};
    L.buttons.push_back({DockHit::Confirm, L.confirmBtn, iH * 0.5f});
  }

  // Left island (anchored to mainIsland.left - gap).
  float leftX = std::max(0.f, L.mainIsland.x - gap - leftW);
  L.leftIsland = {leftX, barY, std::min(leftW, std::max(0.f, L.mainIsland.x - gap)), bH};
  {
    float x = L.leftIsland.x + pad + 8.f * uBar;
    float uW = (10.f + iconSz + 4.f + 10.f) * uBar + clampedUserW;
    L.userPair = {x, innerY, uW, iH};
    x += uW + sp;
    float lW = (iconSz + 8.f + (capsTextW > 0.f ? 6.f : 0.f)) * uBar + langTextW + capsTextW;
    L.layoutPair = {x, innerY, lW, iH};
  }

  // Right island (anchored to mainIsland.right + gap).
  if (hasRight) {
    float rx = L.mainIsland.x + L.mainIsland.w + gap;
    float rw = std::min(rightW, std::max(0.f, m.W - rx));
    L.rightIsland = {rx, barY, rw, bH};
    float x = L.rightIsland.x + pad;
    if (hasBattery) {
      float bw = (10.f + iconSz + 4.f + 10.f) * uBar + batTextW;
      L.batteryPair = {x, innerY, bw, iH};
      x += bw + (hasPower ? sp : 0.f);
    }
    if (hasPower) {
      L.sleepBtn = {x, innerY, iH, iH};
      L.buttons.push_back({DockHit::Sleep, L.sleepBtn, iH * 0.5f});
      x += iH + sp;
      L.powerBtn = {x, innerY, iH, iH};
      L.buttons.push_back({DockHit::Poweroff, L.powerBtn, iH * 0.5f});
      x += iH + sp;
      L.rebootBtn = {x, innerY, iH, iH};
      L.buttons.push_back({DockHit::Reboot, L.rebootBtn, iH * 0.5f});
    }
  }

  // ClockWidget.qml centered column layout with anti-overlap clamp above mainIsland.
  const float defaultClockSz = (cfg.clockStyle == ClockStyle::Cookie) ? (230.f * u) : (180.f * u);
  const float clkW = m.clockW > 0.f ? safePos(m.clockW) : defaultClockSz;
  const float clkH = m.clockH > 0.f ? safePos(m.clockH) : defaultClockSz * (cfg.clockStyle == ClockStyle::Cookie ? 1.f : 0.72f);
  const float qW = safePos(m.quoteW);
  const float qH = safePos(m.quoteH);
  const float sW = safePos(m.statusRowW);
  const float sH = safePos(m.statusRowH);
  const float colGap = 10.f * u;

  float totalH = clkH;
  if (qH > 0.f)
    totalH += colGap + qH;
  if (sH > 0.f)
    totalH += colGap + sH;

  float topY = cfg.centerClock ? (m.H - totalH) * 0.5f : (m.H * 0.25f);
  float maxBottom = std::max(12.f * u, L.mainIsland.y - 16.f * u);
  if (topY + totalH > maxBottom)
    topY = maxBottom - totalH;
  topY = std::max(8.f * u, topY);

  float curY = topY;
  L.clock.clockBox = {m.W * 0.5f - clkW * 0.5f, curY, clkW, clkH};
  curY += clkH;
  if (qH > 0.f) {
    curY += colGap;
    L.clock.quoteBox = {m.W * 0.5f - qW * 0.5f, curY, qW, qH};
    curY += qH;
  }
  if (sH > 0.f) {
    curY += colGap;
    L.clock.statusRowBox = {m.W * 0.5f - sW * 0.5f, curY, sW, sH};
  }

  return L;
}

// ------------------------------------------------------------------ transitional legacy shim
DockHit DockLayout::hit(float x, float y) const {
  for (const auto &b : buttons) {
    if (hitRoundedBox(b.box, b.radius, x, y))
      return b.id;
  }
  if (password.contains(x, y))
    return DockHit::Password;
  return DockHit::None;
}

DockLayout makeDockLayout(const DockMetrics &m, const LockConfig &cfg, float shakeX) {
  DockLayout L;
  if (!std::isfinite(m.W) || !std::isfinite(m.H) || m.W <= 0.f || m.H <= 0.f)
    return L;
  const float u = std::isfinite(m.u) && m.u > 0.f ? m.u : 1.f;
  const float pad = 7.f * u;
  const float hh = 21.f * u;
  const float gap = 7.f * u;
  const float dockHh = hh + pad;
  const float dockCy = m.H * 0.895f;

  const float userW = std::max(76.f * u, safePos(m.userTextW) + 30.f * u);
  const float langW = std::max(42.f * u, safePos(m.langTextW) + 22.f * u);
  const float passW = std::max(230.f * u, safePos(m.pillW) * u + 36.f * u);
  const float btnW = hh * 2.f;

  const float powBtn = 30.f * u;
  const float powGap = 4.f * u;
  const float powPad = 5.f * u;
  const float powW = powBtn * 3.f + powGap * 2.f + powPad * 2.f;

  float innerTotal = userW + gap + langW + gap + passW + gap + btnW;
  if (cfg.showPower)
    innerTotal += gap + powW;
  const float dockHw = innerTotal * 0.5f + pad;
  const float dockCx = m.W * 0.5f + (std::isfinite(shakeX) ? shakeX : 0.f);

  L.dock = {dockCx - dockHw, dockCy - dockHh, dockHw * 2.f, dockHh * 2.f};

  float x = dockCx - innerTotal * 0.5f;
  x += userW + gap;
  x += langW + gap;
  L.password = {x, dockCy - hh, passW, hh * 2.f};
  x += passW + gap;

  L.buttons.push_back({DockHit::Confirm, {x, dockCy - hh, btnW, btnW}, hh});
  x += btnW + gap;

  if (cfg.showPower) {
    float px = x + powPad;
    const float r = powBtn * 0.5f;
    L.buttons.push_back({DockHit::Sleep, {px, dockCy - r, powBtn, powBtn}, r});
    px += powBtn + powGap;
    L.buttons.push_back({DockHit::Reboot, {px, dockCy - r, powBtn, powBtn}, r});
    px += powBtn + powGap;
    L.buttons.push_back({DockHit::Poweroff, {px, dockCy - r, powBtn, powBtn}, r});
  }
  return L;
}

} // namespace llock
