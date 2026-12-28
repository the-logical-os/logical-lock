// Curated Android Material 3 Expressive digital clock presets shared by
// logical-lock and the logical-settings clock picker plugin.
#pragma once
#include <cstddef>
#include <string>
#include <string_view>

namespace llock {

enum class ClockPresetLayout { Stacked, Horizontal, EditorialSide };
enum class ClockSizePreset { Small, Medium, Large };

struct ClockPresetSpec {
  const char *id;
  const char *name;
  const char *description;
  ClockPresetLayout layout;
  const char *preferredFont;
  const char *fallbackFont;
  int weight;            // 100..900
  int width;             // wdth axis (25..150)
  int roundness;         // ROND axis (0..100)
  float letterSpacingEm; // tracking in em
  float basePx;          // logical px at Medium size & u=1.0
  float lineGapRatio;    // stacked leading: baseline-to-baseline advance as fraction of fontPx
  float datePx;          // logical date px at u=1.0
  float dateGapPx;       // positive ink-to-ink gap between clock & date at u=1.0
  float previewScale;    // multiplier for miniature tile preview inside picker
  const char *genericFallback = "Sans"; // used when preferred & fallback are not installed
};

inline constexpr const char *kDefaultDigitalPresetId = "stacked_bold";

const ClockPresetSpec *digitalClockPresets(size_t &count);
const ClockPresetSpec &digitalClockPresetById(std::string_view id);
bool isKnownDigitalPresetId(std::string_view id);

std::string normalizeDigitalSize(std::string_view s);
float digitalSizeMultiplier(std::string_view sizeId);
ClockSizePreset parseClockSizePreset(std::string_view sizeId);

std::string normalizeClockColorRole(std::string_view role);

} // namespace llock
