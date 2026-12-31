#include <cassert>
#include <clocale>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <new>
#include <string>
#include <unistd.h>

#include "clock_presets.h"
#include "config.h"
#include "cursor_manager.h"
#include "hypr_windows.h"
#include "json.h"
#include "layout.h"
#include "lock_handoff.h"
#include "notifications.h"
#include "password_buf.h"
#include "power_actions.h"
#include "scene.h"
#include "shapes.h"
#include "spring.h"
#include "xkb_layout.h"

namespace fs = std::filesystem;
using namespace llock;

static int failures = 0;
#define CHECK(c)                                                                                   \
  do {                                                                                             \
    if (!(c)) {                                                                                    \
      std::fprintf(stderr, "FAIL %s:%d  %s\n", __FILE__, __LINE__, #c);                            \
      ++failures;                                                                                  \
    }                                                                                              \
  } while (0)

static void runFor(Scene &s, double &t, double sec) {
  double end = t + sec;
  while (t < end) {
    t += 1.0 / 60.0;
    s.advance(t);
  }
}

static void testJsonAndConfig() {
  Json j;
  CHECK(parseJson(R"({"clock":{"preset":"stacked_bold","x":[1,2]},"a":true})", j));
  CHECK(j.str("clock.preset", "") == "stacked_bold");
  CHECK(j.boolean("a", false));

  // Adversarial / malformed JSON
  CHECK(!parseJson("", j));
  CHECK(!parseJson("{\"a\":", j));
  CHECK(!parseJson("{\"a\":1} trailing", j));
  CHECK(!parseJson("{\"a\":NaN}", j));
  CHECK(!parseJson("{\"a\":Infinity}", j));
  CHECK(!parseJson("{\"a\":0x10}", j));
  CHECK(!parseJson("{\"a\":+1}", j));
  CHECK(!parseJson("{\"a\":1e500}", j));
  CHECK(!parseJson("{\"a\":-1e500}", j));
  CHECK(parseJson("{\"a\":1e-400}", j) && j.num("a", 1.0) == 0.0);
  // Comma-decimal locale safety (ru_RU.UTF-8)
  if (std::setlocale(LC_NUMERIC, "ru_RU.UTF-8")) {
    CHECK(parseJson(R"({"x":1.25,"y":0.3})", j) && std::fabs(j.num("x", 0.0) - 1.25) < 1e-9 &&
          std::fabs(j.num("y", 0.0) - 0.3) < 1e-9);
    std::setlocale(LC_NUMERIC, "C");
  }
  CHECK(!parseJson("{\"a\":\"raw\nnewline\"}", j));
  CHECK(!parseJson("{\"a\":\"\\x20\"}", j));
  std::string deepOpen(40, '['), deepClose(40, ']');
  CHECK(!parseJson(deepOpen + "1" + deepClose, j));

  // Surrogate pair + \u0000 replaced safely
  CHECK(parseJson(R"({"emoji":"\uD83D\uDD12","nul":"a\u0000b"})", j));
  CHECK(j.str("emoji", "") == "\xF0\x9F\x94\x92");
  std::string nulStr = j.str("nul", "");
  CHECK(nulStr.find('\0') == std::string::npos);

  // Json mutation (ensurePath) & locale-independent serialization round-trip
  {
    Json doc;
    doc.ensurePath("clock.digital.preset") = Json::makeStr("tall_condensed");
    doc.ensurePath("clock.digital.showDate") = Json::makeBool(false);
    doc.ensurePath("input.idleTimeout") = Json::makeNum(25.0);
    doc.ensurePath("note") = Json::makeStr("a\"b\\c\nd\t\x01");
    doc.ensurePath("scalar") = Json::makeNum(42.0);
    doc.ensurePath("scalar.nested") = Json::makeBool(true);
    doc.ensurePath("clock.badFloat") = Json::makeNum(std::numeric_limits<double>::quiet_NaN());

    std::string prevLoc;
    if (const char *cur = std::setlocale(LC_NUMERIC, nullptr))
      prevLoc = cur;
    std::setlocale(LC_NUMERIC, "ru_RU.UTF-8");
    std::string txt = serializeJson(doc, 2);
    Json round;
    CHECK(parseJson(txt, round));
    if (!prevLoc.empty())
      std::setlocale(LC_NUMERIC, prevLoc.c_str());

    CHECK(round.str("clock.digital.preset", "") == "tall_condensed");
    CHECK(!round.boolean("clock.digital.showDate", true));
    CHECK(std::fabs(round.num("input.idleTimeout", 0.0) - 25.0) < 1e-9);
    CHECK(round.str("note", "") == "a\"b\\c\nd\t\x01");
    CHECK(round.boolean("scalar.nested", false));
    CHECK(round.path("clock.badFloat") && round.path("clock.badFloat")->type == Json::Null);
    CHECK(txt.find("25,") == std::string::npos);
  }

  // Hex color validation
  Rgba c;
  CHECK(parseHexColor("#ff8000", c) && std::fabs(c.r - 1.f) < 1e-3 && std::fabs(c.g - 0.5f) < 0.01f);
  CHECK(parseHexColor("#80ff0000", c) && std::fabs(c.a - 0.5f) < 0.01f);
  CHECK(!parseHexColor("#12345", c));
  CHECK(!parseHexColor("#zzzzzz", c));

  // Appearance derivation matches Appearance.qml roles
  Palette pal;
  AppearanceColors ac = deriveAppearance(pal, true);
  CHECK(std::isfinite(ac.colLayer0Base.r) && ac.colLayer0Base.a == 1.f);
  CHECK(std::fabs(ac.colShadow.a - 0.3f) < 0.01f);

  // Fixed internal constants
  CHECK(std::fabs(kDigitalClockSizeMultiplier - 1.28f) < 1e-5f);
  CHECK(kMaxNotificationGroups == 3);
  CHECK(std::fabs(kDefaultBlurRadius - 100.f) < 1e-4f);
  CHECK(std::fabs(kDefaultVeilOpacity - 0.30f) < 1e-4f);

  // Config clamping + retaining last valid state on corrupt reload
  LockConfig cfg;
  cfg.digital.preset = "tall_condensed";
  cfg.showPower = false;
  CHECK(!parseConfigJson("{bad json", cfg));
  CHECK(cfg.digital.preset == "tall_condensed" && !cfg.showPower);
  CHECK(!parseConfigJson("[1,2,3]", cfg));
  CHECK(cfg.digital.preset == "tall_condensed");

  CHECK(parseConfigJson(R"({
    "clock":{"digital":{"preset":"nonexistent_preset","colorRole":"neon"}},
    "background":{"blur":{"enable":false,"radius":500,"extraZoom":-2},"veilOpacity":5.0},
    "input":{"idleTimeout":0}
  })", cfg));
  CHECK(cfg.digital.preset == kDefaultDigitalPresetId);
  CHECK(cfg.digital.colorRole == "on_surface");
  CHECK(!cfg.blurEnable);
  CHECK(cfg.idleTimeoutSec == 2.0);

  // Legacy blur forms
  {
    LockConfig numericBlur;
    CHECK(parseConfigJson(R"({"background":{"blur":0}})", numericBlur));
    CHECK(!numericBlur.blurEnable);

    LockConfig enabledBlur;
    CHECK(parseConfigJson(R"({"background":{"blur":1}})", enabledBlur));
    CHECK(enabledBlur.blurEnable);
  }

  // Exactly 6 curated digital clock presets parse cleanly
  size_t presetCount = 0;
  const ClockPresetSpec *presets = digitalClockPresets(presetCount);
  CHECK(presetCount == 6);
  const char *expectedPresetIds[6] = {"stacked_bold",  "tall_condensed", "expressive_rounded",
                                      "editorial_serif", "clean_geometric", "retro_mono"};
  for (size_t i = 0; i < presetCount; ++i) {
    CHECK(std::string(presets[i].id) == expectedPresetIds[i]);
    CHECK(presets[i].preferredFont && presets[i].preferredFont[0] != '\0');
    CHECK(presets[i].fallbackFont && presets[i].fallbackFont[0] != '\0');
    LockConfig pc;
    std::string json = std::string(R"({"clock":{"digital":{"preset":")") +
                       presets[i].id +
                       R"(","colorRole":"primary","showDate":false,"animateChange":false}}})";
    CHECK(parseConfigJson(json, pc));
    CHECK(pc.digital.preset == presets[i].id);
    CHECK(pc.digital.colorRole == "primary");
    CHECK(!pc.digital.showDate);
    CHECK(!pc.digital.animateChange);
  }
  CHECK(std::string(digitalClockPresetById("stacked_bold").preferredFont) == "Rubik");
  CHECK(std::string(digitalClockPresetById("stacked_bold").fallbackFont) == "Nunito");
  CHECK(digitalClockPresetById("stacked_bold").lineGapRatio >= 0.82f &&
        digitalClockPresetById("stacked_bold").lineGapRatio <= 0.88f);
  CHECK(std::string(digitalClockPresetById("tall_condensed").preferredFont) == "Barlow Condensed");
  CHECK(std::string(digitalClockPresetById("expressive_rounded").preferredFont) == "Fredoka");
  CHECK(digitalClockPresetById("expressive_rounded").layout == ClockPresetLayout::Horizontal);
  CHECK(std::string(digitalClockPresetById("editorial_serif").preferredFont) == "Fraunces");
  CHECK(std::string(digitalClockPresetById("clean_geometric").preferredFont) ==
        "Plus Jakarta Sans");
  CHECK(digitalClockPresetById("clean_geometric").layout == ClockPresetLayout::EditorialSide);
  CHECK(std::string(digitalClockPresetById("retro_mono").preferredFont) == "JetBrains Mono");
  CHECK(digitalClockPresetById("bogus_id").id == std::string(kDefaultDigitalPresetId));
  CHECK(digitalClockPresetById("condensed").id == std::string("tall_condensed"));
  CHECK(digitalClockPresetById("side").id == std::string("clean_geometric"));
  CHECK(digitalClockPresetById("editorial_side").id == std::string("clean_geometric"));
  CHECK(digitalClockPresetById("clean_horizontal").id == std::string("clean_geometric"));
  CHECK(digitalClockPresetById("minimal_thin").id == std::string("retro_mono"));
  CHECK(digitalClockPresetById("wide_display").id == std::string("expressive_rounded"));

  // Legacy lock.json without clock.digital.preset migrates gracefully
  {
    LockConfig leg;
    CHECK(parseConfigJson(R"({"clock":{"digital":{"vertical":false}}})", leg));
    CHECK(leg.digital.preset == "clean_geometric");

    LockConfig leg2;
    CHECK(parseConfigJson(R"({"clock":{"digital":{"vertical":true}}})", leg2));
    CHECK(leg2.digital.preset == "stacked_bold");
  }

  // formatLockClock covers 24h/12h x seconds off/on
  {
    FormattedClock f24 = formatLockClock(14, 5, 9, true, false);
    CHECK(f24.hourText == "14" && f24.minText == "05" && f24.secText.empty());
    CHECK(f24.amPmText.empty() && f24.timeText == "14:05" && f24.stackedSubText.empty());

    FormattedClock f24s = formatLockClock(0, 5, 9, true, true);
    CHECK(f24s.hourText == "00" && f24s.minText == "05" && f24s.secText == "09");
    CHECK(f24s.timeText == "00:05:09" && f24s.stackedSubText == ":09");

    FormattedClock f12m = formatLockClock(0, 5, 9, false, false);
    CHECK(f12m.hourText == "12" && f12m.minText == "05" && f12m.amPmText == "AM");
    CHECK(f12m.timeText == "12:05 AM" && f12m.stackedSubText == "AM");

    FormattedClock f12p = formatLockClock(12, 30, 45, false, false);
    CHECK(f12p.hourText == "12" && f12p.minText == "30" && f12p.amPmText == "PM");
    CHECK(f12p.timeText == "12:30 PM" && f12p.stackedSubText == "PM");

    FormattedClock f12s = formatLockClock(14, 5, 9, false, true);
    CHECK(f12s.hourText == "02" && f12s.minText == "05" && f12s.secText == "09");
    CHECK(f12s.amPmText == "PM" && f12s.timeText == "2:05:09 PM" &&
          f12s.stackedSubText == ":09 PM");
  }

  // loadConfigSafe inherits 24h & seconds from system.json and ignores removed lock.json keys
  std::string tmpRoot =
      (fs::temp_directory_path() / ("llock-cfg-test-" + std::to_string(getpid()))).string();
  fs::remove_all(tmpRoot);
  fs::create_directories(tmpRoot + "/cfg/logical");
  fs::create_directories(tmpRoot + "/state/logical");
  setenv("XDG_CONFIG_HOME", (tmpRoot + "/cfg").c_str(), 1);
  setenv("XDG_STATE_HOME", (tmpRoot + "/state").c_str(), 1);
  {
    std::ofstream sf(tmpRoot + "/cfg/logical/system.json");
    sf << R"({"time":{"format":"h:mm ap","secondPrecision":true}})";
  }
  {
    std::ofstream f(tmpRoot + "/cfg/logical/lock.json");
    f << R"({
      "clock":{"style":"cookie","centerClock":false,"hour24":true,"secondPrecision":false,
               "digital":{"preset":"editorial_serif","size":"small"}},
      "background":{"blur":{"enable":true,"extraZoom":1.5},"veilOpacity":0.8},
      "animation":{"preset":"minimal","speed":3.0,"bouncy":false,"blur":false},
      "notifications":{"show":true,"maxCount":6}
    })";
  }
  {
    std::ofstream f(tmpRoot + "/state/logical/colors.json");
    f << R"({"primary":"#112233","surface":"#010203"})";
  }
  LockConfig loaded;
  CHECK(loadConfigSafe(loaded));
  CHECK(!loaded.hour24);            // inherited from system.json time.format ("h:mm ap")
  CHECK(loaded.secondPrecision);    // inherited from system.json time.secondPrecision (true)
  CHECK(loaded.digital.preset == "editorial_serif");
  CHECK(loaded.blurEnable);
  CHECK(loaded.showNotifications);

  // Switch system.json back to 24h / no seconds and verify inheritance again
  {
    std::ofstream sf(tmpRoot + "/cfg/logical/system.json");
    sf << R"({"time":{"format":"hh:mm","secondPrecision":false}})";
  }
  LockConfig loaded24;
  CHECK(loadConfigSafe(loaded24));
  CHECK(loaded24.hour24);
  CHECK(!loaded24.secondPrecision);

  Palette loadedPal;
  CHECK(loadPaletteSafe(loadedPal) && loadedPal.primary.b > 0.15f);

  // Corrupt live-reload retains previous good config & palette
  {
    std::ofstream f(tmpRoot + "/cfg/logical/lock.json");
    f << R"({"clock":)";
  }
  {
    std::ofstream f(tmpRoot + "/state/logical/colors.json");
    f << R"(not json)";
  }
  CHECK(!loadConfigSafe(loaded));
  CHECK(loaded.digital.preset == "editorial_serif" && !loaded.hour24 && loaded.secondPrecision);
  CHECK(!loadPaletteSafe(loadedPal));
  CHECK(loadedPal.primary.b > 0.15f);
  // Fail-closed startup config & path validation
  {
    LockConfig fc;
    fc.requirePasswordToPower = false;
    fc.showNotifications = true;
    applyStartupConfigFailClosed(fc, true);
    CHECK(!fc.requirePasswordToPower && fc.showNotifications);
    applyStartupConfigFailClosed(fc, false);
    CHECK(fc.requirePasswordToPower && !fc.showNotifications);

    CHECK(isSafeLocalPath(""));
    CHECK(isSafeLocalPath("/home/user/.local/state/logical/notifications.json"));
    CHECK(!isSafeLocalPath("/home/user/../etc/shadow"));
    CHECK(!isSafeLocalPath("foo/../bar"));
    CHECK(!isSafeLocalPath(std::string("a\0b", 3)));
    CHECK(!isSafeLocalPath("bad\npath"));
  }

  // Power action allow-list & strict policy gating
  {
    CHECK(isAllowedPowerAction("suspend"));
    CHECK(isAllowedPowerAction("poweroff"));
    CHECK(isAllowedPowerAction("reboot"));
    CHECK(!isAllowedPowerAction("halt"));
    CHECK(!isAllowedPowerAction("poweroff; id"));
    CHECK(!isAllowedPowerAction(""));

    // Poweroff & reboot gated when requirePasswordToPower is true
    CHECK(!canExecutePowerAction("poweroff", true, true, false));
    CHECK(!canExecutePowerAction("reboot", true, true, false));
    CHECK(canExecutePowerAction("poweroff", true, true, true));
    CHECK(canExecutePowerAction("reboot", true, true, true));
    CHECK(canExecutePowerAction("poweroff", false, true, false));
    CHECK(canExecutePowerAction("reboot", false, true, false));
    // Hidden power buttons deny unauthenticated actions
    CHECK(!canExecutePowerAction("poweroff", false, false, false));
    CHECK(!canExecutePowerAction("suspend", false, false, false));
    CHECK(canExecutePowerAction("suspend", true, true, false));
    CHECK(!canExecutePowerAction("exec:sh", false, true, true));
  }

  std::error_code ec;
  fs::remove_all(tmpRoot, ec);
}

