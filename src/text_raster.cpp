#include "text_raster.h"

#include <cairo.h>
#include <pango/pangocairo.h>

#include <algorithm>
#include <cmath>

namespace llock {

std::string fontKey(const std::string &text, const FontSpec &s) {
  return text + '|' + s.family + '|' + std::to_string(int(s.px * 10)) + '|' +
         std::to_string(s.weight) + '|' + std::to_string(s.width) + '|' +
         std::to_string(s.round) + '|' + (s.variable ? "v" : "s") + '|' +
         std::to_string(int(s.lineSpacing * 100)) + '|' +
         std::to_string(s.maxWidth) + (s.center ? "c" : "l") +
         (s.tabularDigits ? "t" : "p");
}

static void applyFontOptions(cairo_t *cr) {
  // Identical options on the measurement and rendering passes prevent glyph
  // clipping / doubling artifacts when ink extents are used as the canvas size.
  cairo_font_options_t *fo = cairo_font_options_create();
  cairo_font_options_set_antialias(fo, CAIRO_ANTIALIAS_GRAY);
  cairo_font_options_set_hint_metrics(fo, CAIRO_HINT_METRICS_OFF);
  cairo_font_options_set_hint_style(fo, CAIRO_HINT_STYLE_NONE);
  cairo_set_font_options(cr, fo);
  cairo_font_options_destroy(fo);
}

static PangoLayout *makeLayout(cairo_t *cr, const std::string &text, const FontSpec &s) {
  PangoLayout *layout = pango_cairo_create_layout(cr);
  PangoFontDescription *fd = pango_font_description_from_string(s.family.c_str());
  pango_font_description_set_absolute_size(fd, s.px * PANGO_SCALE);
  pango_font_description_set_weight(fd, static_cast<PangoWeight>(std::clamp(s.weight, 1, 1000)));
  if (s.variable) {
    std::string var = "wght=" + std::to_string(std::clamp(s.weight, 1, 1000));
    if (s.width > 0)
      var += ",wdth=" + std::to_string(s.width);
    if (s.round >= 0)
      var += ",ROND=" + std::to_string(s.round);
    pango_font_description_set_variations(fd, var.c_str());
  }
  pango_layout_set_font_description(layout, fd);
  pango_font_description_free(fd);
  pango_layout_set_text(layout, text.c_str(), -1);
  pango_layout_set_alignment(layout, s.center ? PANGO_ALIGN_CENTER : PANGO_ALIGN_LEFT);
  if (s.lineSpacing != 1.0)
    pango_layout_set_line_spacing(layout, float(s.lineSpacing));
  if (s.maxWidth > 0) {
    pango_layout_set_width(layout, s.maxWidth * PANGO_SCALE);
    pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
  }
  if (s.tabularDigits) {
    PangoAttrList *al = pango_attr_list_new();
    // Apply tnum strictly to contiguous ASCII digit runs.
    size_t i = 0;
    while (i < text.size()) {
      if (text[i] >= '0' && text[i] <= '9') {
        size_t start = i;
        while (i < text.size() && text[i] >= '0' && text[i] <= '9')
          ++i;
        PangoAttribute *a = pango_attr_font_features_new("tnum");
        a->start_index = static_cast<guint>(start);
        a->end_index = static_cast<guint>(i);
        pango_attr_list_insert(al, a);
      } else {
        ++i;
      }
    }
    pango_layout_set_attributes(layout, al);
    pango_attr_list_unref(al);
  }
  return layout;
}

TextBitmap rasterizeText(const std::string &text, const FontSpec &spec) {
  TextBitmap out;
  if (text.empty())
    return out;

  // Pass 1: measure ink extents.
  cairo_surface_t *probe = cairo_image_surface_create(CAIRO_FORMAT_A8, 1, 1);
  cairo_t *pcr = cairo_create(probe);
  applyFontOptions(pcr);
  PangoLayout *pl = makeLayout(pcr, text, spec);
  PangoRectangle ink;
  pango_layout_get_pixel_extents(pl, &ink, nullptr);
  g_object_unref(pl);
  cairo_destroy(pcr);
  cairo_surface_destroy(probe);

  const int pad = 6;
  int w = std::max(1, ink.width + pad * 2);
  int h = std::max(1, ink.height + pad * 2);
  if (w > 8192 || h > 8192)
    return out;

  cairo_surface_t *surf = cairo_image_surface_create(CAIRO_FORMAT_A8, w, h);
  cairo_t *cr = cairo_create(surf);
  applyFontOptions(cr);
  PangoLayout *layout = makeLayout(cr, text, spec);
  cairo_set_source_rgba(cr, 1, 1, 1, 1);
  cairo_move_to(cr, pad - ink.x, pad - ink.y);
  pango_cairo_show_layout(cr, layout);
  g_object_unref(layout);
  cairo_surface_flush(surf);

  out.w = w;
  out.h = h;
  out.alpha.resize(size_t(w) * h);
  const uint8_t *src = cairo_image_surface_get_data(surf);
  int stride = cairo_image_surface_get_stride(surf);
  for (int y = 0; y < h; ++y)
    std::copy(src + size_t(y) * stride, src + size_t(y) * stride + w,
              out.alpha.begin() + size_t(y) * w);

  cairo_destroy(cr);
  cairo_surface_destroy(surf);
  return out;
}

} // namespace llock
