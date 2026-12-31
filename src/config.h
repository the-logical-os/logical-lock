// Configuration, Material 3 palette & Appearance color derivation for logical-lock.
#pragma once
#include <string>

namespace llock {

inline constexpr float kDefaultBlurRadius = 100.f;
inline constexpr float kDefaultVeilOpacity = 0.30f;
inline constexpr int kMaxNotificationGroups = 3;

struct Rgba {
  float r = 0, g = 0, b = 0, a = 1;
};
Rgba sanitizeColor(Rgba c);
Rgba mix(Rgba x, Rgba y, float t);    // t = weight of y
Rgba qMix(Rgba c1, Rgba c2, float p); // QML ColorUtils.mix: p = weight of c1
Rgba withAlpha(Rgba c, float a);
Rgba transparentize(Rgba c, float p); // QML ColorUtils.transparentize: a * (1 - p)
Rgba solveOverlayColor(Rgba base, Rgba target, float overlayOpacity);
float hslLightness(Rgba c);
bool parseHexColor(const std::string &hex, Rgba &out);

// Full Material 3 tonal hierarchy (dark baseline matching ii/ Appearance.qml).
struct Palette {
  Rgba background{0.0784f, 0.0745f, 0.0745f, 1};                // #141313
  Rgba onBackground{0.9020f, 0.8824f, 0.8824f, 1};              // #e6e1e1
  Rgba surface{0.0784f, 0.0745f, 0.0745f, 1};                   // #141313
  Rgba surfaceContainerLowest{0.0588f, 0.0549f, 0.0549f, 1};    // #0f0e0e
  Rgba surfaceContainerLow{0.1098f, 0.1059f, 0.1098f, 1};       // #1c1b1c
  Rgba surfaceContainer{0.1255f, 0.1216f, 0.1255f, 1};          // #201f20
  Rgba surfaceContainerHigh{0.1686f, 0.1647f, 0.1647f, 1};      // #2b2a2a
  Rgba surfaceContainerHighest{0.2118f, 0.2039f, 0.2078f, 1};   // #363435

  Rgba onSurface{0.9020f, 0.8824f, 0.8824f, 1};                 // #e6e1e1
  Rgba onSurfaceVariant{0.7961f, 0.7725f, 0.7922f, 1};          // #cbc5ca

  Rgba primary{0.7961f, 0.7686f, 0.7961f, 1};                   // #cbc4cb
  Rgba onPrimary{0.1961f, 0.1843f, 0.2039f, 1};                 // #322f34
  Rgba primaryContainer{0.1765f, 0.1647f, 0.1843f, 1};          // #2d2a2f
  Rgba onPrimaryContainer{0.7373f, 0.7137f, 0.7373f, 1};        // #bcb6bc

  Rgba secondary{0.7922f, 0.7725f, 0.7843f, 1};                 // #cac5c8
  Rgba onSecondary{0.1961f, 0.1882f, 0.1961f, 1};               // #323032
  Rgba secondaryContainer{0.3020f, 0.2941f, 0.3020f, 1};        // #4d4b4d
  Rgba onSecondaryContainer{0.9255f, 0.9020f, 0.9137f, 1};      // #ece6e9

  Rgba tertiary{0.8196f, 0.7647f, 0.7765f, 1};                  // #d1c3c6
  Rgba onTertiary{0.2157f, 0.1804f, 0.1882f, 1};                // #372e30
  Rgba tertiaryContainer{0.1922f, 0.1608f, 0.1686f, 1};         // #31292b
  Rgba onTertiaryContainer{0.7569f, 0.7059f, 0.7176f, 1};       // #c1b4b7

  Rgba error{1.0000f, 0.7059f, 0.6706f, 1};                     // #ffb4ab
  Rgba onError{0.4118f, 0.0000f, 0.0196f, 1};                   // #690005
  Rgba errorContainer{0.5765f, 0.0000f, 0.0392f, 1};            // #93000a
  Rgba onErrorContainer{1.0000f, 0.8549f, 0.8392f, 1};          // #ffdad6

