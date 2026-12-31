#include "text_raster.h"
#include "icon_raster.h"

#include <cairo.h>
#include <pango/pangocairo.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <unordered_set>

namespace llock {

namespace {

std::string toLowerAscii(std::string s) {
  for (char &c : s)
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

std::string makeValidUtf8(const std::string &in) {
  if (g_utf8_validate(in.c_str(), static_cast<gssize>(in.size()), nullptr))
    return in;
  gchar *clean = g_utf8_make_valid(in.c_str(), static_cast<gssize>(in.size()));
  if (!clean)
    return "";
  std::string out(clean);
  g_free(clean);
  return out;
}

const std::unordered_set<std::string> &installedFamilies() {
  static std::unordered_set<std::string> cache;
  static bool loaded = false;
  if (!loaded) {
    loaded = true;
    PangoFontMap *fm = pango_cairo_font_map_get_default();
    if (fm) {
      PangoFontFamily **fams = nullptr;
      int n = 0;
      pango_font_map_list_families(fm, &fams, &n);
      for (int i = 0; i < n; ++i) {
        if (fams[i]) {
          if (const char *name = pango_font_family_get_name(fams[i]))
            cache.insert(toLowerAscii(name));
        }
      }
      g_free(fams);
    }
  }
  return cache;
}

double safePx(double px) {
  if (!std::isfinite(px) || px <= 0.0)
    return 16.0;
  return std::clamp(px, 1.0, 1024.0);
}

cairo_font_options_t *makeFontOptions() {
  cairo_font_options_t *fo = cairo_font_options_create();
  if (!fo)
    return nullptr;
  cairo_font_options_set_antialias(fo, CAIRO_ANTIALIAS_GRAY);
  cairo_font_options_set_hint_metrics(fo, CAIRO_HINT_METRICS_OFF);
  cairo_font_options_set_hint_style(fo, CAIRO_HINT_STYLE_NONE);
  return fo;
}

void applyFontOptions(cairo_t *cr) {
  cairo_font_options_t *fo = makeFontOptions();
  if (!fo)
    return;
  cairo_set_font_options(cr, fo);
  cairo_font_options_destroy(fo);
}

PangoLayout *makeLayout(cairo_t *cr, const std::string &text, const FontSpec &s) {
  PangoLayout *layout = pango_cairo_create_layout(cr);
  if (!layout)
    return nullptr;
  if (PangoContext *ctx = pango_layout_get_context(layout)) {
    // Pin resolution to 96 DPI so host Xft/fontconfig DPI never causes 1.333x inflation.
    pango_cairo_context_set_resolution(ctx, 96.0);
    if (cairo_font_options_t *fo = makeFontOptions()) {
      pango_cairo_context_set_font_options(ctx, fo);
      cairo_font_options_destroy(fo);
    }
    pango_layout_context_changed(layout);
  }
  std::string fam = s.family.empty() ? "Sans" : s.family;
  double px = safePx(s.px);
  int wt = std::clamp(s.weight, 1, 1000);

  PangoFontDescription *fd = pango_font_description_from_string(fam.c_str());
  pango_font_description_set_absolute_size(fd, px * PANGO_SCALE);
  pango_font_description_set_weight(fd, static_cast<PangoWeight>(wt));
  if (s.variable) {
    char varBuf[128];
    if (s.isSymbol) {
      float fill = std::clamp(std::isfinite(s.fill) ? s.fill : 0.f, 0.f, 1.f);
      // Truncate FILL to 0.1 steps matching MaterialSymbol.qml (locale-independent).
      int fillTenths = std::clamp(int(std::round(fill * 10.f)), 0, 10);
      int symWt = 400 + fillTenths * 20;
      std::snprintf(varBuf, sizeof varBuf, "FILL=%d.%d,wght=%d,opsz=%d", fillTenths / 10,
                    fillTenths % 10, symWt, int(std::round(px)));
      pango_font_description_set_variations(fd, varBuf);
    } else {
      std::string var = "wght=" + std::to_string(wt);
      if (s.width > 0)
        var += ",wdth=" + std::to_string(std::clamp(s.width, 25, 250));
      if (s.round >= 0)
        var += ",ROND=" + std::to_string(std::clamp(s.round, 0, 100));
      pango_font_description_set_variations(fd, var.c_str());
    }
  }
  pango_layout_set_font_description(layout, fd);
  pango_font_description_free(fd);
  pango_layout_set_text(layout, text.c_str(), static_cast<int>(text.size()));

  TextAlign al = s.center ? TextAlign::Center : s.align;
  if (al == TextAlign::Center)
    pango_layout_set_alignment(layout, PANGO_ALIGN_CENTER);
  else if (al == TextAlign::Right)
    pango_layout_set_alignment(layout, PANGO_ALIGN_RIGHT);
  else
    pango_layout_set_alignment(layout, PANGO_ALIGN_LEFT);

  if (std::isfinite(s.lineSpacing) && s.lineSpacing != 1.0 && s.lineSpacing > 0.2 &&
      s.lineSpacing < 5.0) {
    pango_layout_set_line_spacing(layout, float(s.lineSpacing));
  }
  if (s.maxWidth > 0) {
    pango_layout_set_width(layout, std::min(s.maxWidth, 8192) * PANGO_SCALE);
    pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
  }
  const bool hasLetterSpacing =
      std::isfinite(s.letterSpacingEm) && std::fabs(s.letterSpacingEm) > 1e-4;
  if (s.tabularDigits || hasLetterSpacing) {
    PangoAttrList *alList = pango_attr_list_new();
    if (hasLetterSpacing) {
      int lsPango = int(std::round(s.letterSpacingEm * px * double(PANGO_SCALE)));
      PangoAttribute *ls = pango_attr_letter_spacing_new(lsPango);
      ls->start_index = 0;
      ls->end_index = PANGO_ATTR_INDEX_TO_TEXT_END;
      pango_attr_list_insert(alList, ls);
    }
    if (s.tabularDigits) {
      size_t i = 0;
      while (i < text.size()) {
        if (text[i] >= '0' && text[i] <= '9') {
          size_t start = i;
          while (i < text.size() && text[i] >= '0' && text[i] <= '9')
            ++i;
          PangoAttribute *a = pango_attr_font_features_new("tnum");
          a->start_index = static_cast<guint>(start);
          a->end_index = static_cast<guint>(i);
          pango_attr_list_insert(alList, a);
        } else {
          ++i;
        }
      }
    }
    pango_layout_set_attributes(layout, alList);
    pango_attr_list_unref(alList);
  }
  return layout;
}

} // namespace

bool hasFontFamily(const std::string &family) {
  if (family.empty())
    return false;
  const auto &fams = installedFamilies();
  return fams.find(toLowerAscii(family)) != fams.end();
}

std::string resolveFontFamily(const std::string &preferred, const std::string &fallback) {
  return resolveFontFamily(preferred, fallback, "Sans");
}

std::string resolveFontFamily(const std::string &preferred, const std::string &fallback,
                              const std::string &genericFallback) {
  if (!preferred.empty() && hasFontFamily(preferred))
    return preferred;
  if (!fallback.empty() && hasFontFamily(fallback))
    return fallback;
  if (!genericFallback.empty()) {
    // Pango resolves generic CSS-style family aliases such as Sans/Serif/Monospace.
    if (genericFallback == "Sans" || genericFallback == "Serif" ||
        genericFallback == "Monospace" || hasFontFamily(genericFallback))
      return genericFallback;
  }
  return "Sans";
}

std::string fontKey(const std::string &text, const FontSpec &s) {
  double px = safePx(s.px);
  int alignCode = s.center ? 1 : int(s.align);
  int lsKey = int(std::round(std::isfinite(s.letterSpacingEm) ? s.letterSpacingEm * 1000.0 : 0.0));
  return text + '|' + s.family + '|' + std::to_string(int(std::round(px * 10.0))) + '|' +
         std::to_string(s.weight) + '|' + std::to_string(s.width) + '|' +
         std::to_string(s.round) + '|' + (s.variable ? "v" : "s") + '|' +
         (s.isSymbol ? ("sym" + std::to_string(int(std::round(s.fill * 10.f)))) : "txt") + '|' +
         std::to_string(int(std::round(std::isfinite(s.lineSpacing) ? s.lineSpacing * 100.0 : 100.0))) +
         '|' + std::to_string(lsKey) + '|' + std::to_string(s.maxWidth) + '|' +
         std::to_string(alignCode) + '|' + std::to_string(s.padding) + (s.tabularDigits ? "t" : "p");
}

TextBitmap rasterizeText(const std::string &utf8, const FontSpec &spec) {
  TextBitmap out;
  if (utf8.empty())
    return out;
  std::string text = makeValidUtf8(utf8);
  if (text.empty())
    return out;

  // Pass 1: measure ink extents.
  cairo_surface_t *probe = cairo_image_surface_create(CAIRO_FORMAT_A8, 1, 1);
  if (!probe || cairo_surface_status(probe) != CAIRO_STATUS_SUCCESS) {
    if (probe)
      cairo_surface_destroy(probe);
    return out;
  }
  cairo_t *pcr = cairo_create(probe);
  if (!pcr || cairo_status(pcr) != CAIRO_STATUS_SUCCESS) {
    if (pcr)
      cairo_destroy(pcr);
    cairo_surface_destroy(probe);
    return out;
  }
  applyFontOptions(pcr);
  PangoLayout *pl = makeLayout(pcr, text, spec);
  PangoRectangle inkPango{};
  if (pl) {
    pango_layout_get_extents(pl, &inkPango, nullptr);
    g_object_unref(pl);
  }
  cairo_destroy(pcr);
  cairo_surface_destroy(probe);

  double ix0 = double(inkPango.x) / double(PANGO_SCALE);
  double iy0 = double(inkPango.y) / double(PANGO_SCALE);
  double ix1 = double(inkPango.x + inkPango.width) / double(PANGO_SCALE);
  double iy1 = double(inkPango.y + inkPango.height) / double(PANGO_SCALE);
  int x0 = int(std::floor(ix0));
  int y0 = int(std::floor(iy0));
  int inkW = std::max(1, int(std::ceil(ix1)) - x0);
  int inkH = std::max(1, int(std::ceil(iy1)) - y0);

  const int pad = std::clamp(spec.padding, 0, 64);
  int w = std::max(1, inkW + pad * 2);
  int h = std::max(1, inkH + pad * 2);
  if (w > 4096 || h > 4096)
    return out;

  cairo_surface_t *surf = cairo_image_surface_create(CAIRO_FORMAT_A8, w, h);
  if (!surf || cairo_surface_status(surf) != CAIRO_STATUS_SUCCESS) {
    if (surf)
      cairo_surface_destroy(surf);
    return out;
  }
  cairo_t *cr = cairo_create(surf);
  if (!cr || cairo_status(cr) != CAIRO_STATUS_SUCCESS) {
    if (cr)
      cairo_destroy(cr);
    cairo_surface_destroy(surf);
    return out;
  }
  applyFontOptions(cr);
  PangoLayout *layout = makeLayout(cr, text, spec);
  if (layout) {
    cairo_set_source_rgba(cr, 1, 1, 1, 1);
    cairo_move_to(cr, double(pad - x0), double(pad - y0));
    pango_cairo_show_layout(cr, layout);
    g_object_unref(layout);
  }
  cairo_surface_flush(surf);

  const uint8_t *src = cairo_image_surface_get_data(surf);
  int stride = cairo_image_surface_get_stride(surf);
  if (src && stride >= w) {
    out.w = w;
    out.h = h;
    out.inkW = inkW;
    out.inkH = inkH;
    out.pad = pad;
    out.alpha.resize(size_t(w) * size_t(h));
    for (int y = 0; y < h; ++y)
      std::copy(src + size_t(y) * stride, src + size_t(y) * stride + w,
                out.alpha.begin() + size_t(y) * w);
  }
  cairo_destroy(cr);
  cairo_surface_destroy(surf);
  return out;
}

TextBitmap rasterizeSymbol(const std::string &ligature, double px, bool filled) {
  double clampedPx = std::clamp(std::isfinite(px) ? px : 22.0, 4.0, 512.0);
  if (hasFontFamily("Material Symbols Rounded")) {
    FontSpec fs;
    fs.family = "Material Symbols Rounded";
    fs.px = clampedPx;
    fs.weight = filled ? 600 : 400;
    fs.variable = true;
    fs.isSymbol = true;
    fs.fill = filled ? 1.f : 0.f;
    fs.padding = 2;
    TextBitmap bm = rasterizeText(ligature, fs);
    if (!bm.empty())
      return bm;
  }
  IconBitmap ib = rasterizeMaterialSymbolFallback(ligature, int(std::ceil(clampedPx)), filled);
  if (ib.empty())
    return TextBitmap{};
  TextBitmap out;
  out.w = ib.w;
  out.h = ib.h;
  out.inkW = ib.w;
  out.inkH = ib.h;
  out.pad = 0;
  out.alpha.resize(size_t(ib.w) * size_t(ib.h));
  for (size_t i = 0; i < out.alpha.size(); ++i)
    out.alpha[i] = ib.rgba[i * 4 + 3];
  return out;
}

} // namespace llock
