#include "config.h"
#include "json.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <vector>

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
std::string cacheHome() { return envOr("XDG_CACHE_HOME", home() + "/.cache"); }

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
    std::string st = j.str("clock.style", "expressive_dial");
    if (st == "stacked" || st == "stacked_bold")
      c.clockStyle = ClockStyle::StackedBold;
    else if (st == "side" || st == "compact")
      c.clockStyle = ClockStyle::CompactSide;
    else if (st == "tall" || st == "condensed")
      c.clockStyle = ClockStyle::TallCondensed;
    else
      c.clockStyle = ClockStyle::ExpressiveDial;
    c.clockFont = j.str("clock.font", c.clockFont);
    if (c.clockFont.empty())
      c.clockFont = "Google Sans Flex";
    c.clockSize = std::clamp(j.num("clock.size", 1.0), 0.4, 2.0);
    c.clockWeight = std::clamp(int(j.num("clock.weight", 0)), 0, 1000);
    c.clockWidth = std::clamp(int(j.num("clock.width", 0)), 0, 200);
    c.clockRound = std::clamp(int(j.num("clock.round", 0)), 0, 100);
    c.variableAxes = j.boolean("clock.variableAxes", true);
    c.hour24 = j.boolean("clock.hour24", true);
    c.clockColorRole = j.str("clock.color", c.clockColorRole);

    c.backgroundBlur =
        std::clamp(float(j.num("background.blur", c.backgroundBlur)), 0.f, 1.f);
    c.backgroundScrim =
        std::clamp(float(j.num("background.scrim", c.backgroundScrim)), 0.f, 1.f);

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

    c.showNotifications = j.boolean("notifications.show", true);
    c.maxNotifications =
        std::clamp(int(j.num("notifications.maxCount", c.maxNotifications)), 0, 10);
    c.notificationMaxAgeSec = std::clamp(
        int(j.num("notifications.maxAgeSec", c.notificationMaxAgeSec)), 60, 86400);
    c.notificationStateFile = expandUser(j.str("notifications.stateFile", ""));

    c.showPower = j.boolean("power.show", true);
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
  // Same locations as logical-wallpaper's ColorThemer and the other logical-* apps.
  // On this machine the live matugen output is ~/.local/state/logical/colors.json,
  // mirrored from ~/.local/state/quickshell/user/generated/colors.json.
  const std::string candidates[] = {
      stateHome() + "/logical/colors.json",
      stateHome() + "/quickshell/user/generated/colors.json",
      stateHome() + "/user/generated/colors.json",
      configHome() + "/logical/colors.json",
  };
  std::error_code ec;
  std::string bestPath;
  fs::file_time_type bestTime{};
  bool found = false;
  for (const auto &p : candidates) {
    if (!fs::is_regular_file(p, ec))
      continue;
    auto mt = fs::last_write_time(p, ec);
    if (ec)
      continue;
    if (!found || mt > bestTime) {
      found = true;
      bestPath = p;
      bestTime = mt;
    }
  }
  Json j;
  if (!found || !readJson(bestPath, j) || j.type != Json::Obj)
    return pal;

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

  auto hasKey = [&](const char *k) {
    return std::find(present.begin(), present.end(), k) != present.end();
  };

  // Derive any missing role from the nearest tonal relatives.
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
