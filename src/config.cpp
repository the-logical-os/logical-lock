#include "config.h"
#include "json.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;

namespace llock {

Rgba mix(Rgba x, Rgba y, float t) {
  return {x.r + (y.r - x.r) * t, x.g + (y.g - x.g) * t, x.b + (y.b - x.b) * t,
          x.a + (y.a - x.a) * t};
}
Rgba withAlpha(Rgba c, float a) {
  c.a = a;
  return c;
}

bool parseHexColor(const std::string &hex, Rgba &out) {
  if (hex.size() < 7 || hex[0] != '#')
    return false;
  for (size_t i = 1; i < hex.size(); ++i)
    if (!std::isxdigit(static_cast<unsigned char>(hex[i])))
      return false;
  auto h = [&](size_t pos) {
    return float(std::strtol(hex.substr(pos, 2).c_str(), nullptr, 16)) / 255.f;
  };
  if (hex.size() == 7) {
    out = {h(1), h(3), h(5), 1};
    return true;
  }
  if (hex.size() == 9) { // #AARRGGBB
    out = {h(3), h(5), h(7), h(1)};
    return true;
  }
  return false;
}

static std::string envOr(const char *name, const std::string &fallback) {
  const char *v = std::getenv(name);
  return v && *v ? v : fallback;
}
static std::string home() { return envOr("HOME", "/tmp"); }

std::string configHome() { return envOr("XDG_CONFIG_HOME", home() + "/.config"); }
std::string stateHome() { return envOr("XDG_STATE_HOME", home() + "/.local/state"); }

std::string expandUser(const std::string &p) {
  if (!p.empty() && p[0] == '~')
    return home() + p.substr(1);
  return p;
}

static bool readFile(const std::string &path, std::string &out) {
  std::ifstream f(path, std::ios::binary);
  if (!f)
    return false;
  std::stringstream ss;
  ss << f.rdbuf();
  out = ss.str();
  return true;
}

static bool readJson(const std::string &path, Json &j) {
  std::string txt;
  return readFile(path, txt) && parseJson(txt, j);
}

LockConfig loadConfig() {
  LockConfig c;
  const std::string dir = configHome() + "/logical";
  Json j;
  if (readJson(dir + "/lock.json", j)) {
    std::string st = j.str("clock.style", "stacked");
    if (st == "side" || st == "compact")
      c.clockStyle = ClockStyle::CompactSide;
    else if (st == "tall" || st == "condensed")
      c.clockStyle = ClockStyle::TallCondensed;
    c.clockFont = j.str("clock.font", c.clockFont);
    if (c.clockFont.empty())
      c.clockFont = "Google Sans Flex";
    c.clockSize = std::clamp(j.num("clock.size", 1.0), 0.4, 2.0);
    c.clockWeight = std::clamp(int(j.num("clock.weight", 0)), 0, 1000);
    c.clockWidth = std::clamp(int(j.num("clock.width", 0)), 0, 200);
    c.clockRound = std::clamp(int(j.num("clock.round", 100)), 0, 100);
    c.variableAxes = j.boolean("clock.variableAxes", true);
    c.hour24 = j.boolean("clock.hour24", true);
    c.clockColorRole = j.str("clock.color", c.clockColorRole);

    std::string pr = j.str("animation.preset", "expressive");
    if (pr == "balanced")
      c.preset = AnimPreset::Balanced;
    else if (pr == "minimal")
      c.preset = AnimPreset::Minimal;
    c.speed = std::clamp(j.num("animation.speed", 1.0), 0.25, 3.0);
    c.bouncy = j.boolean("animation.bouncy", true);
    c.blurAnimation = j.boolean("animation.blur", true);

    c.morphShapes = j.boolean("input.morph", true);
    c.idleTimeoutSec = std::clamp(j.num("input.idleTimeout", 12.0), 2.0, 300.0);
    c.showStatusRow = j.boolean("status.show", true);
    c.wallpaperOverride = expandUser(j.str("wallpaper", ""));
  }

  if (!c.wallpaperOverride.empty()) {
    c.wallpaperPath = c.wallpaperOverride;
  } else {
    Json w;
    if (readJson(dir + "/wallpaper.json", w))
      if (auto *p = w.deepFind("wallpaperPath"); p && p->type == Json::Str)
        c.wallpaperPath = expandUser(p->s);
  }
  return c;
}

Palette loadPalette() {
  Palette pal;
  const std::string candidates[] = {
      configHome() + "/logical/colors.json",
      stateHome() + "/logical/colors.json",
      stateHome() + "/user/generated/colors.json",
      stateHome() + "/quickshell/user/generated/colors.json",
  };
  Json j;
  bool ok = false;
  std::error_code ec;
  for (auto &p : candidates)
    if (fs::exists(p, ec) && readJson(p, j) && j.type == Json::Obj) {
      ok = true;
      break;
    }
  if (!ok)
    return pal;

  auto get = [&](const char *key, Rgba &dst) {
    Rgba c;
    if (auto *v = j.find(key); v && v->type == Json::Str && parseHexColor(v->s, c))
      dst = c;
  };
  get("background", pal.background);
  get("surface", pal.surface);
  get("surface_container_high", pal.surfaceContainerHigh);
  get("on_surface", pal.onSurface);
  get("on_surface_variant", pal.onSurfaceVariant);
  get("primary", pal.primary);
  get("on_primary", pal.onPrimary);
  get("primary_container", pal.primaryContainer);
  get("on_primary_container", pal.onPrimaryContainer);
  get("secondary", pal.secondary);
  get("tertiary", pal.tertiary);
  get("error", pal.error);
  get("error_container", pal.errorContainer);
  get("on_error_container", pal.onErrorContainer);
  get("outline", pal.outline);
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