static void testMotionAndScene() {
  const float nan = std::numeric_limits<float>::quiet_NaN();
  const float inf = std::numeric_limits<float>::infinity();

  // Spring hardening against extreme / NaN / negative dt
  Spring sp;
  MotionProfile mp;
  sp.configure(motion::effectsDefault, false, mp);
  sp.target = 1.f;
  sp.step(0.f);
  sp.step(-1.f);
  sp.step(nan);
  sp.step(inf);
  sp.step(5.0f);
  CHECK(std::isfinite(sp.x) && std::isfinite(sp.v));

  // MotionProfile keeps expressive defaults always on
  LockConfig mpCfg;
  mpCfg.materialShapeChars = true;
  MotionProfile mpDef = MotionProfile::from(mpCfg);
  CHECK(std::fabs(mpDef.speed - 1.f) < 1e-5f);
  CHECK(std::fabs(mpDef.bounceBias) < 1e-5f);
  CHECK(mpDef.spatialOvershoot && mpDef.animateBlur && mpDef.morph);
  mpCfg.materialShapeChars = false;
  CHECK(!MotionProfile::from(mpCfg).morph);

  float peak = 0.f;
  sp.snap(0.f);
  sp.target = 1.f;
  for (int i = 0; i < 480; ++i) {
    sp.step(kStep);
    peak = std::max(peak, sp.x);
  }
  CHECK(sp.settled() && peak < 1.001f);

  // Spatial expressive Bezier overshoots; effects Bezier does not
  float maxSpatial = 0.f, maxEffects = 0.f;
  for (int i = 0; i <= 100; ++i) {
    float t = float(i) / 100.f;
    maxSpatial = std::max(maxSpatial, evalCurve(CurveId::ExpressiveFastSpatial, t));
    maxEffects = std::max(maxEffects, evalCurve(CurveId::ExpressiveEffects, t));
  }
  CHECK(maxSpatial > 1.02f && maxEffects <= 1.001f);
  CHECK(evalCurve(CurveId::Emphasized, 0.f) == 0.f);
  CHECK(std::fabs(evalCurve(CurveId::Emphasized, 1.f) - 1.f) < 1e-4f);
  CHECK(std::isfinite(evalCurve(CurveId::Emphasized, nan)));

  // Tween mid-animation reversal never snaps/NaNs
  Tween tw;
  tw.snap(0.f);
  tw.animateTo(1.f, 0.4f, CurveId::ExpressiveFastSpatial);
  tw.advance(0.1f);
  float mid = tw.val;
  tw.animateTo(0.f, 0.4f, CurveId::ExpressiveEffects);
  CHECK(std::fabs(tw.val - mid) < 1e-4f);
  tw.advance(-2.f);
  tw.advance(nan);
  tw.advance(5.f);
  CHECK(std::isfinite(tw.val));

  // ErrorShake keyframes
  ErrorShake sh;
  sh.trigger();
  CHECK(sh.active());
  sh.advance(0.050f);
  CHECK(std::fabs(sh.offset() - (-30.f)) < 1.f);
  sh.advance(0.050f);
  CHECK(std::fabs(sh.offset() - 30.f) < 1.f);
  for (int i = 0; i < 6; ++i)
    sh.advance(0.040f);
  CHECK(!sh.active() && sh.offset() == 0.f);
  ErrorShake scaledShake;
  scaledShake.distance = Scene::kShakeDistance;
  scaledShake.trigger();
  scaledShake.advance(0.050f);
  CHECK(std::fabs(scaledShake.offset() - (-Scene::kShakeDistance)) < 1.f);
  CHECK(Scene::kShakeDistance > ErrorShake::kDistance);

  // Password dots: juicy M3 shape pops, holds, then SDF-morphs & shrinks to resting dot.
  {
    CHECK(Scene::kShapeSpawnSize >= 14.f && Scene::kShapeSpawnSize <= 16.f);
    CHECK(Scene::kShapeRestSize >= 7.5f && Scene::kShapeRestSize <= 9.f);
    const float spawnRatio = Scene::kShapeSpawnSize / Scene::kShapeRestSize;
    CHECK(spawnRatio >= 1.75f && spawnRatio <= 1.95f);
    const float gap = Scene::kCharSize - Scene::kShapeRestSize;
    CHECK(gap >= Scene::kShapeRestSize * 1.1f && gap <= Scene::kShapeRestSize * 1.4f);
    CHECK(PasswordCharSlot::kHoldSec >= 0.150f && PasswordCharSlot::kHoldSec <= 0.180f);
    CHECK(PasswordCharSlot::kMorphSec >= 0.200f && PasswordCharSlot::kMorphSec <= 0.240f);
    CHECK(std::fabs(PasswordCharSlot::kPopOvershoot - 1.15f) < 0.01f);

    PasswordCharSlot slot;
    slot.shape = PwClover4Leaf;
    slot.startRotationDeg = 18.f;
    slot.age = 0.f;
    CHECK(std::fabs(slot.scale()) < 0.01f);
    slot.age = PasswordCharSlot::kSpawnPopSec;
    CHECK(std::fabs(slot.scale() - PasswordCharSlot::kPopScale) < 0.03f);
    CHECK(PasswordCharSlot::kRestDiameter * slot.scale() > Scene::kShapeSpawnSize);
    slot.age = PasswordCharSlot::kSpawnSettleSec;
    CHECK(std::fabs(slot.scale() - PasswordCharSlot::kShapeScale) < 0.02f);
    CHECK(std::fabs(slot.morph()) < 0.02f);
    CHECK(std::fabs(slot.rotationDeg() - 18.f) < 0.5f);
    slot.age = PasswordCharSlot::kMorphStartSec;
    CHECK(std::fabs(slot.scale() - PasswordCharSlot::kShapeScale) < 0.02f);
    CHECK(std::fabs(slot.morph()) < 0.02f);
    slot.age = PasswordCharSlot::kMorphStartSec + PasswordCharSlot::kMorphSec * 0.5f;
    CHECK(slot.morph() > 0.1f && slot.morph() < 0.999f);
    CHECK(slot.scale() > 1.f && slot.scale() < PasswordCharSlot::kShapeScale);
    CHECK(slot.rotationDeg() > 0.f && slot.rotationDeg() < 18.f);
    slot.age = PasswordCharSlot::kMorphEndSec;
    CHECK(std::fabs(slot.scale() - 1.0f) < 0.01f);
    CHECK(std::fabs(slot.morph() - 1.f) < 0.001f);
    CHECK(std::fabs(slot.rotationDeg()) < 0.001f);
    slot.age = 2.f;
    CHECK(std::fabs(slot.morph() - 1.f) < 0.001f);
    slot.dying = true;
    slot.opacity.startFromTo(1.f, 1.f, 0.001f, CurveId::Linear);
    slot.death.startFromTo(0.f, 1.f, 0.120f, CurveId::EmphasizedAccel);
    slot.opacity.animateTo(0.f, 0.120f, CurveId::EmphasizedAccel);
    for (int i = 0; i < 4; ++i) {
      slot.death.advance(0.05f);
      slot.opacity.advance(0.05f);
    }
    CHECK(slot.scale() < 0.01f && slot.opacity.val < 0.01f);
  }

  // Digital clock seconds tick without restarting the fade animation; minute change animates.
  {
    LockConfig dc;
    dc.digital.animateChange = true;
    Scene ds(dc);
    double dt = 10.0;
    ds.start(dt);
    runFor(ds, dt, 1.0);
    ds.setDigitalClockText("14:05:01", "14", "05", "14:5:24");
    CHECK(!ds.clockTimeAnim().active());
    CHECK(ds.clockTimeAnim().currentText == "14:05:01");
    ds.setDigitalClockText("14:05:02", "14", "05", "14:5:24");
    CHECK(!ds.clockTimeAnim().active());
    CHECK(ds.clockTimeAnim().currentText == "14:05:02");
    ds.setDigitalClockText("14:06:00", "14", "06", "14:6:24");
    CHECK(ds.clockTimeAnim().active());
    CHECK(ds.clockHourAnim().active() == false); // hour unchanged
    CHECK(ds.clockMinAnim().active());
  }

  // Scene full lifecycle + choreographed staggered entrance/exit + immediate input
  LockConfig cfg;
  Scene sc(cfg);
  double t = 100.0;
  sc.start(t);
  CHECK(sc.active());
  CHECK(sc.entering());
  CHECK(sc.blurAmount() < 0.0001f && sc.scrimAlpha() < 0.0001f);
  CHECK(sc.clockAlpha() < 0.0001f && sc.notifAlpha() < 0.0001f &&
        sc.toolbarOpacity() < 0.0001f);
  CHECK(std::fabs(sc.clockScale() - 1.07f) < 0.0001f);
  CHECK(std::fabs(sc.clockOffsetY()) < 0.0001f);
  CHECK(std::fabs(sc.notifOffsetY() - (-28.f)) < 0.01f);
  CHECK(std::fabs(sc.toolbarOffsetY() - 32.f) < 0.01f);
  CHECK(std::fabs(sc.wallpaperMix()) < 0.0001f);
  CHECK(std::fabs(sc.wallpaperScale() - 1.f) < 0.0001f);
  CHECK(std::fabs(sc.wallpaperAlpha() - 1.f) < 0.0001f);
  CHECK(std::fabs(sc.zoom() - 1.f) < 0.0001f);
  // Stage 1 (t = 80ms): blur/veil ramping while UI stays hidden
  runFor(sc, t, 0.080);
  CHECK(sc.blurAmount() > 0.f && sc.blurAmount() < 1.f);
  CHECK(sc.scrimAlpha() > 0.f && sc.scrimAlpha() < kDefaultVeilOpacity);
  CHECK(sc.clockAlpha() < 0.0001f && sc.notifAlpha() < 0.0001f &&
        sc.toolbarOpacity() < 0.0001f);
  CHECK(std::fabs(sc.clockScale() - 1.07f) < 0.0001f);
  // Stage 2 start (t ~= 130ms): clock enters before toolbar (135ms) and notifications (145ms)
  t += 0.048;
  sc.advance(t);
  CHECK(sc.clockAlpha() > 0.f && sc.clockScale() < 1.07f);
  CHECK(sc.toolbarOpacity() < 0.0001f && sc.notifAlpha() < 0.0001f);
  // t ~= 140ms: toolbar enters while notifications still wait
  t += 0.010;
  sc.advance(t);
  CHECK(sc.toolbarOpacity() > 0.f && sc.toolbarOffsetY() < 32.f);
  CHECK(sc.notifAlpha() < 0.0001f);
  // t ~= 170ms: staggered order clockAlpha > toolbarOpacity > notifAlpha
  t += 0.030;
  sc.advance(t);
  CHECK(sc.notifAlpha() > 0.f && sc.notifOffsetY() > -28.f);
  CHECK(sc.clockAlpha() > sc.toolbarOpacity());
  CHECK(sc.toolbarOpacity() > sc.notifAlpha());
  CHECK(sc.wallpaperMix() > 0.f && sc.wallpaperMix() < 1.f);
  // Settled (after 450ms)
  runFor(sc, t, 0.60);
  CHECK(!sc.active() && !sc.entering());
  CHECK(std::fabs(sc.enterProgress() - 1.f) < 0.001f);
  CHECK(std::fabs(sc.wallpaperMix() - 1.f) < 0.001f);
  CHECK(std::fabs(sc.wallpaperScale() - 1.f) < 0.001f);
  CHECK(std::fabs(sc.blurAmount() - 1.f) < 0.001f);
  CHECK(std::fabs(sc.scrimAlpha() - kDefaultVeilOpacity) < 0.001f);
  CHECK(std::fabs(sc.clockAlpha() - 1.f) < 0.001f);
  CHECK(std::fabs(sc.notifAlpha() - 1.f) < 0.001f);
  CHECK(std::fabs(sc.toolbarOpacity() - 1.f) < 0.001f);
  CHECK(std::fabs(sc.clockScale() - 1.f) < 0.001f);
  CHECK(std::fabs(sc.clockOffsetY()) < 0.001f);
  CHECK(std::fabs(sc.notifOffsetY()) < 0.01f && std::fabs(sc.toolbarOffsetY()) < 0.01f);
  CHECK(std::fabs(sc.zoom() - 1.f) < 0.001f);
  CHECK(Scene::kEnterDurationSec >= 0.420f && Scene::kEnterDurationSec <= 0.480f);
  CHECK(Scene::kExitDurationSec >= 0.180f && Scene::kExitDurationSec <= 0.220f);

  // Immediate typing & unlock from t = 0ms (never wait for enter animation)
  {
    Scene imm(cfg);
    double ti = 200.0;
    imm.typed(ti);
    imm.typed(ti);
    imm.start(ti);
    CHECK(imm.liveCount() == 2); // pre-frame-0 input preserved
    imm.typed(ti);
    CHECK(imm.liveCount() == 3);
    imm.submit(ti);
    CHECK(imm.verifying());
    imm.authResult(true, ti);
    CHECK(imm.unlocking());
    runFor(imm, ti, 0.25);
    CHECK(imm.unlockFinished());
  }

  // Enter ramps blur monotonically across Stage 1 (0..240ms)
  {
    Scene en(cfg);
    double et = 300.0;
    en.start(et);
    float prevBlur = 0.f, prevScrim = 0.f, prevMix = 0.f;
    int activeEnterFrames = 0;
    for (int i = 0; i < 60; ++i) {
      et += 1.0 / 60.0;
      en.advance(et);
      if (en.entering()) {
        ++activeEnterFrames;
        CHECK(en.active() && en.blurAmount() >= prevBlur - 1e-4f);
        CHECK(en.scrimAlpha() >= prevScrim - 1e-4f);
        CHECK(en.wallpaperMix() >= prevMix - 1e-4f);
        CHECK(std::fabs(en.zoom() - 1.f) < 1e-6f);
        CHECK(std::fabs(en.wallpaperScale() - 1.f) < 1e-6f);
      }
      prevBlur = en.blurAmount();
      prevScrim = en.scrimAlpha();
      prevMix = en.wallpaperMix();
    }
    CHECK(activeEnterFrames >= 25 && activeEnterFrames <= 29);
    runFor(en, et, 0.5);
    CHECK(!en.active());
  }

  // Extreme dt / NaN fed to Scene::advance
  sc.advance(t - 10.0);
  sc.advance(t + 1000.0);
  sc.advance(nan);
  CHECK(std::isfinite(sc.blurAmount()) && std::isfinite(sc.toolbarOpacity()));

  // Typing + Backspace + immediate re-type keeps slot pos stable at 2
  sc.wake(t);
  const float basePillW = sc.pillWidth();
  sc.typed(t);
  sc.typed(t);
  sc.typed(t);
  CHECK(sc.liveCount() == 3);
  CHECK(sc.slots().back().shape >= PwSquircle && sc.slots().back().shape <= PwSoftPill);
  sc.backspace(t);
  CHECK(sc.liveCount() == 2);
  sc.typed(t);
  CHECK(sc.slots().back().pos == 2);
  for (int i = 0; i < 5; ++i)
    sc.typed(t);
  runFor(sc, t, 0.6);
  CHECK(sc.pillWidth() > basePillW + 10.f);
  const float widePillW = sc.pillWidth();
  sc.backspace(t);
  sc.backspace(t);
  runFor(sc, t, 0.8);
  CHECK(sc.pillWidth() < widePillW - 10.f);
  runFor(sc, t, 0.5);
  for (const auto &slot : sc.slots()) {
    if (!slot.dying) {
      CHECK(slot.age >= PasswordCharSlot::kMorphEndSec);
      CHECK(std::fabs(slot.morph() - 1.f) < 0.01f);
      CHECK(std::fabs(slot.scale() - 1.f) < 0.05f);
      CHECK(std::fabs(slot.rotationDeg()) < 0.1f);
    }
  }

  // Auth fail -> shake + unlockFailed -> typed clears failure
  sc.submit(t);
  CHECK(sc.verifying() && sc.active());
  sc.authResult(false, t);
  CHECK(sc.unlockFailed());
  runFor(sc, t, 0.05);
  CHECK(std::fabs(sc.shakeX()) > 30.f);
  runFor(sc, t, 1.0);
  CHECK(sc.slots().empty() && !sc.active());
  sc.typed(t);
  CHECK(!sc.unlockFailed());

  // Dots are horizontally centered and spring-reflow on type/backspace.
  {
    Scene re(cfg);
    double rt = 700.0;
    re.start(rt);
    runFor(re, rt, 1.0);
    re.typed(rt);
    runFor(re, rt, 0.8);
    const float center1 = re.groupStartX() + Scene::kCharSize * 0.5f;
    CHECK(std::fabs(center1 - re.pillWidth() * 0.5f) < 0.25f);

    const float startBefore = re.groupStartX();
    re.typed(rt);
    CHECK(std::fabs(re.groupStartX() - startBefore) < 0.01f);
    rt += 1.0 / 60.0;
    re.advance(rt);
    CHECK(re.groupStartX() < startBefore && re.groupStartX() > startBefore - 9.f);
    runFor(re, rt, 0.8);
    const float center2 = re.groupStartX() + Scene::kCharSize;
    CHECK(std::fabs(center2 - re.pillWidth() * 0.5f) < 0.25f);

    const float startWide = re.groupStartX();
    re.backspace(rt);
    rt += 1.0 / 60.0;
    re.advance(rt);
    CHECK(re.groupStartX() > startWide);
    runFor(re, rt, 0.8);
    CHECK(std::fabs(re.groupStartX() + Scene::kCharSize * 0.5f - re.pillWidth() * 0.5f) < 0.25f);
  }

  // Fast typing keeps independent timers on every dot
  {
    Scene ft(cfg);
    double tt = 800.0;
    ft.start(tt);
    runFor(ft, tt, 1.0);
    for (int i = 0; i < 6; ++i) {
      ft.typed(tt);
      tt += 1.0 / 60.0;
      ft.advance(tt);
    }
    runFor(ft, tt, 0.22);
    const auto &sl = ft.slots();
    CHECK(sl.size() == 6);
    CHECK(sl[0].age > sl[5].age + 0.05f);
    CHECK(sl[0].morph() > 0.f);
    CHECK(sl[5].morph() < 0.01f);
    CHECK(sl[5].age < PasswordCharSlot::kMorphStartSec);
    for (const auto &d : sl)
      CHECK(std::fabs(d.startRotationDeg) <= 18.01f);
  }

  // Unlock exit (200ms choreographed reverse)
  {
    Scene ex(cfg);
    double te = 50.0;
    ex.start(te);
    runFor(ex, te, 1.0);
    CHECK(!ex.active());
    CHECK(std::fabs(ex.clockScale() - 1.f) < 0.001f);
    CHECK(std::fabs(ex.toolbarScale() - 1.f) < 0.001f);
    CHECK(std::fabs(ex.clockOffsetY()) < 0.001f);
    CHECK(std::fabs(ex.notifOffsetY()) < 0.01f);
    CHECK(std::fabs(ex.toolbarOffsetY()) < 0.01f);
    CHECK(std::fabs(ex.wallpaperMix() - 1.f) < 0.001f);
    ex.authResult(true, te);
    CHECK(ex.unlocking() && !ex.unlockFinished() && ex.active());
    runFor(ex, te, 0.10);
    CHECK(!ex.unlockFinished() && ex.active());
    CHECK(ex.clockAlpha() > 0.05f && ex.clockAlpha() < 0.95f);
    CHECK(ex.notifAlpha() > 0.05f && ex.notifAlpha() < 0.95f);
    CHECK(ex.toolbarOpacity() > 0.05f && ex.toolbarOpacity() < 0.95f);
    CHECK(std::fabs(ex.clockAlpha() - ex.blurAmount()) < 1e-4f);
    CHECK(ex.notifOffsetY() < -0.5f && ex.notifOffsetY() >= Scene::kExitNotifOffsetPx);
    CHECK(ex.toolbarOffsetY() > 0.5f && ex.toolbarOffsetY() <= Scene::kExitToolbarOffsetPx);
    CHECK(ex.clockScale() > 1.f && ex.clockScale() < Scene::kExitClockScale);
    CHECK(std::fabs(ex.toolbarScale() - 1.f) < 0.001f);
    CHECK(ex.blurAmount() > 0.f && ex.blurAmount() < 1.f);
    CHECK(ex.scrimAlpha() > 0.f && ex.scrimAlpha() < kDefaultVeilOpacity);
    CHECK(ex.wallpaperMix() > 0.f && ex.wallpaperMix() < 1.f);
    CHECK(std::fabs(ex.zoom() - 1.f) < 0.0001f);
    CHECK(std::fabs(ex.wallpaperScale() - 1.f) < 0.0001f);
    runFor(ex, te, 0.12);
    CHECK(ex.unlockFinished());
    CHECK(!ex.active());
    CHECK(ex.clockAlpha() < 0.01f && ex.notifAlpha() < 0.01f && ex.toolbarOpacity() < 0.01f);
    CHECK(ex.blurAmount() < 0.01f && ex.scrimAlpha() < 0.01f);
    CHECK(std::fabs(ex.notifOffsetY() - Scene::kExitNotifOffsetPx) < 0.05f);
    CHECK(std::fabs(ex.toolbarOffsetY() - Scene::kExitToolbarOffsetPx) < 0.05f);
    CHECK(std::fabs(ex.clockScale() - Scene::kExitClockScale) < 0.001f);
    CHECK(std::fabs(ex.toolbarScale() - 1.f) < 0.001f);
    CHECK(ex.wallpaperMix() < 0.001f);
    CHECK(std::fabs(ex.wallpaperScale() - 1.f) < 0.0001f);
    CHECK(std::fabs(ex.zoom() - 1.f) < 0.0001f);
  }

  // Unlock exit monotonic per-frame melt
  {
    Scene ex(cfg);
    double te = 400.0;
    ex.start(te);
    runFor(ex, te, 1.0);
    ex.authResult(true, te);
    float prevBlur = ex.blurAmount();
    float prevScrim = ex.scrimAlpha();
    float prevMix = ex.wallpaperMix();
    for (int i = 0; i < 11; ++i) {
      te += 1.0 / 60.0;
      ex.advance(te);
      CHECK(ex.unlocking() && !ex.unlockFinished() && ex.active());
      CHECK(ex.blurAmount() <= prevBlur + 1e-4f);
      CHECK(ex.scrimAlpha() <= prevScrim + 1e-4f);
      CHECK(ex.wallpaperMix() <= prevMix + 1e-4f);
      CHECK(std::fabs(ex.zoom() - 1.f) < 1e-6f);
      CHECK(std::fabs(ex.wallpaperScale() - 1.f) < 1e-6f);
      prevBlur = ex.blurAmount();
      prevScrim = ex.scrimAlpha();
      prevMix = ex.wallpaperMix();
    }
    CHECK(ex.clockAlpha() > 0.f && ex.toolbarOpacity() > 0.f);
    te += 1.0 / 60.0;
    ex.advance(te);
    CHECK(ex.unlockFinished() && !ex.active());
    CHECK(ex.clockAlpha() < 0.001f && ex.notifAlpha() < 0.001f && ex.toolbarOpacity() < 0.001f);
    CHECK(ex.blurAmount() < 0.001f && ex.scrimAlpha() < 0.001f);
  }

  sc.submit(t);
  sc.authResult(true, t);
  runFor(sc, t, 1.0);
  CHECK(sc.unlockFinished() && sc.clockAlpha() < 0.01f);

  // Password clear timer (10s default)
  Scene s2(cfg);
  double t2 = 10.0;
  s2.start(t2);
  runFor(s2, t2, 1.5);
  s2.wake(t2);
  s2.typed(t2);
  CHECK(s2.nextDeadline() > t2);
  runFor(s2, t2, cfg.idleTimeoutSec + 1.0);
  CHECK(s2.consumeCollapsed() && s2.liveCount() == 0 && !s2.active());
}

