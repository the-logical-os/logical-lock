#include "clock_presets.h"

namespace llock {

namespace {

constexpr ClockPresetSpec kPresets[] = {
    {
        "stacked_bold",
        "Stacked Bold",
        "Chunky two-line numerals with tight leading",
        ClockPresetLayout::Stacked,
        "Google Sans Flex",
        "Adwaita Sans",
        800,
        100,
        45,
        -0.03f,
        114.f,
        0.07f,
        17.f,
        13.f,
        1.00f,
    },
    {
        "tall_condensed",
        "Tall Condensed",
        "Dramatic narrow stacked display numerals",
        ClockPresetLayout::Stacked,
        "Google Sans Flex",
        "PT Sans Narrow",
        650,
        55,
        0,
        -0.02f,
        122.f,
        0.06f,
        17.f,
        13.f,
        1.06f,
    },
    {
        "clean_horizontal",
        "Clean Horizontal",
        "Balanced single-line time with crisp spacing",
        ClockPresetLayout::Horizontal,
        "Google Sans Flex",
        "Adwaita Sans",
        450,
        100,
        0,
        -0.01f,
        86.f,
        0.f,
        17.f,
        12.f,
        1.00f,
    },
    {
        "expressive_rounded",
        "Expressive Rounded",
        "Playful soft heavy numerals",
        ClockPresetLayout::Stacked,
        "Google Sans Flex",
        "Comfortaa",
        750,
        105,
        100,
        -0.01f,
        106.f,
        0.08f,
        17.f,
        13.f,
        0.96f,
    },
    {
        "editorial_side",
        "Editorial Side",
        "Compact time paired with side date column",
        ClockPresetLayout::EditorialSide,
        "Google Sans Flex",
        "Noto Serif",
        550,
        90,
        0,
        0.00f,
        76.f,
        0.f,
        16.f,
        14.f,
        0.92f,
    },
    {
        "minimal_thin",
        "Minimal Thin",
        "Airy lightweight modern horizontal numerals",
        ClockPresetLayout::Horizontal,
        "Google Sans Flex",
        "Adwaita Sans",
        250,
        100,
        20,
        0.02f,
        88.f,
        0.f,
        16.f,
        12.f,
        1.00f,
    },
    {
        "wide_display",
        "Wide Display",
        "Bold extended horizontal statement numerals",
        ClockPresetLayout::Horizontal,
        "Google Sans Flex",
        "Montserrat",
        750,
        135,
        25,
        0.02f,
        76.f,
        0.f,
        16.f,
        12.f,
        0.88f,
    },
};

constexpr size_t kPresetCount = sizeof(kPresets) / sizeof(kPresets[0]);

const char *mapLegacyAlias(std::string_view id) {
  if (id == "stacked")
    return "stacked_bold";
  if (id == "condensed" || id == "tall")
    return "tall_condensed";
  if (id == "side")
    return "editorial_side";
  if (id == "compact")
    return "clean_horizontal";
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
  return false;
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
    return 0.82f;
  case ClockSizePreset::Large:
    return 1.18f;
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
