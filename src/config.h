// Configuration + Material 3 tonal palette loading for logical-lock.
#pragma once
#include <string>

namespace llock {

struct Rgba {
  float r = 0, g = 0, b = 0, a = 1;
};
Rgba mix(Rgba x, Rgba y, float t); // t = weight of y
Rgba withAlpha(Rgba c, float a);
bool parseHexColor(const std::string &hex, Rgba &out);

// Full Material 3 tonal hierarchy (dark baseline; overridden by colors.json).
struct Palette {
  Rgba background{0.090f, 0.075f, 0.043f, 1};
  Rgba onBackground{0.925f, 0.882f, 0.831f, 1};
  Rgba surface{0.090f, 0.075f, 0.043f, 1};
  Rgba surfaceContainerLowest{0.071f, 0.055f, 0.027f, 1};
  Rgba surfaceContainerLow{0.125f, 0.106f, 0.075f, 1};
  Rgba surfaceContainer{0.141f, 0.122f, 0.090f, 1};
  Rgba surfaceContainerHigh{0.184f, 0.161f, 0.129f, 1};
  Rgba surfaceContainerHighest{0.227f, 0.204f, 0.169f, 1};

  Rgba onSurface{0.925f, 0.882f, 0.831f, 1};
  Rgba onSurfaceVariant{0.820f, 0.773f, 0.706f, 1};

  Rgba primary{0.929f, 0.753f, 0.424f, 1};
  Rgba onPrimary{0.255f, 0.176f, 0.000f, 1};
  Rgba primaryContainer{0.365f, 0.259f, 0.000f, 1};
  Rgba onPrimaryContainer{1.000f, 0.871f, 0.651f, 1};

  Rgba secondary{0.851f, 0.769f, 0.627f, 1};
  Rgba onSecondary{0.235f, 0.180f, 0.082f, 1};
  Rgba secondaryContainer{0.329f, 0.271f, 0.165f, 1};
  Rgba onSecondaryContainer{0.969f, 0.875f, 0.733f, 1};

  Rgba tertiary{0.698f, 0.808f, 0.655f, 1};
  Rgba onTertiary{0.122f, 0.212f, 0.102f, 1};
  Rgba tertiaryContainer{0.208f, 0.302f, 0.180f, 1};
  Rgba onTertiaryContainer{0.808f, 0.922f, 0.761f, 1};

  Rgba error{1.000f, 0.706f, 0.671f, 1};
  Rgba onError{0.412f, 0.000f, 0.020f, 1};
  Rgba errorContainer{0.576f, 0.000f, 0.039f, 1};
  Rgba onErrorContainer{1.000f, 0.855f, 0.839f, 1};

  Rgba outline{0.604f, 0.561f, 0.502f, 1};
  Rgba outlineVariant{0.306f, 0.275f, 0.224f, 1};
  Rgba shadow{0, 0, 0, 1};
};

enum class ClockStyle { ExpressiveDial, StackedBold, CompactSide, TallCondensed };
enum class AnimPreset { Expressive, Balanced, Minimal };

struct LockConfig {
  ClockStyle clockStyle = ClockStyle::ExpressiveDial;
  std::string clockFont = "Google Sans Flex";
  double clockSize = 1.0;     // multiplier on the preset's base size
  int clockWeight = 0;        // 0 = preset default
  int clockWidth = 0;         // wdth axis; 0 = preset default
  int clockRound = 0;         // ROND axis; 0 = no rounding on digits
  bool variableAxes = true;   // apply font-variations when the font supports them
  bool hour24 = true;
  std::string clockColorRole = "primary"; // primary|on_surface|secondary|tertiary

  float backgroundBlur = 0.10f;  // 0..1, subtle by default
  float backgroundScrim = 0.16f; // 0..1, light legibility scrim

  AnimPreset preset = AnimPreset::Expressive;
  double speed = 1.0;
  bool bouncy = true;
  bool blurAnimation = true;

  bool morphShapes = true; // false -> simple dots
  double idleTimeoutSec = 12.0;
  bool showStatusRow = true;

  bool showNotifications = true;
  int maxNotifications = 3;
  int notificationMaxAgeSec = 1800; // history is persistent; show recent only
  std::string notificationStateFile; // optional override
  bool showPower = true;

  std::string wallpaperOverride; // optional absolute path
  std::string wallpaperPath;     // resolved
};

std::string configHome();
std::string stateHome();
std::string cacheHome();
std::string expandUser(const std::string &p);

// Reads ~/.config/logical/lock.json (+ wallpaper.json for the wallpaper path).
LockConfig loadConfig();
// Reads matugen colors from the same locations as the other logical-* apps,
// preferring the freshest live file. Missing roles are derived with tonal mixes.
Palette loadPalette();
Rgba clockColor(const Palette &p, const std::string &role);

} // namespace llock