static void testResponsiveLayouts() {
  LockConfig cfg;
  const struct {
    float w, h, s;
    float userW;
  } cases[] = {
      {1920, 1080, 1.0f, 70},  {1920, 1200, 1.0f, 70},  {3440, 1440, 1.0f, 70},
      {5120, 1440, 1.0f, 70},  {1080, 1920, 1.0f, 70},  {640, 480, 1.0f, 70},
      {1920, 1080, 1.25f, 90}, {1920, 1080, 1.5f, 110}, {3840, 2160, 2.0f, 140},
      {640, 480, 1.0f, 2000},
  };
  for (const auto &tc : cases) {
    LockMetrics lm;
    lm.W = tc.w * tc.s;
    lm.H = tc.h * tc.s;
    lm.scale = tc.s;
    lm.userTextW = tc.userW;
    lm.langTextW = 24.f * tc.s;
    lm.batteryAvailable = true;
    lm.batteryTextW = 24.f * tc.s;
    LockLayout L = makeLockLayout(lm, cfg, 0.f);
    CHECK(std::isfinite(L.u) && std::isfinite(L.uBar) && L.uBar > 0.f);
    CHECK(L.leftIsland.x >= -0.5f);
    CHECK(L.rightIsland.x + L.rightIsland.w <= lm.W + 0.5f);
    CHECK(L.mainIsland.y + L.mainIsland.h <= lm.H + 0.5f);
    CHECK(L.clock.clockBox.y >= 0.f);
    // Clock is always horizontally and vertically centered when it fits above the toolbar.
    CHECK(std::fabs(L.clock.clockBox.cx() - lm.W * 0.5f) < 0.5f);
    if (L.clock.clockBox.h < L.mainIsland.y - 32.f * L.u)
      CHECK(std::fabs(L.clock.clockBox.cy() - lm.H * 0.5f) < 0.5f);
    CHECK(L.hit(L.passwordBox.cx(), L.passwordBox.cy()) == DockHit::Password);
    CHECK(L.hit(L.confirmBtn.cx(), L.confirmBtn.cy()) == DockHit::Confirm);
    CHECK(L.hit(L.sleepBtn.cx(), L.sleepBtn.cy()) == DockHit::Sleep);
    CHECK(L.hit(L.powerBtn.cx(), L.powerBtn.cy()) == DockHit::Poweroff);
    CHECK(L.hit(L.rebootBtn.cx(), L.rebootBtn.cy()) == DockHit::Reboot);
    CHECK(L.hit(0.f, 0.f) == DockHit::None);
  }

  // Dynamic password pill width feeds layout without breaking island containment.
  {
    LockMetrics lm;
    lm.W = 1920.f;
    lm.H = 1080.f;
    lm.scale = 1.f;
    lm.passwordWidth = Scene::kMinPillW;
    LockLayout compact = makeLockLayout(lm, cfg, 0.f);
    lm.passwordWidth = Scene::kMaxPillW;
    LockLayout wide = makeLockLayout(lm, cfg, 0.f);
    CHECK(wide.passwordBox.w > compact.passwordBox.w + 5.f);
    CHECK(compact.mainIsland.valid() && wide.mainIsland.valid());
    CHECK(std::fabs(compact.passwordBox.h - wide.passwordBox.h) < 0.01f);
  }

  // Degenerate dimensions: 0x0, negative, NaN
  const float nan = std::numeric_limits<float>::quiet_NaN();
  for (auto [w, h] : {std::pair{0.f, 0.f}, {-100.f, -100.f}, {nan, 1080.f}}) {
    LockMetrics lm;
    lm.W = w;
    lm.H = h;
    LockLayout L = makeLockLayout(lm, cfg, nan);
    CHECK(!L.mainIsland.valid());
    CHECK(L.hit(nan, nan) == DockHit::None);
  }

  CHECK(std::fabs(responsiveUnit(1920.f, 1080.f) - 0.88f) < 0.005f);
  CHECK(responsiveUnit(3440.f, 1440.f) < 1.02f && responsiveUnit(3440.f, 1440.f) > 0.98f);
  CHECK(responsiveUnit(1080.f, 1920.f) < 0.90f);
  CHECK(std::fabs(responsiveUnit(640.f, 480.f) - 0.50f) < 0.005f);

  LockConfig noPow = cfg;
  noPow.showPower = false;
  LockMetrics lm;
  lm.W = 1920.f;
  lm.H = 1080.f;
  lm.batteryAvailable = false;
  LockLayout L2 = makeLockLayout(lm, noPow, 0.f);
  CHECK(!L2.rightIsland.valid() && L2.buttons.size() == 1);
}

