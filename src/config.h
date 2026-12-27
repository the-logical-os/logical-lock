// Configuration + Material You palette loading for logical-lock.
#pragma once
#include <string>

namespace llock {

struct Rgba {
  float r = 0, g = 0, b = 0, a = 1;
};
Rgba mix(Rgba x, Rgba y, float t); // t = weight of y
Rgba withAlpha(Rgba c, float a);
bool parseHexColor(const std::string &hex, Rgba &out);

struct Palette {
  Rgba background{0.07f, 0.07f, 0.09f, 1};
  Rgba surface{0.07f, 0.07f, 0.09f, 1};
  Rgba surfaceContainerHigh{0.17f, 0.17f, 0.20f, 1};
  Rgba onSurface{0.90f, 0.89f, 0.93f, 1};
  Rgba onSurfaceVariant{0.78f, 0.77f, 0.83f, 1};
  Rgba primary{0.72f, 0.76f, 1.0f, 1};
  Rgba onPrimary{0.12f, 0.16f, 0.43f, 1};
  Rgba primaryContainer{0.22f, 0.27f, 0.56f, 1};
  Rgba onPrimaryContainer{0.86f, 0.88f, 1.0f, 1};
  Rgba secondary{0.76f, 0.78f, 0.91f, 1};
  Rgba tertiary{0.93f, 0.72f, 0.84f, 1};
  Rgba error{1.0f, 0.71f, 0.67f, 1};
  Rgba errorContainer{0.58f, 0.0f, 0.04f, 1};
  Rgba onErrorContainer{1.0f, 0.85f, 0.83f, 1};
  Rgba outline{0.56f, 0.56f, 0.62f, 1};
};

enum class ClockStyle { StackedBold, CompactSide, TallCondensed };
enum class AnimPreset { Expressive, Balanced, Minimal };

struct LockConfig {
  ClockStyle clockStyle = ClockStyle::StackedBold;
  std::string clockFont = "Google Sans Flex";
  double clockSize = 1.0;     // multiplier on the preset's base size
  int clockWeight = 0;        // 0 = preset default
  int clockWidth = 0;         // wdth axis; 0 = preset default
  int clockRound = 100;       // ROND axis
  bool variableAxes = true;   // apply font-variations when the font supports them
  bool hour24 = true;
  std::string clockColorRole = "primary"; // primary|on_surface|secondary|tertiary

  AnimPreset preset = AnimPreset::Expressive;
  double speed = 1.0;
  bool bouncy = true;
  bool blurAnimation = true;

  bool morphShapes = true; // false -> simple dots
  double idleTimeoutSec = 12.0;
  bool showStatusRow = true;

  std::string wallpaperOverride; // optional absolute path
  std::string wallpaperPath;     // resolved
};

std::string configHome();
std::string stateHome();
std::string expandUser(const std::string &p);

// Reads ~/.config/logical/lock.json (+ wallpaper.json for the wallpaper path).
LockConfig loadConfig();
// Reads matugen colors from the same locations as the other logical-* apps.
Palette loadPalette();
Rgba clockColor(const Palette &p, const std::string &role);

} // namespace llock
