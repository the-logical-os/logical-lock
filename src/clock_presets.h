// Curated Android Material 3 Expressive digital clock presets shared by
// logical-lock and the logical-settings clock picker plugin.
#pragma once
#include <cstddef>
#include <string>
#include <string_view>

namespace llock {

enum class ClockPresetLayout { Stacked, Horizontal, EditorialSide };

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
  float basePx;          // logical px at u=1.0 before size multiplier
  float lineGapRatio;    // stacked leading: baseline-to-baseline advance as fraction of fontPx
  float datePx;          // logical date px at u=1.0 before size multiplier
  float dateGapPx;       // positive ink-to-ink gap between clock & date at u=1.0
  float previewScale;    // multiplier for miniature tile preview inside picker
  const char *genericFallback = "Sans"; // used when preferred & fallback are not installed
};

struct FormattedClock {
  std::string hourText;       // 2-digit hour ("09" / "14" / "12") for stacked alignment
  std::string minText;        // 2-digit minute ("30")
  std::string secText;        // 2-digit second ("45") when secondPrecision, else ""
  std::string amPmText;       // "AM"/"PM" when !hour24, else ""
  std::string timeText;       // e.g. "14:05", "14:05:09", "2:05 PM", "2:05:09 PM"
  std::string stackedSubText; // "", ":09", "PM", or ":09 PM"
};

inline constexpr const char *kDefaultDigitalPresetId = "stacked_bold";
inline constexpr float kDigitalClockSizeMultiplier = 1.28f; // locked to Large

const ClockPresetSpec *digitalClockPresets(size_t &count);
const ClockPresetSpec &digitalClockPresetById(std::string_view id);
bool isKnownDigitalPresetId(std::string_view id);

std::string normalizeClockColorRole(std::string_view role);
FormattedClock formatLockClock(int hour24Val, int minute, int second, bool hour24,
                               bool secondPrecision);

} // namespace llock