static void testPasswordBuffer() {
  PasswordBuffer pw;
  CHECK(pw.empty() && pw.size() == 0 && pw.charCount() == 0);
  CHECK(pw.appendUtf8("a", 1));
  CHECK(pw.appendUtf8("\xC3\xA9", 2));
  CHECK(pw.appendUtf8("\xD0\x94", 2));
  CHECK(pw.appendUtf8("\xF0\x9F\x94\x92", 4));
  CHECK(pw.charCount() == 4 && pw.size() == 9);
  CHECK(pw.popUtf8() && pw.charCount() == 3 && pw.size() == 5);
  CHECK(!pw.appendUtf8("x\0y", 3));

  const char *raw = pw.data();
  pw.wipe();
  CHECK(pw.empty() && pw.size() == 0);
  for (size_t i = 0; i <= PasswordBuffer::kMaxBytes; ++i)
    CHECK(raw[i] == '\0');

  // Escape while PAM is verifying must release verifying_ so typing resumes cleanly.
  {
    LockConfig cfg;
    Scene cv(cfg);
    double tc = 50.0;
    cv.start(tc);
    cv.typed(tc);
    cv.submit(tc);
    CHECK(cv.verifying());
    cv.cancelVerifying(tc);
    CHECK(!cv.verifying() && cv.targetAction() == TargetAction::Unlock);
    cv.typed(tc);
    CHECK(cv.liveCount() == 2);
  }

  // popUtf8 zeroes popped bytes; destructor wipes all PasswordBuffer storage.
  {
    PasswordBuffer p2;
    CHECK(p2.appendUtf8("secret", 6));
    CHECK(p2.popUtf8() && p2.size() == 5);
    CHECK(p2.data()[5] == '\0' && p2.data()[6] == '\0');
    alignas(PasswordBuffer) unsigned char storage[sizeof(PasswordBuffer)] = {};
    unsigned char *volatile base = storage;
    PasswordBuffer *placed = new (storage) PasswordBuffer();
    CHECK(placed->appendUtf8("hunter2", 7));
    placed->~PasswordBuffer();
    bool anyNonZero = false;
    for (size_t i = 0; i <= PasswordBuffer::kMaxBytes; ++i)
      if (base[i] != 0)
        anyNonZero = true;
    CHECK(!anyNonZero);
  }

  std::string big(PasswordBuffer::kMaxBytes, 'A');
  CHECK(pw.appendUtf8(big.c_str(), big.size()));
  CHECK(!pw.appendUtf8("B", 1));
  pw.wipe();
}

