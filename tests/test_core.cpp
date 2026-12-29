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
#include <string>
#include <unistd.h>

#include "clock_presets.h"
#include "config.h"
#include "json.h"
#include "layout.h"
#include "notifications.h"
#include "password_buf.h"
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
  CHECK(parseJson(R"({"clock":{"style":"cookie","size":1.5,"x":[1,2]},"a":true})", j));
  CHECK(j.str("clock.style", "") == "cookie");
  CHECK(std::fabs(j.num("clock.size", 0) - 1.5) < 1e-9);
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
    doc.ensurePath("background.blur.radius") = Json::makeNum(75.0);
    doc.ensurePath("background.veilOpacity") = Json::makeNum(0.35);
    doc.ensurePath("note") = Json::makeStr("a\"b\\c\nd\t\x01");
    doc.ensurePath("scalar") = Json::makeNum(42.0);
    // Replacing non-object intermediate key with an object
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
    CHECK(std::fabs(round.num("background.blur.radius", 0.0) - 75.0) < 1e-9);
    CHECK(std::fabs(round.num("background.veilOpacity", 0.0) - 0.35) < 1e-9);
    CHECK(round.str("note", "") == "a\"b\\c\nd\t\x01");
    CHECK(round.boolean("scalar.nested", false));
    CHECK(round.path("clock.badFloat") && round.path("clock.badFloat")->type == Json::Null);
    CHECK(txt.find("75,") == std::string::npos);
    CHECK(txt.find("0,35") == std::string::npos);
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

  // Config clamping + retaining last valid state on corrupt reload
  LockConfig cfg;
  cfg.clockStyle = ClockStyle::Digital;
  cfg.cookie.sides = 9;
  CHECK(!parseConfigJson("{bad json", cfg));
  CHECK(cfg.clockStyle == ClockStyle::Digital && cfg.cookie.sides == 9);
  CHECK(!parseConfigJson("[1,2,3]", cfg));
  CHECK(cfg.clockStyle == ClockStyle::Digital);

  CHECK(parseConfigJson(R"({
    "clock":{"style":"cookie","cookie":{"sides":999,"dialNumberStyle":"bogus"},
             "digital":{"preset":"nonexistent_preset","size":"huge","colorRole":"neon"}},
    "background":{"blur":{"enable":true,"radius":500,"extraZoom":-2},"veilOpacity":5.0},
    "input":{"idleTimeout":0}
  })", cfg));
  CHECK(cfg.clockStyle == ClockStyle::Cookie);
  CHECK(cfg.cookie.sides == 40);
  CHECK(cfg.cookie.dialNumberStyle == "full"); // rejected bogus enum
  CHECK(cfg.digital.preset == kDefaultDigitalPresetId);
  CHECK(cfg.digital.size == "medium");
  CHECK(cfg.digital.colorRole == "on_surface");
  CHECK(cfg.clockColorRole == "on_surface");
  CHECK(cfg.blurRadius == 100.f);
  // Legacy per-config blur radius is ignored in favor of one tuned Dual-Kawase radius.
  {
    LockConfig legacyBlur;
    CHECK(parseConfigJson(R"({"background":{"blur":{"enable":true,"radius":0,"extraZoom":1.2}}})",
                          legacyBlur));
    CHECK(legacyBlur.blurEnable);
    CHECK(legacyBlur.blurRadius == 100.f);
    CHECK(std::fabs(legacyBlur.extraZoom - 1.2f) < 1e-4f);

    LockConfig numericBlur;
    CHECK(parseConfigJson(R"({"background":{"blur":0}})", numericBlur));
    CHECK(!numericBlur.blurEnable);
    CHECK(numericBlur.blurRadius == 100.f);

    LockConfig disabledBlur;
    CHECK(parseConfigJson(R"({"background":{"blur":{"enable":false,"radius":100}}})",
                          disabledBlur));
    CHECK(!disabledBlur.blurEnable);
  }
  CHECK(cfg.extraZoom == 1.f);
  CHECK(cfg.veilOpacity == 0.9f);
  CHECK(cfg.idleTimeoutSec == 2.0);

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
    std::string json = std::string(R"({"clock":{"style":"digital","digital":{"preset":")") +
                       presets[i].id +
                       R"(","size":"large","colorRole":"primary","showDate":false,"animateChange":false}}})";
    CHECK(parseConfigJson(json, pc));
    CHECK(pc.digital.preset == presets[i].id);
    CHECK(pc.digital.size == "large");
    CHECK(pc.digital.colorRole == "primary");
    CHECK(pc.clockColorRole == "primary");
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
  CHECK(std::fabs(digitalSizeMultiplier("small") - 0.78f) < 1e-5f);
  CHECK(std::fabs(digitalSizeMultiplier("medium") - 1.00f) < 1e-5f);
  CHECK(std::fabs(digitalSizeMultiplier("large") - 1.28f) < 1e-5f);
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
    CHECK(parseConfigJson(R"({"clock":{"style":"digital","digital":{"vertical":false,"font":{"size":60}}}})", leg));
    CHECK(leg.digital.preset == "clean_geometric");
    CHECK(leg.digital.size == "small");

    LockConfig leg2;
    CHECK(parseConfigJson(R"({"clock":{"style":"digital","digital":{"vertical":true,"font":{"size":150}}}})", leg2));
    CHECK(leg2.digital.preset == "stacked_bold");
    CHECK(leg2.digital.size == "large");
  }

  // loadConfigSafe / loadPaletteSafe with temp XDG dirs
  std::string tmpRoot =
      (fs::temp_directory_path() / ("llock-cfg-test-" + std::to_string(getpid()))).string();
  fs::remove_all(tmpRoot);
  fs::create_directories(tmpRoot + "/cfg/logical");
  fs::create_directories(tmpRoot + "/state/logical");
  setenv("XDG_CONFIG_HOME", (tmpRoot + "/cfg").c_str(), 1);
  setenv("XDG_STATE_HOME", (tmpRoot + "/state").c_str(), 1);
  {
    std::ofstream f(tmpRoot + "/cfg/logical/lock.json");
    f << R"({"clock":{"style":"digital","cookie":{"sides":7}}})";
  }
  {
    std::ofstream f(tmpRoot + "/state/logical/colors.json");
    f << R"({"primary":"#112233","surface":"#010203"})";
  }
  LockConfig loaded;
  CHECK(loadConfigSafe(loaded) && loaded.clockStyle == ClockStyle::Digital &&
        loaded.cookie.sides == 7);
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
  CHECK(loaded.clockStyle == ClockStyle::Digital && loaded.cookie.sides == 7);
  CHECK(!loadPaletteSafe(loadedPal));
  CHECK(loadedPal.primary.b > 0.15f);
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

  // Password dots: juicy M3 shape pops to ~1.15x of its 1.75x-resting base
  // (~16u peak / ~14u held), holds, then SDF-morphs & shrinks to an airy ~8u dot.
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
    // Death shrinks and fades to zero.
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

  // Scene full lifecycle + rapid Backspace+type pos stability + idle settling
  LockConfig cfg;
  cfg.cookie.constantlyRotate = false;
  Scene sc(cfg);
  double t = 100.0;
  sc.start(t);
  CHECK(sc.active());
  // Enter frame 0: sharp captured desktop at 1:1, no blur/scrim, UI hidden
  // (clock 0.93 @ +26u, toolbar 0 @ +32u until its +40ms stagger).
  CHECK(sc.entering());
  CHECK(sc.blurAmount() < 0.0001f && sc.scrimAlpha() < 0.0001f);
  CHECK(sc.clockAlpha() < 0.0001f && sc.toolbarOpacity() < 0.0001f);
  CHECK(std::fabs(sc.clockScale() - Scene::kEnterClockScale) < 0.0001f);
  CHECK(std::fabs(sc.clockOffsetY() - Scene::kEnterClockOffsetPx) < 0.01f);
  CHECK(std::fabs(sc.toolbarOffsetY() - Scene::kEnterToolbarOffsetPx) < 0.01f);
  CHECK(std::fabs(sc.wallpaperMix()) < 0.0001f);
  CHECK(std::fabs(sc.wallpaperScale() - 1.f) < 0.0001f);
  CHECK(std::fabs(sc.wallpaperAlpha() - 1.f) < 0.0001f);
  CHECK(std::fabs(sc.zoom() - 1.f) < 0.0001f);
  t += 1.0 / 60.0;
  sc.advance(t);
  CHECK(sc.enterProgress() > 0.f && sc.enterProgress() < 1.f);
  CHECK(sc.blurAmount() > 0.f && sc.blurAmount() < 1.f);
  CHECK(sc.scrimAlpha() > 0.f && sc.scrimAlpha() < cfg.veilOpacity);
  CHECK(sc.clockAlpha() > 0.f && sc.clockAlpha() < 1.f);
  CHECK(std::fabs(sc.clockAlpha() - sc.blurAmount()) < 1e-4f); // shared timeline
  CHECK(sc.toolbarOpacity() < 0.0001f); // +40ms stagger
  CHECK(sc.clockOffsetY() < Scene::kEnterClockOffsetPx && sc.clockOffsetY() > 0.f);
  CHECK(sc.clockScale() > Scene::kEnterClockScale && sc.clockScale() < 1.05f);
  CHECK(std::fabs(sc.toolbarOffsetY() - Scene::kEnterToolbarOffsetPx) < 0.01f);
  CHECK(std::fabs(sc.wallpaperScale() - 1.f) < 0.0001f);
  runFor(sc, t, 0.14);
  CHECK(sc.enterProgress() > 0.25f && sc.enterProgress() < 0.85f);
  CHECK(sc.blurAmount() > 0.25f && sc.blurAmount() < 0.95f);
  CHECK(sc.clockAlpha() > 0.2f && sc.clockAlpha() < 0.99f);
  CHECK(sc.toolbarOpacity() > 0.1f && sc.toolbarOpacity() < 0.99f);
  CHECK(sc.toolbarOffsetY() >= 0.f && sc.toolbarOffsetY() < Scene::kEnterToolbarOffsetPx);
  CHECK(sc.wallpaperMix() > 0.f && sc.wallpaperMix() < 1.f);
  runFor(sc, t, 2.0);
  CHECK(!sc.active() && !sc.entering()); // zero idle wakeups
  CHECK(std::fabs(sc.enterProgress() - 1.f) < 0.001f);
  CHECK(std::fabs(sc.wallpaperMix() - 1.f) < 0.001f);
  CHECK(std::fabs(sc.wallpaperScale() - 1.f) < 0.001f);
  CHECK(std::fabs(sc.blurAmount() - 1.f) < 0.01f);
  CHECK(std::fabs(sc.scrimAlpha() - cfg.veilOpacity) < 0.01f);
  CHECK(std::fabs(sc.clockAlpha() - 1.f) < 0.01f);
  CHECK(std::fabs(sc.toolbarOpacity() - 1.f) < 0.01f);
  CHECK(std::fabs(sc.clockScale() - 1.f) < 0.005f);
  CHECK(std::fabs(sc.clockOffsetY()) < 0.05f && std::fabs(sc.toolbarOffsetY()) < 0.05f);
  CHECK(std::fabs(sc.zoom() - 1.f) < 0.001f);
  CHECK(Scene::kEnterDurationSec >= 0.380f && Scene::kEnterDurationSec <= 0.420f);
  CHECK(Scene::kExitDurationSec >= 0.280f && Scene::kExitDurationSec <= 0.320f);

  // Enter ramps continuously frame-by-frame (no single-frame blur/scrim pop)
  // and frame callbacks stay active for the full enter duration.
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
        CHECK(en.blurAmount() - prevBlur < 0.12f);
        CHECK(en.scrimAlpha() - prevScrim < 0.12f * cfg.veilOpacity);
        CHECK(en.wallpaperMix() - prevMix < 0.09f);
        CHECK(std::fabs(en.zoom() - 1.f) < 1e-6f);
        CHECK(std::fabs(en.wallpaperScale() - 1.f) < 1e-6f);
      }
      prevBlur = en.blurAmount();
      prevScrim = en.scrimAlpha();
      prevMix = en.wallpaperMix();
    }
    CHECK(activeEnterFrames >= 22 && activeEnterFrames <= 26); // ~400ms at 60Hz
    runFor(en, et, 2.0);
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
  // Dynamic pill width springs wider with more dots then contracts on Backspace.
  for (int i = 0; i < 5; ++i)
    sc.typed(t);
  runFor(sc, t, 0.6);
  CHECK(sc.pillWidth() > basePillW + 10.f);
  const float widePillW = sc.pillWidth();
  sc.backspace(t);
  sc.backspace(t);
  runFor(sc, t, 0.8);
  CHECK(sc.pillWidth() < widePillW - 10.f);
  // Dot spawns settle into clean circles after the expressive hold/morph.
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
    CHECK(std::fabs(re.groupStartX() - startBefore) < 0.01f); // spring, not jump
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
    CHECK(std::fabs(re.groupStartX() + Scene::kCharSize * 0.5f -
                    re.pillWidth() * 0.5f) < 0.25f);
  }

  // Fast typing keeps independent timers on every dot (earlier dots morph
  // while newly typed dots are still in their expressive hold).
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

  // Unlock exit: ~300ms shared ease-in-out timeline melts blur/scrim/UI back
  // into the sharp captured desktop (clock 1.0->0.96 & 0->-14u, toolbar
  // 0->+20u), then active stops exactly as unlock progress reaches 1.0.
  {
    Scene ex(cfg);
    double te = 50.0;
    ex.start(te);
    runFor(ex, te, 1.0);
    CHECK(!ex.active());
    CHECK(std::fabs(ex.clockScale() - 1.f) < 0.005f);
    CHECK(std::fabs(ex.toolbarScale() - 1.f) < 0.001f);
    CHECK(std::fabs(ex.clockOffsetY()) < 0.1f);
    CHECK(std::fabs(ex.toolbarOffsetY()) < 0.1f);
    CHECK(std::fabs(ex.wallpaperMix() - 1.f) < 0.001f);
    ex.authResult(true, te);
    CHECK(ex.unlocking() && !ex.unlockFinished() && ex.active());
    runFor(ex, te, 0.12);
    CHECK(!ex.unlockFinished() && ex.active()); // callbacks stay active mid-exit
    CHECK(ex.clockAlpha() > 0.05f && ex.clockAlpha() < 0.95f);
    CHECK(ex.toolbarOpacity() > 0.05f && ex.toolbarOpacity() < 0.95f);
    CHECK(std::fabs(ex.clockAlpha() - ex.blurAmount()) < 1e-4f); // shared timeline
    CHECK(ex.clockOffsetY() < -0.5f && ex.clockOffsetY() >= Scene::kExitClockOffsetPx);
    CHECK(ex.toolbarOffsetY() > 0.5f && ex.toolbarOffsetY() <= Scene::kExitToolbarOffsetPx);
    CHECK(ex.clockScale() < 1.f && ex.clockScale() > Scene::kExitClockScale);
    CHECK(std::fabs(ex.toolbarScale() - 1.f) < 0.001f);
    CHECK(ex.blurAmount() > 0.f && ex.blurAmount() < 1.f);
    CHECK(ex.scrimAlpha() > 0.f && ex.scrimAlpha() < cfg.veilOpacity);
    CHECK(ex.wallpaperMix() > 0.f && ex.wallpaperMix() < 1.f);
    CHECK(std::fabs(ex.zoom() - 1.f) < 0.0001f);
    CHECK(std::fabs(ex.wallpaperScale() - 1.f) < 0.0001f);
    runFor(ex, te, 0.10);
    CHECK(!ex.unlockFinished() && ex.active()); // still active near progress 1.0
    CHECK(std::fabs(ex.clockOffsetY() - Scene::kExitClockOffsetPx) < 3.f);
    CHECK(std::fabs(ex.toolbarOffsetY() - Scene::kExitToolbarOffsetPx) < 3.f);
    runFor(ex, te, 0.10);
    CHECK(ex.unlockFinished());
    CHECK(!ex.active()); // exits immediately and leaves no idle work
    CHECK(ex.clockAlpha() < 0.01f && ex.toolbarOpacity() < 0.01f);
    CHECK(ex.blurAmount() < 0.01f && ex.scrimAlpha() < 0.01f);
    CHECK(std::fabs(ex.clockOffsetY() - Scene::kExitClockOffsetPx) < 0.05f);
    CHECK(std::fabs(ex.toolbarOffsetY() - Scene::kExitToolbarOffsetPx) < 0.05f);
    CHECK(std::fabs(ex.clockScale() - Scene::kExitClockScale) < 0.01f);
    CHECK(std::fabs(ex.toolbarScale() - 1.f) < 0.001f);
    CHECK(ex.wallpaperMix() < 0.001f);
    CHECK(std::fabs(ex.wallpaperScale() - 1.f) < 0.0001f);
    CHECK(std::fabs(ex.zoom() - 1.f) < 0.0001f);
  }

  // Unlock exit stays active from PAM success through the full ~300ms fade,
  // with monotonic per-frame blur melt and zero idle work immediately after.
  {
    Scene ex(cfg);
    double te = 400.0;
    ex.start(te);
    runFor(ex, te, 1.0);
    ex.authResult(true, te);
    float prevBlur = ex.blurAmount();
    float prevScrim = ex.scrimAlpha();
    float prevMix = ex.wallpaperMix();
    for (int i = 0; i < 17; ++i) {
      te += 1.0 / 60.0;
      ex.advance(te);
      CHECK(ex.unlocking() && !ex.unlockFinished() && ex.active());
      CHECK(ex.blurAmount() <= prevBlur + 1e-4f);
      CHECK(ex.scrimAlpha() <= prevScrim + 1e-4f);
      CHECK(ex.wallpaperMix() <= prevMix + 1e-4f);
      CHECK(prevBlur - ex.blurAmount() < 0.10f);
      CHECK(prevScrim - ex.scrimAlpha() < 0.10f * cfg.veilOpacity);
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
    CHECK(ex.clockAlpha() < 0.001f && ex.toolbarOpacity() < 0.001f);
    CHECK(ex.blurAmount() < 0.001f && ex.scrimAlpha() < 0.001f);
  }

  // Unlock completes cleanly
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
      {640, 480, 1.0f, 2000},  // extreme long username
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

  // Responsive unit matches dialed-down ii/ logical proportions
  CHECK(std::fabs(responsiveUnit(1920.f, 1080.f) - 0.88f) < 0.005f);
  CHECK(responsiveUnit(3440.f, 1440.f) < 1.02f && responsiveUnit(3440.f, 1440.f) > 0.98f);
  CHECK(responsiveUnit(1080.f, 1920.f) < 0.90f);
  CHECK(std::fabs(responsiveUnit(640.f, 480.f) - 0.50f) < 0.005f);

  // No right island when showPower == false and no battery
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
  CHECK(pw.appendUtf8("\xC3\xA9", 2));         // é
  CHECK(pw.appendUtf8("\xD0\x94", 2));         // Д
  CHECK(pw.appendUtf8("\xF0\x9F\x94\x92", 4)); // 🔒
  CHECK(pw.charCount() == 4 && pw.size() == 9);
  CHECK(pw.popUtf8() && pw.charCount() == 3 && pw.size() == 5);
  CHECK(!pw.appendUtf8("x\0y", 3)); // embedded NUL rejected

  const char *raw = pw.data();
  pw.wipe();
  CHECK(pw.empty() && pw.size() == 0);
  for (size_t i = 0; i <= PasswordBuffer::kMaxBytes; ++i)
    CHECK(raw[i] == '\0');

  // Strict length cap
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

  // UTF-8 & control char sanitization + monogram extraction
  CHECK(sanitizeUtf8SingleLine("  Hello\x1b[31m\nWorld  ", 128) == "Hello [31m World");
  CHECK(sanitizeUtf8SingleLine(std::string(10000, 'X'), 128).size() == 128);
  CHECK(sanitizeUtf8SingleLine("bad\xFF\xFE\x80ok", 128).find("ok") != std::string::npos);
  CHECK(sanitizeUtf8SingleLine("ab\xE2\x80\xAE" "cd", 128) == "abcd"); // bidi override stripped
  CHECK(extractMonogram("telegram") == "T");
  CHECK(extractMonogram("   ") == "?");
  CHECK(extractMonogram("\xD0\xBF\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82") == "\xD0\xBF");

  // 0, 1, 10, 200 items + hostile payloads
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
    if (s <= PwSimpleDot) {
      CHECK(std::fabs(shapeSignedDistanceMorph(s, 0.f, 0.f, 10.f, 1.f, 1.2f) - (-10.f)) <
            0.01f);
    }
  }
  CHECK(passwordShapeForIndex(0) == PwSquircle);
  CHECK(passwordShapeForIndex(1) == PwClover4Leaf);
  CHECK(passwordShapeForIndex(2) == PwRoundedDiamond);
  CHECK(passwordShapeForIndex(3) == PwSoftPill);
  CHECK(passwordShapeForIndex(4) == PwSquircle);
  CHECK(passwordShapeForIndex(-1) == PwSoftPill);

  for (int sides : {0, 1, 4, 7, 9, 12, 14, 23, 40}) {
    for (bool sine : {false, true}) {
      float dIn = cookieSignedDistance(0.f, 0.f, 115.f, sides, sine, 0.3f);
      float dOut = cookieSignedDistance(180.f, 0.f, 115.f, sides, sine, 0.3f);
      CHECK(std::isfinite(dIn) && dIn < 0.f);
      CHECK(std::isfinite(dOut) && dOut > 0.f);
    }
  }
  CHECK(std::isfinite(cookieSignedDistance(0.f, 0.f, 0.f, 12, false, 0.f)));
  CHECK(std::isfinite(cookieSignedDistance(nan, 0.f, 115.f, 12, true, 0.f)));

  // XKB base.lst parsing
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

int main() {
  testJsonAndConfig();
  testMotionAndScene();
  testResponsiveLayouts();
  testPasswordBuffer();
  testNotificationsAndIcons();
  testShapesAndXkb();
  if (failures == 0)
    std::puts("all tests passed");
  return failures ? 1 : 0;
}
