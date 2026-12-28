#include "config.h"
#include "clock_presets.h"
#include "json.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <vector>

namespace fs = std::filesystem;

namespace llock {

namespace {

float clamp01f(float v) {
  if (!std::isfinite(v))
    return 0.f;
  return std::clamp(v, 0.f, 1.f);
}

std::string sanitizeTextField(const std::string &in, size_t maxBytes) {
  std::string out;
  out.reserve(std::min(in.size(), maxBytes));
  for (size_t i = 0; i < in.size() && out.size() < maxBytes; ++i) {
    unsigned char c = static_cast<unsigned char>(in[i]);
    if (c < 0x20u || c == 0x7Fu)
      continue;
    out.push_back(static_cast<char>(c));
  }
  while (!out.empty() && (static_cast<unsigned char>(out.back()) & 0xC0u) == 0x80u)
    out.pop_back();
  return out;
}

bool readFileCapped(const std::string &path, std::string &out, size_t maxBytes = 1024u * 1024u) {
  std::error_code ec;
  if (!fs::is_regular_file(path, ec))
    return false;
  std::ifstream f(path, std::ios::binary);
  if (!f)
    return false;
  out.clear();
  char buf[8192];
  while (out.size() < maxBytes && f) {
    f.read(buf, static_cast<std::streamsize>(std::min<size_t>(sizeof buf, maxBytes - out.size())));
    std::streamsize got = f.gcount();
    if (got <= 0)
      break;
    out.append(buf, static_cast<size_t>(got));
  }
  return !out.empty();
}

bool readJsonFile(const std::string &path, Json &j) {
  std::string txt;
  return readFileCapped(path, txt) && parseJson(txt, j) && j.type == Json::Obj;
}

std::string allowStr(const std::string &val, std::initializer_list<const char *> allowed,
                     const std::string &fallback) {
  for (const char *a : allowed)
    if (val == a)
      return val;
  return fallback;
}

void syncAliases(LockConfig &c) {
  c.morphShapes = c.materialShapeChars;
  c.backgroundBlur = c.blurEnable ? std::clamp(c.blurRadius / 100.f, 0.f, 1.f) : 0.f;
  c.backgroundScrim = std::clamp(c.veilOpacity, 0.f, 0.9f);
  c.digital.preset = digitalClockPresetById(c.digital.preset).id;
  c.digital.size = normalizeDigitalSize(c.digital.size);
  c.digital.colorRole = normalizeClockColorRole(c.digital.colorRole);
  c.clockColorRole = c.digital.colorRole;
}

std::string sizeIdFromLegacyPx(double px) {
  if (!std::isfinite(px))
    return "medium";
  if (px < 75.0)
    return "small";
  if (px > 115.0)
    return "large";
  return "medium";
}

void applyDigitalJson(const Json *dg, LockConfig &c, std::string_view legacyStyle) {
  bool hasPreset = false;
  if (dg && dg->type == Json::Obj) {
    if (const Json *pr = dg->find("preset"); pr && pr->type == Json::Str) {
      c.digital.preset = digitalClockPresetById(pr->s).id;
      hasPreset = true;
    } else if (const Json *cp = dg->find("clockPreset"); cp && cp->type == Json::Str) {
      c.digital.preset = digitalClockPresetById(cp->s).id;
      hasPreset = true;
    }
    if (!hasPreset) {
      if (legacyStyle == "stacked" || legacyStyle == "stacked_bold" || legacyStyle == "side" ||
          legacyStyle == "compact" || legacyStyle == "tall" || legacyStyle == "condensed") {
        c.digital.preset = digitalClockPresetById(legacyStyle).id;
      } else if (const Json *vert = dg->find("vertical"); vert && vert->type == Json::Bool) {
        c.digital.preset = vert->b ? "stacked_bold" : "clean_horizontal";
      }
    }
    if (const Json *sz = dg->find("size"); sz && sz->type == Json::Str) {
      c.digital.size = normalizeDigitalSize(sz->s);
    } else if (const Json *fs = dg->path("font.size"); fs && fs->type == Json::Num) {
      c.digital.size = sizeIdFromLegacyPx(fs->n);
    }
    if (const Json *cr = dg->find("colorRole"); cr && cr->type == Json::Str) {
      c.digital.colorRole = normalizeClockColorRole(cr->s);
    } else if (const Json *col = dg->find("color"); col && col->type == Json::Str) {
      c.digital.colorRole = normalizeClockColorRole(col->s);
    }
    c.digital.showDate = dg->boolean("showDate", c.digital.showDate);
    if (dg->find("animateChange"))
      c.digital.animateChange = dg->boolean("animateChange", c.digital.animateChange);
    else if (dg->find("animateTimeChange"))
      c.digital.animateChange = dg->boolean("animateTimeChange", c.digital.animateChange);
    if (const Json *fam = dg->path("font.family"); fam && fam->type == Json::Str) {
      std::string cleaned = sanitizeTextField(fam->s, 128);
      if (!cleaned.empty())
        c.clockFont = cleaned;
    }
  } else if (legacyStyle == "stacked" || legacyStyle == "stacked_bold" || legacyStyle == "side" ||
             legacyStyle == "compact" || legacyStyle == "tall" || legacyStyle == "condensed") {
    c.digital.preset = digitalClockPresetById(legacyStyle).id;
  }
}

void applySystemJson(const Json &j, LockConfig &c) {
  std::string s;
  if (!(s = j.str("appearance.fonts.main", "")).empty())
    c.fontMain = sanitizeTextField(s, 128);
  if (!(s = j.str("appearance.fonts.numbers", "")).empty())
    c.fontNumbers = sanitizeTextField(s, 128);
  if (!(s = j.str("appearance.fonts.title", "")).empty())
    c.fontTitle = sanitizeTextField(s, 128);
  if (!(s = j.str("appearance.fonts.reading", "")).empty())
    c.fontReading = sanitizeTextField(s, 128);
  if (!(s = j.str("appearance.fonts.expressive", "")).empty())
    c.fontExpressive = sanitizeTextField(s, 128);
  c.extraBackgroundTint = j.boolean("appearance.extraBackgroundTint", c.extraBackgroundTint);

  if (!(s = j.str("time.format", "")).empty())
    c.timeFormat = sanitizeTextField(s, 32);
  if (!(s = j.str("time.dateFormat", "")).empty())
    c.dateFormat = sanitizeTextField(s, 64);
  c.secondPrecision = j.boolean("time.secondPrecision", c.secondPrecision);
  if (j.path("time.format"))
    c.hour24 = (c.timeFormat.find("AP") == std::string::npos &&
                c.timeFormat.find("ap") == std::string::npos &&
                c.timeFormat.find('a') == std::string::npos);
  c.batteryLowPercent = std::clamp(int(j.num("battery.low", c.batteryLowPercent)), 1, 99);
}

void applyWidgetsClockJson(const Json &j, LockConfig &c) {
  const Json *clk = j.path("clock");
  if (!clk || clk->type != Json::Obj)
    return;
  std::string st = clk->str("styleLocked", clk->str("style", ""));
  if (st == "digital")
    c.clockStyle = ClockStyle::Digital;
  else if (st == "cookie")
    c.clockStyle = ClockStyle::Cookie;

  if (const Json *ck = clk->find("cookie"); ck && ck->type == Json::Obj) {
    c.cookie.sides = std::clamp(int(ck->num("sides", c.cookie.sides)), 0, 40);
    c.cookie.useSineCookie = ck->boolean("useSineCookie", c.cookie.useSineCookie);
    c.cookie.constantlyRotate = ck->boolean("constantlyRotate", c.cookie.constantlyRotate);
    c.cookie.dialNumberStyle = allowStr(ck->str("dialNumberStyle", c.cookie.dialNumberStyle),
                                        {"full", "dots", "numbers", "none"},
                                        c.cookie.dialNumberStyle);
    c.cookie.hourHandStyle = allowStr(ck->str("hourHandStyle", c.cookie.hourHandStyle),
                                      {"fill", "hollow", "classic", "hide"},
                                      c.cookie.hourHandStyle);
    c.cookie.minuteHandStyle = allowStr(ck->str("minuteHandStyle", c.cookie.minuteHandStyle),
                                        {"medium", "bold", "thin", "classic", "hide"},
                                        c.cookie.minuteHandStyle);
    c.cookie.secondHandStyle = allowStr(ck->str("secondHandStyle", c.cookie.secondHandStyle),
                                        {"dot", "line", "classic", "hide"},
                                        c.cookie.secondHandStyle);
    c.cookie.dateStyle = allowStr(ck->str("dateStyle", c.cookie.dateStyle),
                                  {"bubble", "rect", "border", "hide"}, c.cookie.dateStyle);
    c.cookie.timeIndicators = ck->boolean("timeIndicators", c.cookie.timeIndicators);
    c.cookie.hourMarks = ck->boolean("hourMarks", c.cookie.hourMarks);
  }
  if (const Json *dg = clk->find("digital"); dg && dg->type == Json::Obj) {
    applyDigitalJson(dg, c, st);
  }
  if (const Json *qt = clk->find("quote"); qt && qt->type == Json::Obj) {
    c.quoteEnable = qt->boolean("enable", c.quoteEnable);
    if (const Json *txt = qt->find("text"); txt && txt->type == Json::Str)
      c.quoteText = sanitizeTextField(txt->s, 256);
  }
}

void applyLockJson(const Json &j, LockConfig &c) {
  std::string st = j.str("clock.style", "");
  if (st == "cookie" || st == "expressive_dial")
    c.clockStyle = ClockStyle::Cookie;
  else if (st == "digital" || st == "stacked" || st == "stacked_bold" || st == "side" ||
           st == "compact" || st == "tall" || st == "condensed")
    c.clockStyle = ClockStyle::Digital;

  if (j.path("clock.centerClock"))
    c.centerClock = j.boolean("clock.centerClock", c.centerClock);
  else if (j.path("clock.center"))
    c.centerClock = j.boolean("clock.center", c.centerClock);

  c.showLockedText = j.boolean("clock.showLockedText", c.showLockedText);
  c.hour24 = j.boolean("clock.hour24", c.hour24);
  c.secondPrecision = j.boolean("clock.secondPrecision", c.secondPrecision);

  if (const Json *cf = j.path("clock.font"); cf && cf->type == Json::Str) {
    std::string cleaned = sanitizeTextField(cf->s, 128);
    if (!cleaned.empty())
      c.clockFont = cleaned;
  }
  if (const Json *col = j.path("clock.color"); col && col->type == Json::Str)
    c.digital.colorRole = normalizeClockColorRole(col->s);
  c.clockColorRole = c.digital.colorRole;

  // Digital clock preset model (+ legacy clock.preset / clock.style / vertical / font.size mapping)
  const Json *dg = j.path("clock.digital");
  applyDigitalJson(dg, c, st);
  if (const Json *topPreset = j.path("clock.preset"); topPreset && topPreset->type == Json::Str) {
    if (!dg || (!dg->find("preset") && !dg->find("clockPreset")))
      c.digital.preset = digitalClockPresetById(topPreset->s).id;
  }
  if (const Json *sz = j.path("clock.size"); sz && sz->type == Json::Num && sz->n > 0.0) {
    if (!dg || !dg->find("size"))
      c.digital.size = sizeIdFromLegacyPx(sz->n >= 40.0 ? sz->n : 90.0 * sz->n);
  }

  // Cookie clock options
  if (const Json *ck = j.path("clock.cookie"); ck && ck->type == Json::Obj) {
    c.cookie.sides = std::clamp(int(ck->num("sides", c.cookie.sides)), 0, 40);
    c.cookie.useSineCookie = ck->boolean("useSineCookie", c.cookie.useSineCookie);
    c.cookie.constantlyRotate = ck->boolean("constantlyRotate", c.cookie.constantlyRotate);
    c.cookie.dialNumberStyle = allowStr(ck->str("dialNumberStyle", c.cookie.dialNumberStyle),
                                        {"full", "dots", "numbers", "none"},
                                        c.cookie.dialNumberStyle);
    c.cookie.hourHandStyle = allowStr(ck->str("hourHandStyle", c.cookie.hourHandStyle),
                                      {"fill", "hollow", "classic", "hide"},
                                      c.cookie.hourHandStyle);
    c.cookie.minuteHandStyle = allowStr(ck->str("minuteHandStyle", c.cookie.minuteHandStyle),
                                        {"medium", "bold", "thin", "classic", "hide"},
                                        c.cookie.minuteHandStyle);
    c.cookie.secondHandStyle = allowStr(ck->str("secondHandStyle", c.cookie.secondHandStyle),
                                        {"dot", "line", "classic", "hide"},
                                        c.cookie.secondHandStyle);
    c.cookie.dateStyle = allowStr(ck->str("dateStyle", c.cookie.dateStyle),
                                  {"bubble", "rect", "border", "hide"}, c.cookie.dateStyle);
    c.cookie.timeIndicators = ck->boolean("timeIndicators", c.cookie.timeIndicators);
    c.cookie.hourMarks = ck->boolean("hourMarks", c.cookie.hourMarks);
  }

  if (const Json *qt = j.path("clock.quote"); qt && qt->type == Json::Obj) {
    c.quoteEnable = qt->boolean("enable", c.quoteEnable);
    if (const Json *txt = qt->find("text"); txt && txt->type == Json::Str)
      c.quoteText = sanitizeTextField(txt->s, 256);
  }

  // Background blur (both nested ii object and legacy scalar float)
  if (const Json *bl = j.path("background.blur")) {
    if (bl->type == Json::Obj) {
      c.blurEnable = bl->boolean("enable", c.blurEnable);
      c.blurRadius = float(std::clamp(bl->num("radius", c.blurRadius), 0.0, 100.0));
      c.extraZoom = float(std::clamp(bl->num("extraZoom", c.extraZoom), 1.0, 1.5));
    } else if (bl->type == Json::Num && std::isfinite(bl->n)) {
      float v = std::clamp(float(bl->n), 0.f, 1.f);
      c.blurEnable = v > 0.f;
      c.blurRadius = v * 100.f;
    }
  }
  if (const Json *vo = j.path("background.veilOpacity"); vo && vo->type == Json::Num)
    c.veilOpacity = float(std::clamp(vo->n, 0.0, 0.9));
  else if (const Json *sc = j.path("background.scrim"); sc && sc->type == Json::Num)
    c.veilOpacity = float(std::clamp(sc->n, 0.0, 0.9));
  c.extraBackgroundTint = j.boolean("background.extraBackgroundTint", c.extraBackgroundTint);

  // Fonts override inside lock.json if provided
  if (const Json *s = j.path("fonts.main"); s && s->type == Json::Str && !s->s.empty())
    c.fontMain = sanitizeTextField(s->s, 128);
  if (const Json *s = j.path("fonts.numbers"); s && s->type == Json::Str && !s->s.empty())
    c.fontNumbers = sanitizeTextField(s->s, 128);
  if (const Json *s = j.path("fonts.title"); s && s->type == Json::Str && !s->s.empty())
    c.fontTitle = sanitizeTextField(s->s, 128);
  if (const Json *s = j.path("fonts.reading"); s && s->type == Json::Str && !s->s.empty())
    c.fontReading = sanitizeTextField(s->s, 128);
  if (const Json *s = j.path("fonts.expressive"); s && s->type == Json::Str && !s->s.empty())
    c.fontExpressive = sanitizeTextField(s->s, 128);

  // Animation
  std::string pr = j.str("animation.preset", "");
  if (pr == "expressive")
    c.preset = AnimPreset::Expressive;
  else if (pr == "balanced")
    c.preset = AnimPreset::Balanced;
  else if (pr == "minimal")
    c.preset = AnimPreset::Minimal;
  c.speed = std::clamp(j.num("animation.speed", c.speed), 0.25, 3.0);
  c.bouncy = j.boolean("animation.bouncy", c.bouncy);
  c.blurAnimation = j.boolean("animation.blur", c.blurAnimation);

  // Input & Security
  if (j.path("input.materialShapeChars"))
    c.materialShapeChars = j.boolean("input.materialShapeChars", c.materialShapeChars);
  else if (j.path("input.morph"))
    c.materialShapeChars = j.boolean("input.morph", c.materialShapeChars);
  c.idleTimeoutSec = std::clamp(j.num("input.idleTimeout", c.idleTimeoutSec), 2.0, 300.0);
  c.showStatusRow = j.boolean("status.show", c.showStatusRow);

  if (j.path("security.requirePasswordToPower"))
    c.requirePasswordToPower =
        j.boolean("security.requirePasswordToPower", c.requirePasswordToPower);
  else if (j.path("power.requirePassword"))
    c.requirePasswordToPower = j.boolean("power.requirePassword", c.requirePasswordToPower);
  c.showPower = j.boolean("power.show", c.showPower);
  c.batteryLowPercent = std::clamp(int(j.num("battery.low", c.batteryLowPercent)), 1, 99);

  // Notifications (opt-in)
  c.showNotifications = j.boolean("notifications.show", c.showNotifications);
  c.maxNotifications =
      std::clamp(int(j.num("notifications.maxCount", c.maxNotifications)), 0, 6);
  c.notificationMaxAgeSec =
      std::clamp(int(j.num("notifications.maxAgeSec", c.notificationMaxAgeSec)), 60, 86400);
  if (const Json *nf = j.path("notifications.stateFile"); nf && nf->type == Json::Str)
    c.notificationStateFile = expandUser(sanitizeTextField(nf->s, 512));

  if (const Json *wp = j.path("wallpaper"); wp && wp->type == Json::Str)
    c.wallpaperOverride = expandUser(sanitizeTextField(wp->s, 1024));

  syncAliases(c);
}

} // namespace

Rgba sanitizeColor(Rgba c) {
  return {clamp01f(c.r), clamp01f(c.g), clamp01f(c.b), clamp01f(c.a)};
}

Rgba mix(Rgba x, Rgba y, float t) {
  float f = clamp01f(t);
  return sanitizeColor({x.r + (y.r - x.r) * f, x.g + (y.g - x.g) * f, x.b + (y.b - x.b) * f,
                        x.a + (y.a - x.a) * f});
}

Rgba qMix(Rgba c1, Rgba c2, float p) { return mix(c2, c1, p); }

Rgba withAlpha(Rgba c, float a) {
  c = sanitizeColor(c);
  c.a = clamp01f(a);
  return c;
}

Rgba transparentize(Rgba c, float p) {
  c = sanitizeColor(c);
  c.a = clamp01f(c.a * (1.f - clamp01f(p)));
  return c;
}

Rgba solveOverlayColor(Rgba base, Rgba target, float overlayOpacity) {
  float a = std::clamp(std::isfinite(overlayOpacity) ? overlayOpacity : 1.f, 0.01f, 1.f);
  float invA = 1.f - a;
  base = sanitizeColor(base);
  target = sanitizeColor(target);
  return {clamp01f((target.r - base.r * invA) / a), clamp01f((target.g - base.g * invA) / a),
          clamp01f((target.b - base.b * invA) / a), a};
}

float hslLightness(Rgba c) {
  c = sanitizeColor(c);
  float hi = std::max({c.r, c.g, c.b});
  float lo = std::min({c.r, c.g, c.b});
  return 0.5f * (hi + lo);
}

bool parseHexColor(const std::string &hex, Rgba &out) {
  if ((hex.size() != 7 && hex.size() != 9) || hex[0] != '#')
    return false;
  for (size_t i = 1; i < hex.size(); ++i)
    if (!std::isxdigit(static_cast<unsigned char>(hex[i])))
      return false;
  auto h = [&](size_t pos) {
    return float(std::strtol(hex.substr(pos, 2).c_str(), nullptr, 16)) / 255.f;
  };
  if (hex.size() == 7) {
    out = sanitizeColor({h(1), h(3), h(5), 1.f});
    return true;
  }
  out = sanitizeColor({h(3), h(5), h(7), h(1)}); // #AARRGGBB
  return true;
}

AppearanceColors deriveAppearance(const Palette &p, bool extraBackgroundTint) {
  AppearanceColors a{};
  a.colLayer0Base = qMix(p.background, p.primary, extraBackgroundTint ? 0.99f : 1.0f);
  a.colLayer0 = a.colLayer0Base;
  a.colOnLayer0 = p.onBackground;
  a.colLayer1 = p.surfaceContainerLow;
  a.colOnLayer1 = p.onSurfaceVariant;
  a.colLayer1Hover = qMix(a.colLayer1, a.colOnLayer1, 0.92f);
  a.colLayer1Active = qMix(a.colLayer1, a.colOnLayer1, 0.85f);
  a.colSurfaceContainer = p.surfaceContainer;
  a.colPrimary = p.primary;
  a.colOnPrimary = p.onPrimary;
  a.colPrimaryHover = qMix(p.primary, a.colLayer1Hover, 0.87f);
  a.colPrimaryActive = qMix(p.primary, a.colLayer1Active, 0.70f);
  a.colSecondaryContainer = p.secondaryContainer;
  a.colOnSecondaryContainer = p.onSecondaryContainer;
  a.colSecondaryContainerHover = qMix(p.secondaryContainer, p.onSecondaryContainer, 0.90f);
  a.colSecondaryContainerActive = qMix(p.secondaryContainer, p.onSecondaryContainer, 0.54f);
  a.colTertiaryContainer = p.tertiaryContainer;
  a.colOnTertiaryContainer = p.onTertiaryContainer;
  a.colOnSurfaceVariant = p.onSurfaceVariant;
  a.colSubtext = p.outline;
  a.colShadow = transparentize(p.shadow, 0.7f);
  a.colError = p.error;
  a.colOnError = p.onError;

  // CookieClock.qml derived roles
  a.cookieBg = p.primaryContainer;
  a.cookieOnBg = qMix(p.secondary, p.primaryContainer, 0.15f);
  a.cookieInfo = qMix(p.primary, p.primaryContainer, 0.55f);
  a.cookieHourHand = p.primary;
  a.cookieMinuteHand = p.tertiary;
  a.cookieSecondHand = p.primary;
  a.cookieRectDateBg = qMix(a.cookieInfo, a.colSecondaryContainerHover, 0.5f);
  a.cookieRectDateFg = qMix(p.secondary, a.colLayer1Hover, 0.85f);
  return a;
}

static std::string envOr(const char *name, const std::string &fallback) {
  const char *v = std::getenv(name);
  return v && *v ? v : fallback;
}
static std::string home() { return envOr("HOME", "/tmp"); }

std::string configHome() { return envOr("XDG_CONFIG_HOME", home() + "/.config"); }
std::string stateHome() { return envOr("XDG_STATE_HOME", home() + "/.local/state"); }
std::string cacheHome() { return envOr("XDG_CACHE_HOME", home() + "/.cache"); }

std::string expandUser(const std::string &p) {
  if (!p.empty() && p[0] == '~' && (p.size() == 1 || p[1] == '/'))
    return home() + p.substr(1);
  return p;
}

bool parseConfigJson(const std::string &jsonText, LockConfig &inOut) {
  Json j;
  if (!parseJson(jsonText, j) || j.type != Json::Obj)
    return false;
  LockConfig next = inOut;
  applyLockJson(j, next);
  inOut = std::move(next);
  return true;
}

bool loadConfigSafe(LockConfig &inOut) {
  LockConfig next;
  const std::string dir = configHome() + "/logical";
  std::error_code ec;

  Json sysJ;
  if (readJsonFile(dir + "/system.json", sysJ))
    applySystemJson(sysJ, next);

  Json wgtJ;
  if (readJsonFile(dir + "/widgets.json", wgtJ))
    applyWidgetsClockJson(wgtJ, next);

  const std::string lockPath = dir + "/lock.json";
  bool lockExists = fs::exists(lockPath, ec);
  if (lockExists) {
    if (!fs::is_regular_file(lockPath, ec))
      return false;
    Json lockJ;
    if (!readJsonFile(lockPath, lockJ))
      return false; // retain last known good config
    applyLockJson(lockJ, next);
  } else {
    syncAliases(next);
  }

  if (!next.wallpaperOverride.empty()) {
    next.wallpaperPath = next.wallpaperOverride;
  } else {
    Json w;
    if (readJsonFile(dir + "/wallpaper.json", w)) {
      if (auto *p = w.deepFind("wallpaperPath"); p && p->type == Json::Str)
        next.wallpaperPath = expandUser(sanitizeTextField(p->s, 1024));
    }
  }
  inOut = std::move(next);
  return true;
}

LockConfig loadConfig() {
  LockConfig c;
  loadConfigSafe(c);
  return c;
}

bool loadPaletteFromFile(const std::string &path, Palette &out) {
  Json j;
  if (!readJsonFile(path, j))
    return false;

  Palette pal;
  std::vector<std::string> present;
  auto load = [&](const char *key, Rgba &dst) {
    Rgba c;
    if (auto *v = j.find(key); v && v->type == Json::Str && parseHexColor(v->s, c)) {
      dst = c;
      present.emplace_back(key);
    }
  };

  load("background", pal.background);
  load("on_background", pal.onBackground);
  load("surface", pal.surface);
  load("surface_container_lowest", pal.surfaceContainerLowest);
  load("surface_container_low", pal.surfaceContainerLow);
  load("surface_container", pal.surfaceContainer);
  load("surface_container_high", pal.surfaceContainerHigh);
  load("surface_container_highest", pal.surfaceContainerHighest);
  load("on_surface", pal.onSurface);
  load("on_surface_variant", pal.onSurfaceVariant);
  load("primary", pal.primary);
  load("on_primary", pal.onPrimary);
  load("primary_container", pal.primaryContainer);
  load("on_primary_container", pal.onPrimaryContainer);
  load("secondary", pal.secondary);
  load("on_secondary", pal.onSecondary);
  load("secondary_container", pal.secondaryContainer);
  load("on_secondary_container", pal.onSecondaryContainer);
  load("tertiary", pal.tertiary);
  load("on_tertiary", pal.onTertiary);
  load("tertiary_container", pal.tertiaryContainer);
  load("on_tertiary_container", pal.onTertiaryContainer);
  load("error", pal.error);
  load("on_error", pal.onError);
  load("error_container", pal.errorContainer);
  load("on_error_container", pal.onErrorContainer);
  load("outline", pal.outline);
  load("outline_variant", pal.outlineVariant);
  load("shadow", pal.shadow);

  if (present.empty())
    return false;

  auto hasKey = [&](const char *k) {
    return std::find(present.begin(), present.end(), k) != present.end();
  };

  if (!hasKey("on_background"))
    pal.onBackground = pal.onSurface;
  if (!hasKey("surface_container_high"))
    pal.surfaceContainerHigh = mix(pal.surface, pal.onSurface, 0.12f);
  if (!hasKey("surface_container"))
    pal.surfaceContainer = mix(pal.surface, pal.surfaceContainerHigh, 0.55f);
  if (!hasKey("surface_container_lowest"))
    pal.surfaceContainerLowest = mix(pal.background, pal.surface, 0.4f);
  if (!hasKey("surface_container_low"))
    pal.surfaceContainerLow = mix(pal.surfaceContainerLowest, pal.surfaceContainer, 0.5f);
  if (!hasKey("surface_container_highest"))
    pal.surfaceContainerHighest = mix(pal.surfaceContainerHigh, pal.onSurface, 0.08f);
  if (!hasKey("on_surface_variant"))
    pal.onSurfaceVariant = mix(pal.onSurface, pal.surfaceContainerHighest, 0.30f);

  if (!hasKey("primary_container"))
    pal.primaryContainer = mix(pal.surfaceContainerHigh, pal.primary, 0.30f);
  if (!hasKey("on_primary_container"))
    pal.onPrimaryContainer = mix(pal.onSurface, pal.primary, 0.35f);
  if (!hasKey("on_primary"))
    pal.onPrimary = mix(pal.onSurface, pal.primary, 0.40f);

  if (!hasKey("secondary_container"))
    pal.secondaryContainer = mix(pal.surfaceContainerHigh, pal.secondary, 0.22f);
  if (!hasKey("on_secondary_container"))
    pal.onSecondaryContainer = mix(pal.onSurface, pal.secondary, 0.35f);
  if (!hasKey("on_secondary"))
    pal.onSecondary = mix(pal.onSurface, pal.secondary, 0.35f);

  if (!hasKey("tertiary_container"))
    pal.tertiaryContainer = mix(pal.surfaceContainerHigh, pal.tertiary, 0.28f);
  if (!hasKey("on_tertiary_container"))
    pal.onTertiaryContainer = mix(pal.onSurface, pal.tertiary, 0.35f);
  if (!hasKey("on_tertiary"))
    pal.onTertiary = mix(pal.onSurface, pal.tertiary, 0.35f);

  if (!hasKey("error_container"))
    pal.errorContainer = mix(pal.surfaceContainerHigh, pal.error, 0.30f);
  if (!hasKey("on_error_container"))
    pal.onErrorContainer = mix(pal.onSurface, pal.error, 0.40f);
  if (!hasKey("on_error"))
    pal.onError = mix(pal.onSurface, pal.error, 0.35f);
  if (!hasKey("outline_variant"))
    pal.outlineVariant = mix(pal.background, pal.outline, 0.45f);

  out = pal;
  return true;
}

bool loadPaletteSafe(Palette &inOut) {
  // Priority order per LOGICAL_SETTINGS.md lines 27-29 (+ config override fallback).
  const std::string candidates[] = {
      stateHome() + "/logical/colors.json",
      stateHome() + "/user/generated/colors.json",
      stateHome() + "/quickshell/user/generated/colors.json",
      configHome() + "/logical/colors.json",
  };
  Palette loaded;
  for (const auto &p : candidates) {
    if (loadPaletteFromFile(p, loaded)) {
      inOut = loaded;
      return true;
    }
  }
  return false;
}

Palette loadPalette() {
  Palette pal;
  loadPaletteSafe(pal);
  return pal;
}

Rgba clockColor(const Palette &p, const std::string &role) {
  if (role == "on_surface")
    return p.onSurface;
  if (role == "secondary")
    return p.secondary;
  if (role == "tertiary")
    return p.tertiary;
  return p.primary;
}

} // namespace llock