static void testNotificationsAndIcons() {
  constexpr int64_t kNow = 2000000000LL;
  CHECK(relativeAgeLabel(kNow, kNow) == "Now");
  CHECK(relativeAgeLabel(kNow - 120000, kNow) == "2m");
  CHECK(relativeAgeLabel(kNow - 7200000, kNow) == "2h");
  CHECK(relativeAgeLabel(0, kNow) == "Now");
  CHECK(relativeAgeLabel(-5000, kNow) == "Now");
  CHECK(relativeAgeLabel(std::numeric_limits<int64_t>::max(), kNow) == "Now");
  CHECK(relativeAgeLabel(std::numeric_limits<int64_t>::min(), kNow) == "Now");
  CHECK(relativeAgeLabel(kNow + 999999, kNow) == "Now");

  CHECK(sanitizeUtf8SingleLine("  Hello\x1b[31m\nWorld  ", 128) == "Hello [31m World");
  CHECK(sanitizeUtf8SingleLine(std::string(10000, 'X'), 128).size() == 128);
  CHECK(sanitizeUtf8SingleLine("bad\xFF\xFE\x80ok", 128).find("ok") != std::string::npos);
  CHECK(sanitizeUtf8SingleLine("ab\xE2\x80\xAE" "cd", 128) == "abcd");
  CHECK(extractMonogram("telegram") == "T");
  CHECK(extractMonogram("   ") == "?");
  CHECK(extractMonogram("\xD0\xBF\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82") == "\xD0\xBF");

  std::string dir =
      (fs::temp_directory_path() / ("llock-notif-stress-" + std::to_string(getpid()))).string();
  fs::remove_all(dir);
  fs::create_directories(dir);
  std::string path = dir + "/notifications.json";
  for (int count : {0, 1, 10, 200}) {
    std::ofstream f(path);
    f << "[";
    for (int i = 0; i < count; ++i) {
      if (i > 0)
        f << ",";
      if (i == 0) {
        f << R"({"appName":")" << std::string(10000, 'Z')
          << R"(","appIcon":"","time":)" << (kNow - 1000)
          << R"(,"summary":"SECRET","body":"TOP SECRET"})";
      } else {
        f << R"({"appName":"App )" << (i % 5) << R"(","appIcon":"missing","time":)"
          << (kNow - i * 100) << R"(,"body":"HIDDEN"})";
      }
    }
    f << "]";
    f.close();
    auto groups = loadNotificationGroups(path, kNow, 3600);
    if (count == 0)
      CHECK(groups.empty());
    else
      CHECK(!groups.empty() && groups[0].app.size() <= 128);
  }
  std::error_code ec;
  fs::remove_all(dir, ec);
}

