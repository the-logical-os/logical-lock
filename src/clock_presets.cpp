#include "clock_presets.h"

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

std::string normalizeDigitalSize(std::string_view s) {
  if (s == "small" || s == "medium" || s == "large")
    return std::string(s);
  return "medium";
}

ClockSizePreset parseClockSizePreset(std::string_view sizeId) {
  if (sizeId == "small")
    return ClockSizePreset::Small;
  if (sizeId == "large")
    return ClockSizePreset::Large;
  return ClockSizePreset::Medium;
}

float digitalSizeMultiplier(std::string_view sizeId) {
  switch (parseClockSizePreset(sizeId)) {
  case ClockSizePreset::Small:
    return 0.78f;
  case ClockSizePreset::Large:
    return 1.28f;
  case ClockSizePreset::Medium:
  default:
    return 1.00f;
  }
}

std::string normalizeClockColorRole(std::string_view role) {
  if (role == "primary" || role == "on_surface" || role == "secondary" || role == "tertiary")
    return std::string(role);
  return "on_surface";
}

} // namespace llock
