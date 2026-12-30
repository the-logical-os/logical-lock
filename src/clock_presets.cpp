#include "clock_presets.h"

#include <algorithm>
#include <cstdio>

namespace llock {

namespace {

constexpr ClockPresetSpec kPresets[] = {
    {
        "stacked_bold",
        "Stacked Bold",
        "Chunky two-line numerals with tight leading",
        ClockPresetLayout::Stacked,
        "Rubik",
        "Nunito",
        900,
        100,
        0,
        0.00f,
        112.f,
        0.85f,
        18.f,
        18.f,
        1.00f,
        "Sans",
    },
    {
        "tall_condensed",
        "Tall Condensed",
        "Dramatic narrow stacked display numerals",
        ClockPresetLayout::Stacked,
        "Barlow Condensed",
        "Oswald",
        700,
        75,
        0,
        0.00f,
        132.f,
        0.85f,
        17.f,
        18.f,
        1.04f,
        "Sans",
    },
    {
        "expressive_rounded",
        "Expressive Rounded",
        "Playful heavy rounded horizontal numerals",
        ClockPresetLayout::Horizontal,
        "Fredoka",
        "Quicksand",
        700,
        100,
        100,
        0.00f,
        92.f,
        0.f,
        17.f,
        16.f,
        0.98f,
        "URW Gothic",
    },
    {
        "editorial_serif",
        "Editorial Serif",
        "High-contrast display serif numerals",
        ClockPresetLayout::Horizontal,
        "Fraunces",
        "Playfair Display",
        700,
        100,
        0,
        0.00f,
        88.f,
        0.f,
        17.f,
        16.f,
        0.96f,
        "Serif",
    },
    {
        "clean_geometric",
        "Clean Geometric",
        "Crisp minimal time paired with a side date",
        ClockPresetLayout::EditorialSide,
        "Plus Jakarta Sans",
        "Inter",
        600,
        100,
        0,
        0.00f,
        86.f,
        0.f,
        17.f,
        14.f,
        0.94f,
        "Sans",
    },
    {
        "retro_mono",
        "Retro Mono",
        "Sharp tabular monospace numerals",
        ClockPresetLayout::Horizontal,
        "JetBrains Mono",
        "Space Mono",
        700,
        100,
        0,
        0.00f,
        84.f,
        0.f,
        16.f,
        16.f,
        0.90f,
        "Monospace",
    },
};

constexpr size_t kPresetCount = sizeof(kPresets) / sizeof(kPresets[0]);

const char *mapLegacyAlias(std::string_view id) {
  if (id == "stacked")
    return "stacked_bold";
  if (id == "condensed" || id == "tall")
    return "tall_condensed";
  if (id == "side" || id == "compact" || id == "editorial_side" || id == "clean_horizontal" ||
      id == "geometric")
    return "clean_geometric";
  if (id == "rounded" || id == "wide_display")
    return "expressive_rounded";
  if (id == "editorial" || id == "serif")
    return "editorial_serif";
  if (id == "mono" || id == "minimal" || id == "minimal_thin")
    return "retro_mono";
  return nullptr;
}

} // namespace

const ClockPresetSpec *digitalClockPresets(size_t &count) {
  count = kPresetCount;
  return kPresets;
}

bool isKnownDigitalPresetId(std::string_view id) {
  for (const auto &p : kPresets) {
    if (id == p.id)
      return true;
  }
  return mapLegacyAlias(id) != nullptr;
}

const ClockPresetSpec &digitalClockPresetById(std::string_view id) {
  for (const auto &p : kPresets) {
    if (id == p.id)
      return p;
  }
  if (const char *alias = mapLegacyAlias(id)) {
    for (const auto &p : kPresets) {
      if (std::string_view(alias) == p.id)
        return p;
    }
  }
  return kPresets[0];
}

std::string normalizeClockColorRole(std::string_view role) {
  if (role == "primary" || role == "on_surface" || role == "secondary" || role == "tertiary")
    return std::string(role);
  return "on_surface";
}

FormattedClock formatLockClock(int hour24Val, int minute, int second, bool hour24,
                               bool secondPrecision) {
  FormattedClock out;
  int h24 = std::clamp(hour24Val, 0, 23);
  int m = std::clamp(minute, 0, 59);
  int s = std::clamp(second, 0, 59);

  char buf[8];
  std::snprintf(buf, sizeof buf, "%02d", m);
  out.minText = buf;

  if (secondPrecision) {
    std::snprintf(buf, sizeof buf, "%02d", s);
    out.secText = buf;
  }

  std::string horizHour;
  if (hour24) {
    std::snprintf(buf, sizeof buf, "%02d", h24);
    out.hourText = buf;
    horizHour = buf;
  } else {
    int h12 = h24 % 12;
    if (h12 == 0)
      h12 = 12;
    std::snprintf(buf, sizeof buf, "%02d", h12);
    out.hourText = buf;
    horizHour = std::to_string(h12);
    out.amPmText = (h24 >= 12) ? "PM" : "AM";
  }

  out.timeText = horizHour + ":" + out.minText;
  if (secondPrecision)
    out.timeText += ":" + out.secText;
  if (!hour24)
    out.timeText += " " + out.amPmText;

  if (secondPrecision && !hour24)
    out.stackedSubText = ":" + out.secText + " " + out.amPmText;
  else if (secondPrecision)
    out.stackedSubText = ":" + out.secText;
  else if (!hour24)
    out.stackedSubText = out.amPmText;

  return out;
}

} // namespace llock