static void testShapesAndXkb() {
  const float nan = std::numeric_limits<float>::quiet_NaN();
  for (int s = 0; s < PwShapeCount; ++s) {
    float dIn = shapeSignedDistance(s, 0.f, 0.f, 10.f);
    float dOut = shapeSignedDistance(s, 25.f, 25.f, 10.f);
    CHECK(std::isfinite(dIn) && dIn < 0.f);
    CHECK(std::isfinite(dOut) && dOut > 0.f);
    CHECK(std::isfinite(shapeSignedDistance(s, nan, 0.f, 10.f)));
    CHECK(std::isfinite(shapeSignedDistanceMorph(s, 3.f, -2.f, 10.f, 0.5f, 0.4f)));
    CHECK(std::fabs(shapeSignedDistanceMorph(s, 0.f, 0.f, 10.f, 1.f, 1.2f) - (-10.f)) < 0.01f);
  }
  CHECK(passwordShapeForIndex(0) == PwSquircle);
  CHECK(passwordShapeForIndex(1) == PwClover4Leaf);
  CHECK(passwordShapeForIndex(2) == PwRoundedDiamond);
  CHECK(passwordShapeForIndex(3) == PwSoftPill);
  CHECK(passwordShapeForIndex(4) == PwSquircle);
  CHECK(passwordShapeForIndex(-1) == PwSoftPill);

  const char *sampleLst =
      "! layout\n"
      "  us              English (US)\n"
      "  ru              Russian\n"
      "! variant\n"
      "  colemak         us: English (Colemak)\n";
  auto map = parseXkbBaseLst(sampleLst);
  CHECK(loadAndResolveXkbCode("English (US)", map) == "us");
  CHECK(loadAndResolveXkbCode("Russian", map) == "ru");
  CHECK(loadAndResolveXkbCode("English (Colemak)", map) == "us");
  CHECK(loadAndResolveXkbCode("Klingon", map) == "kl");
  CHECK(loadAndResolveXkbCode("", map) == "en");
}

static void testCursorEnv() {
  CursorEnvConfig c1 = resolveCursorEnv("Bibata-Modern-Ice", "FallbackTheme", "32", "48");
  CHECK(c1.theme == "Bibata-Modern-Ice" && c1.size == 32);

  CursorEnvConfig c2 = resolveCursorEnv("  ", "  Adwaita  ", "0", "36");
  CHECK(c2.theme == "Adwaita" && c2.size == 36);

  CursorEnvConfig c3 = resolveCursorEnv(nullptr, nullptr, "-10", "notanumber");
  CHECK(c3.theme.empty() && c3.size == 24);

  CursorEnvConfig c4 = resolveCursorEnv("T", nullptr, "999", nullptr);
  CHECK(c4.size == 128);
  CursorEnvConfig c5 = resolveCursorEnv("T", nullptr, "4", nullptr);
  CHECK(c5.size == 12);
}

