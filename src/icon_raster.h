// Offscreen app-icon and Material Symbol vector fallback rasterizers.
// Produces square premultiplied RGBA8 bitmaps ready for GL upload.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace llock {

struct IconBitmap {
  int w = 0, h = 0;
  std::vector<uint8_t> rgba; // premultiplied RGBA8
  bool empty() const { return w <= 0 || h <= 0 || rgba.empty(); }
};

IconBitmap rasterizeAppIcon(const std::string &spec, int px);

// Clean Cairo vector fallback for all 13 Material Symbols used by the lockscreen
// when the "Material Symbols Rounded" font is unavailable.
IconBitmap rasterizeMaterialSymbolFallback(const std::string &name, int px, bool filled);

} // namespace llock