  Rgba outline{0.5804f, 0.5608f, 0.5804f, 1};                   // #948f94
  Rgba outlineVariant{0.2863f, 0.2745f, 0.2902f, 1};            // #49464a
  Rgba shadow{0.0f, 0.0f, 0.0f, 1};                             // #000000
};

// Derived colors matching ii/modules/common/Appearance.qml.
struct AppearanceColors {
  Rgba colLayer0Base;
  Rgba colLayer0;
  Rgba colOnLayer0;
  Rgba colLayer1;
  Rgba colOnLayer1;
  Rgba colLayer1Hover;
  Rgba colLayer1Active;
  Rgba colSurfaceContainer;
  Rgba colPrimary;
  Rgba colOnPrimary;
  Rgba colPrimaryHover;
  Rgba colPrimaryActive;
  Rgba colSecondaryContainer;
  Rgba colOnSecondaryContainer;
  Rgba colSecondaryContainerHover;
  Rgba colSecondaryContainerActive;
  Rgba colTertiaryContainer;
  Rgba colOnTertiaryContainer;
  Rgba colOnSurfaceVariant;
  Rgba colSubtext;
  Rgba colShadow;
  Rgba colError;
  Rgba colOnError;
};

AppearanceColors deriveAppearance(const Palette &p, bool extraBackgroundTint = true);

struct DigitalConfig {
  std::string preset = "stacked_bold";  // curated preset ID
  std::string colorRole = "on_surface"; // primary | on_surface | secondary | tertiary
  bool showDate = true;
  bool animateChange = true;
};

struct LockConfig {
  // Time format inherited from system.json (General settings)
  bool hour24 = true;
  bool secondPrecision = false;
  std::string timeFormat = "hh:mm";

  // Font families matching Appearance.qml / Config.qml
  std::string fontMain = "Google Sans Flex";
  std::string fontNumbers = "Google Sans Flex";
  std::string fontExpressive = "Space Grotesk";

  DigitalConfig digital;

  bool quoteEnable = false;
  std::string quoteText;

  // Background blur (Dual-Kawase intensity & veil are fixed internal defaults)
  bool blurEnable = true;
  bool extraBackgroundTint = true;

  // Display & Security
  bool materialShapeChars = true;
  double idleTimeoutSec = 10.0;        // LockContext.qml passwordClearTimer: 10000ms
  bool requirePasswordToPower = false;
  bool showPower = true;
  int batteryLowPercent = 20;

  // Redacted notifications (opt-in; count cap is hardcoded to kMaxNotificationGroups)
  bool showNotifications = false;
  int notificationMaxAgeSec = 1800;
  std::string notificationStateFile;

  std::string wallpaperOverride;
  std::string wallpaperPath;
};

std::string configHome();
std::string stateHome();
std::string cacheHome();
std::string expandUser(const std::string &p);
// Rejects NUL bytes, ASCII control chars, and ".." path traversal components.
bool isSafeLocalPath(const std::string &path);
// Fails closed when startup lock.json was corrupt or unreadable.
void applyStartupConfigFailClosed(LockConfig &cfg, bool loadOk);

// Parses lock config JSON onto `inOut`. Returns false and leaves `inOut`
// unchanged on empty/corrupt/non-object JSON.
bool parseConfigJson(const std::string &jsonText, LockConfig &inOut);

// Loads defaults -> system.json -> lock.json -> wallpaper.json.
// If lock.json exists and is corrupt/unreadable, returns false and retains `inOut`.
bool loadConfigSafe(LockConfig &inOut);
LockConfig loadConfig();

// Parses a matugen palette JSON file into `out`. Returns false if invalid.
bool loadPaletteFromFile(const std::string &path, Palette &out);
// Loads matugen colors following LOGICAL_SETTINGS.md priority order.
// Returns false and leaves `inOut` untouched if no valid palette file is found.
bool loadPaletteSafe(Palette &inOut);
Palette loadPalette();

Rgba clockColor(const Palette &p, const std::string &role);

} // namespace llock