static void testHyprWindowsAndScatter() {
  // Rounding option parsing & fallback
  CHECK(std::fabs(parseHyprlandRoundingOption(R"({"int":16})", 12.f) - 16.f) < 1e-4f);
  CHECK(std::fabs(parseHyprlandRoundingOption(R"({"float":8.5})", 12.f) - 8.5f) < 1e-4f);
  CHECK(std::fabs(parseHyprlandRoundingOption(R"({"int":999})", 12.f) - 64.f) < 1e-4f);
  CHECK(std::fabs(parseHyprlandRoundingOption("{bad", 12.f) - 12.f) < 1e-4f);
  CHECK(std::fabs(parseHyprlandRoundingOption("", 10.f) - 10.f) < 1e-4f);

  // Fail-safe malformed / empty JSON
  CHECK(parseHyprlandWindows("", "[]").empty());
  CHECK(parseHyprlandWindows("[]", "").empty());
  CHECK(parseHyprlandWindows("{bad", "[]").empty());
  CHECK(parseHyprlandWindows("[]", "{bad").empty());
  CHECK(parseHyprlandWindows("{}", "{}").empty());

  // Missing env var / traversal signature / nonexistent socket return cleanly without hanging
  {
    const char *oldXdg = std::getenv("XDG_RUNTIME_DIR");
    const char *oldSig = std::getenv("HYPRLAND_INSTANCE_SIGNATURE");
    std::string savedXdg = oldXdg ? oldXdg : "";
    std::string savedSig = oldSig ? oldSig : "";
    unsetenv("HYPRLAND_INSTANCE_SIGNATURE");
    CHECK(resolveHyprlandSocketPath().empty());
    CHECK(collectHyprlandWindows(10).empty());
    setenv("XDG_RUNTIME_DIR", "/tmp", 1);
    setenv("HYPRLAND_INSTANCE_SIGNATURE", "../evil", 1);
    CHECK(resolveHyprlandSocketPath().empty());
    setenv("HYPRLAND_INSTANCE_SIGNATURE", "a/b", 1);
    CHECK(resolveHyprlandSocketPath().empty());
    if (oldXdg)
      setenv("XDG_RUNTIME_DIR", savedXdg.c_str(), 1);
    else
      unsetenv("XDG_RUNTIME_DIR");
    if (oldSig)
      setenv("HYPRLAND_INSTANCE_SIGNATURE", savedSig.c_str(), 1);
    else
      unsetenv("HYPRLAND_INSTANCE_SIGNATURE");

    std::string resp;
    CHECK(!queryHyprlandSocket("/tmp/llock-definitely-missing-hypr.sock", "j/monitors",
                               9999999999LL, resp));
    CHECK(resp.empty());
  }

  // Multi-monitor parsing, transform swap, clamping, filtering, z-order, rounding
  const char *monitorsJson = R"([
    {"id":0,"name":"DP-1","x":0,"y":0,"width":1920,"height":1080,"scale":1.0,"transform":0,
     "disabled":false,"activeWorkspace":{"id":1},"specialWorkspace":{"id":-99,"name":"special:term"}},
    {"id":1,"name":"HDMI-A-1","x":1920,"y":0,"width":1500,"height":2400,"scale":1.25,"transform":1,
     "disabled":false,"activeWorkspace":{"id":2},"specialWorkspace":{"id":0,"name":""}},
    {"id":2,"name":"DP-2","x":4000,"y":0,"width":1920,"height":1080,"scale":1.0,"transform":0,
     "disabled":true,"activeWorkspace":{"id":3},"specialWorkspace":{"id":0,"name":""}}
  ])";
  const char *clientsJson = R"([
    {"mapped":true,"hidden":false,"at":[0,0],"size":[960,1080],"workspace":{"id":1},
     "floating":false,"fullscreen":0,"focusHistoryID":2},
    {"mapped":true,"hidden":false,"at":[960,0],"size":[960,1080],"workspace":{"id":1},
     "floating":false,"fullscreen":0,"focusHistoryID":1},
    {"mapped":true,"hidden":false,"at":[300,200],"size":[500,400],"workspace":{"id":1},
     "floating":true,"fullscreen":0,"focusHistoryID":3},
    {"mapped":true,"hidden":false,"at":[1200,400],"size":[400,300],"workspace":{"id":1},
     "floating":true,"fullscreen":0,"focusHistoryID":0},
    {"mapped":true,"hidden":false,"at":[400,100],"size":[1100,800],"workspace":{"id":-99},
     "floating":true,"fullscreen":0,"focusHistoryID":5},
    {"mapped":false,"hidden":false,"at":[10,10],"size":[200,200],"workspace":{"id":1},
     "floating":false,"fullscreen":0,"focusHistoryID":0},
    {"mapped":true,"hidden":true,"at":[10,10],"size":[200,200],"workspace":{"id":1},
     "floating":false,"fullscreen":0,"focusHistoryID":0},
    {"mapped":true,"hidden":false,"at":[10,10],"size":[0,200],"workspace":{"id":1},
     "floating":false,"fullscreen":0,"focusHistoryID":0},
    {"mapped":true,"hidden":false,"at":[10,10],"size":[200,200],"workspace":{"id":5},
     "floating":false,"fullscreen":0,"focusHistoryID":0},
    {"mapped":true,"hidden":false,"at":[1820,-50],"size":[500,400],"workspace":{"id":2},
     "floating":true,"fullscreen":0,"focusHistoryID":1},
    {"mapped":true,"hidden":false,"at":[1920,0],"size":[1920,1200],"workspace":{"id":2},
     "floating":false,"fullscreen":2,"focusHistoryID":0}
  ])";
  auto parsed = parseHyprlandWindows(monitorsJson, clientsJson, 14.f);
  CHECK(parsed.size() == 2); // disabled DP-2 skipped
  CHECK(parsed[0].name == "DP-1");
  CHECK(parsed[1].name == "HDMI-A-1");
  CHECK(std::fabs(parsed[1].monW - 1920.f) < 0.5f && std::fabs(parsed[1].monH - 1200.f) < 0.5f);

  // DP-1: 2 tiled + 2 floating + 1 special = 5 windows, sorted back-to-front
  const auto &dp = parsed[0].windows;
  CHECK(dp.size() == 5);
  CHECK(!dp[0].floating && !dp[0].specialWorkspace && dp[0].focusHistoryId == 2);
  CHECK(!dp[1].floating && !dp[1].specialWorkspace && dp[1].focusHistoryId == 1);
  CHECK(dp[2].floating && !dp[2].specialWorkspace && dp[2].focusHistoryId == 3);
  CHECK(dp[3].floating && !dp[3].specialWorkspace && dp[3].focusHistoryId == 0);
  CHECK(dp[4].specialWorkspace && dp[4].focusHistoryId == 5);
  // Left tiled window scatters left, right tiled window scatters right
  CHECK(dp[0].dirX < -0.9f && std::fabs(dp[0].dirY) < 0.2f);
  CHECK(dp[1].dirX > 0.9f && std::fabs(dp[1].dirY) < 0.2f);
  CHECK(std::fabs(dp[0].cornerRadiusLogical - 14.f) < 1e-4f);

  // HDMI-A-1: clamped partial window + fullscreen window
  const auto &hd = parsed[1].windows;
  CHECK(hd.size() == 2);
  // Back window is fullscreen (not floating), front is clamped floating window
  CHECK(hd[0].fullscreen && hd[0].cornerRadiusLogical == 0.f);
  CHECK(hd[0].centered && std::fabs(hd[0].dirX) < 1e-5f && std::fabs(hd[0].dirY - 1.f) < 1e-5f);
  CHECK(std::fabs(hd[0].travelFrac - 0.10f) < 1e-5f);
  CHECK(std::fabs(hd[0].targetScale - 0.90f) < 1e-5f);
  CHECK(std::fabs(hd[1].u0 - 0.f) < 1e-5f && std::fabs(hd[1].v0 - 0.f) < 1e-5f);
  CHECK(std::fabs(hd[1].u1 - (400.f / 1920.f)) < 1e-4f);
  CHECK(std::fabs(hd[1].v1 - (350.f / 1200.f)) < 1e-4f);

  // Scatter direction bias for top/bottom/centered windows
  {
    const char *dirMon = R"([{"id":0,"name":"eDP-1","x":0,"y":0,"width":1000,"height":1000,
      "scale":1.0,"transform":0,"activeWorkspace":{"id":1}}])";
    const char *dirClients = R"([
      {"mapped":true,"hidden":false,"at":[400,0],"size":[200,200],"workspace":{"id":1},"focusHistoryID":3},
      {"mapped":true,"hidden":false,"at":[400,800],"size":[200,200],"workspace":{"id":1},"focusHistoryID":2},
      {"mapped":true,"hidden":false,"at":[460,460],"size":[80,80],"workspace":{"id":1},"focusHistoryID":1},
      {"mapped":true,"hidden":false,"at":[0,0],"size":[400,300],"workspace":{"id":1},"focusHistoryID":0}
    ])";
    auto dp2 = parseHyprlandWindows(dirMon, dirClients, 12.f);
    CHECK(dp2.size() == 1 && dp2[0].windows.size() == 4);
    CHECK(dp2[0].windows[0].dirY < -0.9f); // top
    CHECK(dp2[0].windows[1].dirY > 0.9f);  // bottom
    CHECK(dp2[0].windows[2].centered && std::fabs(dp2[0].windows[2].dirX) < 1e-5f &&
          std::fabs(dp2[0].windows[2].dirY - 1.f) < 1e-5f); // centered fallback
    CHECK(dp2[0].windows[3].dirX < -0.4f && dp2[0].windows[3].dirY < -0.8f &&
          std::fabs(dp2[0].windows[3].dirY) > std::fabs(dp2[0].windows[3].dirX)); // top-left quadrant (vertical-dominant)
  }

  // Cap at kMaxScatterWindows keeping top-most windows (focusHistoryID 0 preserved)
  {
    const char *capMon = R"([{"id":0,"name":"DP-1","x":0,"y":0,"width":1920,"height":1080,
      "scale":1.0,"transform":0,"activeWorkspace":{"id":1}}])";
    std::string capClients = "[";
    for (int i = 0; i < 40; ++i) {
      if (i > 0)
        capClients += ",";
      capClients += R"({"mapped":true,"hidden":false,"at":[100,100],"size":[400,300],)"
                    R"("workspace":{"id":1},"floating":false,"focusHistoryID":)" +
                    std::to_string(i) + "}";
    }
    capClients += "]";
    auto capped = parseHyprlandWindows(capMon, capClients, 12.f);
    CHECK(capped.size() == 1 && capped[0].windows.size() == size_t(kMaxScatterWindows));
    CHECK(capped[0].windows.back().focusHistoryId == 0);
    CHECK(capped[0].windows.front().focusHistoryId == kMaxScatterWindows - 1);
  }

  // Scatter transform interpolation: t=0 identity, mid-enter, t=1 faded, fade complete at 240ms
  {
    const WindowSlice &w = dp[0]; // left tiled window on 1920x1080
    ScatterTransform t0 = evalWindowScatterAtT(w, 0.f, 1920.f, 1080.f, 1.f);
    CHECK(std::fabs(t0.offsetX) < 1e-5f && std::fabs(t0.offsetY) < 1e-5f);
    CHECK(std::fabs(t0.scale - 1.f) < 1e-5f && std::fabs(t0.alpha - 1.f) < 1e-5f);
    CHECK(std::fabs(t0.x - 0.f) < 1e-3f && std::fabs(t0.y - 0.f) < 1e-3f);
    CHECK(std::fabs(t0.w - 960.f) < 1e-3f && std::fabs(t0.h - 1080.f) < 1e-3f);

    ScatterTransform tm = evalWindowScatterAtT(w, 0.5f, 1920.f, 1080.f, 1.f);
    CHECK(tm.offsetX < -10.f && tm.scale < 1.f && tm.scale > w.targetScale);
    CHECK(tm.alpha > 0.f && tm.alpha < 1.f);

    ScatterTransform t1 = evalWindowScatterAtT(w, 1.f, 1920.f, 1080.f, 1.f);
    CHECK(t1.alpha < 1e-5f);
    CHECK(std::fabs(t1.scale - w.targetScale) < 1e-4f);
    CHECK(t1.offsetX < -300.f);

    ScatterTransform tFade = evalWindowScatter(w, kScatterFadeDurationSec, false, 0.f,
                                               1920.f, 1080.f, 1.f);
    CHECK(tFade.alpha < 1e-5f);

    // Exit reverse from settled -> pixel-exact identity at exitProgress=1
    ScatterTransform ex0 = evalWindowScatter(w, kScatterEnterDurationSec, true, 0.f,
                                             1920.f, 1080.f, 1.f);
    CHECK(ex0.alpha < 1e-5f && std::fabs(ex0.offsetX - t1.offsetX) < 1e-3f);
    ScatterTransform exMid = evalWindowScatter(w, kScatterEnterDurationSec, true, 0.5f,
                                               1920.f, 1080.f, 1.f);
    CHECK(exMid.alpha > 0.05f && exMid.alpha < 0.95f && exMid.offsetX > ex0.offsetX &&
          exMid.offsetX < 0.f);
    ScatterTransform ex1 = evalWindowScatter(w, kScatterEnterDurationSec, true, 1.f,
                                             1920.f, 1080.f, 1.f);
    CHECK(std::fabs(ex1.offsetX) < 1e-5f && std::fabs(ex1.offsetY) < 1e-5f);
    CHECK(std::fabs(ex1.scale - 1.f) < 1e-5f && std::fabs(ex1.alpha - 1.f) < 1e-5f);
    CHECK(std::fabs(ex1.x - 0.f) < 1e-3f && std::fabs(ex1.w - 960.f) < 1e-3f);

    // Mid-enter unlock reversal is continuous at exitProgress=0 and exact at 1
    ScatterTransform midEnter = evalWindowScatter(w, 0.100f, false, 0.f, 1920.f, 1080.f, 1.f);
    ScatterTransform midExit0 = evalWindowScatter(w, 0.100f, true, 0.f, 1920.f, 1080.f, 1.f);
    CHECK(std::fabs(midEnter.offsetX - midExit0.offsetX) < 1e-4f);
    CHECK(std::fabs(midEnter.alpha - midExit0.alpha) < 1e-4f);
    CHECK(std::fabs(midEnter.scale - midExit0.scale) < 1e-4f);
    ScatterTransform midExit1 = evalWindowScatter(w, 0.100f, true, 1.f, 1920.f, 1080.f, 1.f);
    CHECK(std::fabs(midExit1.offsetX) < 1e-5f && std::fabs(midExit1.alpha - 1.f) < 1e-5f);
  }
}

