// Offscreen app-icon rasteriser for redacted lockscreen notifications.
// Produces a square premultiplied RGBA8 bitmap ready for GL upload.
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

} // namespace llock
