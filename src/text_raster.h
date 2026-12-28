// Cairo/Pango offscreen text & Material Symbol rasterizer: produces an 8-bit coverage bitmap.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace llock {

enum class TextAlign { Left, Center, Right };

struct FontSpec {
  std::string family = "Google Sans Flex";
  double px = 48;       // absolute pixel size (device pixels)
  int weight = 400;     // CSS-style 1..1000
  int width = 0;        // wdth axis (percent), 0 = unset
  int round = -1;       // ROND axis, <0 = unset
  bool variable = true; // emit font-variations
  bool isSymbol = false;
  float fill = 0.f;     // Material Symbols FILL axis (0..1)
  double lineSpacing = 1.0;
  double letterSpacingEm = 0.0; // tracking in em units (applied via Pango attr)
  bool center = false;  // legacy alias for TextAlign::Center
  TextAlign align = TextAlign::Left;
  bool tabularDigits = false; // apply tnum to ASCII digit runs only
  int maxWidth = 0;     // >0 ellipsizes/wraps to this width (device px)
  int padding = 6;      // transparent border padding (device px)
};

struct TextBitmap {
  int w = 0, h = 0;
  int inkW = 0, inkH = 0, pad = 0; // exact subpixel-rounded ink bounds & border padding
  std::vector<uint8_t> alpha; // w*h, row-major, straight coverage
  bool empty() const { return w <= 0 || h <= 0 || alpha.empty(); }
};

bool hasFontFamily(const std::string &family);
std::string resolveFontFamily(const std::string &preferred, const std::string &fallback);
std::string resolveFontFamily(const std::string &preferred, const std::string &fallback,
                              const std::string &genericFallback);
TextBitmap rasterizeText(const std::string &utf8, const FontSpec &spec);
TextBitmap rasterizeSymbol(const std::string &ligature, double px, bool filled);
std::string fontKey(const std::string &text, const FontSpec &s);

} // namespace llock