static void testParallelHandoffStateMachine() {
  // Fast-path fallback when no panels respond, layer-shell missing, or no outputs
  {
    LockHandoffState h;
    CHECK(h.enter(10.0, false, true, true) == LockPhase::SessionLocked);
    CHECK(h.nextDeadline() < 0.0);
    CHECK(!h.shouldBeginSessionLockHandoff(20.0));
    CHECK(h.onAuthVerified(11.0, false, true, true, true) == LockPhase::UnlockingDirect);
    h.onExitCompleted();
    CHECK(h.phase() == LockPhase::Done);

    LockHandoffState h2;
    CHECK(h2.enter(10.0, true, false, true) == LockPhase::SessionLocked);
    CHECK(h2.onAuthVerified(11.0, true, false, true, true) == LockPhase::UnlockingDirect);

    LockHandoffState h3;
    CHECK(h3.enter(10.0, true, true, false) == LockPhase::SessionLocked);
    CHECK(h3.onAuthVerified(11.0, true, true, false, true) == LockPhase::UnlockingDirect);
  }

  // Parallel TOP -> ext-session-lock-v1 handoff preserves Scene progress, password slots, and verifying_
  {
    LockConfig cfg;
    cfg.blurEnable = true;
    Scene sc(cfg);
    LockHandoffState h;
    const double t0 = 10.0;
    CHECK(h.enter(t0, true, true, true) == LockPhase::PreLockTop);
    CHECK(std::fabs(h.nextDeadline() - (t0 + LockHandoffState::kPreLockHandoffSec)) < 1e-9);
    sc.start(t0);

    auto stepTo = [&](double &cur, double target) {
      while (cur + 1e-6 < target) {
        cur = std::min(target, cur + 0.010);
        sc.advance(cur);
      }
    };

    double cur = t0;
    stepTo(cur, t0 + 0.050);
    CHECK(sc.enterElapsedSec() > 0.045f);
    sc.typed(cur);
    sc.typed(cur);
    sc.typed(cur);
    CHECK(sc.liveCount() == 3);

    stepTo(cur, t0 + 0.150);
    sc.submit(cur);
    CHECK(sc.verifying());

    stepTo(cur, t0 + 0.219);
    CHECK(!h.shouldBeginSessionLockHandoff(cur));
    stepTo(cur, t0 + 0.220);
    CHECK(h.shouldBeginSessionLockHandoff(cur));

    const float enterAt220 = sc.enterElapsedSec();
    const float blurAt220 = sc.blurAmount();
    const float clockAt220 = sc.clockAlpha();
    const float tbAt220 = sc.toolbarOpacity();
    CHECK(enterAt220 > 0.215f && enterAt220 < 0.225f);

    h.beginSessionLockHandoff(cur);
    CHECK(h.phase() == LockPhase::HandoffToSessionLock);
    CHECK(!h.shouldBeginSessionLockHandoff(cur + 1.0));
    CHECK(std::fabs(h.nextDeadline() - (cur + LockHandoffState::kLockHandoffSafetySec)) < 1e-9);

    // Do NOT call sc.start() again across the handoff boundary.
    stepTo(cur, t0 + 0.236);
    CHECK(sc.enterElapsedSec() > enterAt220);
    CHECK(sc.blurAmount() + 1e-5f >= blurAt220);
    CHECK(sc.clockAlpha() + 1e-5f >= clockAt220);
    CHECK(sc.toolbarOpacity() + 1e-5f >= tbAt220);
    CHECK(sc.liveCount() == 3);
    CHECK(sc.verifying());

    stepTo(cur, t0 + 0.450);
    CHECK(sc.enterElapsedSec() >= Scene::kEnterDurationSec - 1e-4f);
    CHECK(sc.liveCount() == 3);
    CHECK(sc.verifying());

    h.onAllLockSurfacesCommitted();
    CHECK(h.phase() == LockPhase::SessionLocked);
    CHECK(h.nextDeadline() < 0.0);

    // Parallel unlock happy path
    const double t1 = 20.0;
    CHECK(h.onAuthVerified(t1, true, true, true, true) == LockPhase::PostUnlockPrepare);
    CHECK(std::fabs(h.nextDeadline() - (t1 + LockHandoffState::kUnlockPrepareTimeoutSec)) < 1e-9);
    CHECK(!h.shouldFallbackUnlockPrepare(t1 + 0.079));
    h.onPostUnlockTopActivated();
    CHECK(h.phase() == LockPhase::PostUnlockTop);
    CHECK(h.nextDeadline() < 0.0);
    sc.authResult(true, t1 + 0.005);
    CHECK(sc.unlocking());
    double ucur = t1 + 0.005;
    stepTo(ucur, t1 + 0.005 + Scene::kUnlockDurationSec + 0.010);
    CHECK(sc.unlockFinished());
    h.onExitCompleted();
    CHECK(h.phase() == LockPhase::Done);
  }

  // Fail-closed error during PreLockTop & safety deadline during handoff
  {
    LockHandoffState h;
    const double t0 = 5.0;
    CHECK(h.enter(t0, true, true, true) == LockPhase::PreLockTop);
    h.onPreLockError(t0 + 0.025);
    CHECK(h.phase() == LockPhase::HandoffToSessionLock);
    CHECK(!h.shouldForceCompleteLockHandoff(t0 + 0.524));
    CHECK(h.shouldForceCompleteLockHandoff(t0 + 0.525));
    h.onAllLockSurfacesCommitted();
    CHECK(h.phase() == LockPhase::SessionLocked);
  }

  // Parallel unlock prepare timeout falls back to direct unlock
  {
    LockHandoffState h;
    CHECK(h.enter(1.0, true, true, true) == LockPhase::PreLockTop);
    h.beginSessionLockHandoff(1.220);
    h.onAllLockSurfacesCommitted();
    const double t1 = 3.0;
    CHECK(h.onAuthVerified(t1, true, true, true, true) == LockPhase::PostUnlockPrepare);
    CHECK(h.shouldFallbackUnlockPrepare(t1 + LockHandoffState::kUnlockPrepareTimeoutSec));
    h.fallbackUnlockPrepareToDirect();
    CHECK(h.phase() == LockPhase::UnlockingDirect);
    h.onExitCompleted();
    CHECK(h.phase() == LockPhase::Done);
  }

  // Early auth during PreLockTop (before ext-session-lock-v1 acquired)
  {
    LockHandoffState h;
    CHECK(h.enter(2.0, true, true, true) == LockPhase::PreLockTop);
    CHECK(h.onAuthVerified(2.100, true, true, true, false) == LockPhase::PostUnlockTop);
    CHECK(h.nextDeadline() < 0.0);
    h.onExitCompleted();
    CHECK(h.phase() == LockPhase::Done);
  }
}

int main() {
  testJsonAndConfig();
  testCursorEnv();
  testHyprWindowsAndScatter();
  testParallelHandoffStateMachine();
  testMotionAndScene();
  testResponsiveLayouts();
  testPasswordBuffer();
  testNotificationsAndIcons();
  testShapesAndXkb();
  if (failures == 0)
    std::puts("all tests passed");
  return failures ? 1 : 0;
}
