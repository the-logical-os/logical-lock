// Cairo/Pango offscreen text rasteriser: produces an 8-bit coverage bitmap.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace llock {

struct FontSpec {
  std::string family = "Google Sans Flex";
  double px = 48;       // absolute pixel size (device pixels)
  int weight = 400;     // CSS-style 1..1000
  int width = 0;        // wdth axis (percent), 0 = unset
  int round = -1;       // ROND axis, <0 = unset
  bool variable = true; // emit font-variations
  double lineSpacing = 1.0;
  bool center = false;  // centre multi-line text
  bool tabularDigits = false; // apply tnum to digit runs only
  int maxWidth = 0;     // >0 ellipsizes a single line to this width (device px)
};

struct TextBitmap {
  int w = 0, h = 0;
  std::vector<uint8_t> alpha; // w*h, row-major, straight coverage
  bool empty() const { return w <= 0 || h <= 0; }
};

TextBitmap rasterizeText(const std::string &utf8, const FontSpec &spec);
std::string fontKey(const std::string &text, const FontSpec &s);

} // namespace llock
