// Native Cairo + logical-ui plugin for logical-settings:
// Android Material 3 Expressive digital clock preset card picker.
#include <logical-settings/PluginAPI.hpp>

#include <cairo/cairo.h>
#include <linux/input-event-codes.h>
#include <pango/pangocairo.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <unordered_set>
#include <vector>

#include "clock_presets.h"
#include "json.h"

namespace {

using llock::ClockPresetLayout;
using llock::ClockPresetSpec;
using llock::Json;

constexpr double kPadX = 16.0;
constexpr double kPadY = 14.0;
constexpr double kTileSize = 74.0;
constexpr double kTileGap = 12.0;
constexpr double kHeaderH = 38.0;
constexpr double kDividerGap = 16.0;
constexpr double kColorRowH = 40.0;
constexpr double kSizeRowH = 42.0;
constexpr double kSwitchRowH = 52.0;
constexpr double kRowGap = 12.0;

struct ColorOption {
  const char *id;
  const char *label;
};

constexpr std::array<ColorOption, 4> kColorOptions = {{
    {"primary", "Primary"},
    {"on_surface", "Surface"},
    {"secondary", "Secondary"},
    {"tertiary", "Tertiary"},
}};

struct SizeOption {
  const char *id;
  const char *label;
};

constexpr std::array<SizeOption, 3> kSizeOptions = {{
    {"small", "Small"},
    {"medium", "Medium"},
    {"large", "Large"},
}};

std::string toLowerAscii(std::string s) {
  for (char &c : s)
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

bool hasInstalledFont(const std::string &family) {
  if (family.empty())
    return false;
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
  return cache.find(toLowerAscii(family)) != cache.end();
}

std::string resolvePreviewFont(const ClockPresetSpec &p) {
  if (p.preferredFont && hasInstalledFont(p.preferredFont))
    return p.preferredFont;
  if (p.fallbackFont && hasInstalledFont(p.fallbackFont))
    return p.fallbackFont;
  if (p.genericFallback) {
    std::string generic = p.genericFallback;
    if (generic == "Sans" || generic == "Serif" || generic == "Monospace" ||
        hasInstalledFont(generic))
      return generic;
  }
  return "Sans";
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

PangoLayout *makePreviewTextLayout(cairo_t *cr, const std::string &text,
                                   const std::string &fontFamily, double px, int weight, int width,
                                   int roundness, float letterSpacingEm) {
  PangoLayout *layout = pango_cairo_create_layout(cr);
  if (!layout)
    return nullptr;
  if (PangoContext *ctx = pango_layout_get_context(layout)) {
    pango_cairo_context_set_resolution(ctx, 96.0);
    if (cairo_font_options_t *fo = makeFontOptions()) {
      pango_cairo_context_set_font_options(ctx, fo);
      cairo_font_options_destroy(fo);
    }
    pango_layout_context_changed(layout);
  }
  int wt = std::clamp(weight, 100, 900);
  PangoFontDescription *fd = pango_font_description_from_string(fontFamily.c_str());
  pango_font_description_set_absolute_size(fd, px * PANGO_SCALE);
  pango_font_description_set_weight(fd, static_cast<PangoWeight>(wt));
  std::string vars = "wght=" + std::to_string(wt);
  if (width > 0)
    vars += ",wdth=" + std::to_string(std::clamp(width, 25, 250));
  if (roundness >= 0)
    vars += ",ROND=" + std::to_string(std::clamp(roundness, 0, 100));
  pango_font_description_set_variations(fd, vars.c_str());
  pango_layout_set_font_description(layout, fd);
  pango_font_description_free(fd);

  pango_layout_set_text(layout, text.c_str(), static_cast<int>(text.size()));
  pango_layout_set_alignment(layout, PANGO_ALIGN_CENTER);

  if (std::fabs(letterSpacingEm) > 1e-4f) {
    PangoAttrList *al = pango_attr_list_new();
    int ls = int(std::round(double(letterSpacingEm) * px * double(PANGO_SCALE)));
    PangoAttribute *attr = pango_attr_letter_spacing_new(ls);
    attr->start_index = 0;
    attr->end_index = PANGO_ATTR_INDEX_TO_TEXT_END;
    pango_attr_list_insert(al, attr);
    pango_layout_set_attributes(layout, al);
    pango_attr_list_unref(al);
  }
  return layout;
}

PangoLayout *makePreviewLayout(cairo_t *cr, const std::string &text, const ClockPresetSpec &preset,
                               const std::string &fontFamily, double px) {
  return makePreviewTextLayout(cr, text, fontFamily, px, preset.weight, preset.width,
                               preset.roundness, preset.letterSpacingEm);
}

void getInkBounds(PangoLayout *layout, double &x0, double &y0, double &w, double &h) {
  PangoRectangle ink{};
  pango_layout_get_extents(layout, &ink, nullptr);
  x0 = double(ink.x) / double(PANGO_SCALE);
  y0 = double(ink.y) / double(PANGO_SCALE);
  w = double(ink.width) / double(PANGO_SCALE);
  h = double(ink.height) / double(PANGO_SCALE);
}

lui::Color roleColor(const lui::Theme &theme, const char *role) {
  std::string_view r(role ? role : "");
  if (r == "primary")
    return theme.m3.m3primary;
  if (r == "secondary")
    return theme.m3.m3secondary;
  if (r == "tertiary")
    return theme.m3.m3tertiary;
  return theme.m3.m3onSurface;
}

void drawPresetPreview(cairo_t *cr, const lui::Rect &tile, const ClockPresetSpec &preset,
                       const std::string &fontFamily, const lui::Color &fg) {
  cairo_save(cr);
  if (cairo_font_options_t *fo = makeFontOptions()) {
    cairo_set_font_options(cr, fo);
    cairo_font_options_destroy(fo);
  }

  const double cx = tile.x + tile.w * 0.5;
  const double cy = tile.y + tile.h * 0.5;
  const double scale = double(preset.previewScale);
  const double maxW = tile.w - 10.0;
  const double datePx = 5.4 * scale;

  auto drawDateCentered = [&](PangoLayout *layout, double centerX, double topY) {
    if (!layout)
      return 0.0;
    double x, y, w, h;
    getInkBounds(layout, x, y, w, h);
    lui::setColor(cr, fg.withAlpha(0.72));
    cairo_move_to(cr, centerX - w * 0.5 - x, topY - y);
    pango_cairo_show_layout(cr, layout);
    return h;
  };

  if (preset.layout == ClockPresetLayout::Stacked) {
    const double px = 21.5 * scale;
    PangoLayout *lh = makePreviewLayout(cr, "09", preset, fontFamily, px);
    PangoLayout *lm = makePreviewLayout(cr, "30", preset, fontFamily, px);
    PangoLayout *ld =
        makePreviewTextLayout(cr, "Tue, Dec 29", fontFamily, datePx, 500, 100, 0, 0.f);
    if (lh && lm && ld) {
      double hx, hy, hw, hh, mx, my, mw, mh, dx, dy, dw, dh;
      getInkBounds(lh, hx, hy, hw, hh);
      getInkBounds(lm, mx, my, mw, mh);
      getInkBounds(ld, dx, dy, dw, dh);
      const double gap = std::max(1.0, px * double(preset.lineGapRatio) - 0.5 * (hh + mh));
      const double dateGap = 4.0;
      const double totalH = hh + gap + mh + dateGap + dh;
      const double topY = cy - totalH * 0.5;

      lui::setColor(cr, fg);
      cairo_move_to(cr, cx - hw * 0.5 - hx, topY - hy);
      pango_cairo_show_layout(cr, lh);

      cairo_move_to(cr, cx - mw * 0.5 - mx, topY + hh + gap - my);
      pango_cairo_show_layout(cr, lm);

      drawDateCentered(ld, cx, topY + hh + gap + mh + dateGap);
    }
    if (lh)
      g_object_unref(lh);
    if (lm)
      g_object_unref(lm);
    if (ld)
      g_object_unref(ld);
  } else if (preset.layout == ClockPresetLayout::EditorialSide) {
    double px = 13.2 * scale;
    PangoLayout *lt = makePreviewLayout(cr, "09:30", preset, fontFamily, px);
    PangoLayout *lw =
        makePreviewTextLayout(cr, "Tue,", fontFamily, datePx, 650, 100, 0, 0.f);
    PangoLayout *ls =
        makePreviewTextLayout(cr, "Dec 29", fontFamily, datePx, 500, 100, 0, 0.f);
    if (lt && lw && ls) {
      double tx, ty, tw, th, wx, wy, ww, wh, sx, sy, sw, sh;
      getInkBounds(lt, tx, ty, tw, th);
      getInkBounds(lw, wx, wy, ww, wh);
      getInkBounds(ls, sx, sy, sw, sh);
      const double gap = 3.0;
      const double divW = 1.2;
      const double sideW = std::max(ww, sw);
      double totalW = tw + gap + divW + gap + sideW;
      if (totalW > maxW && totalW > 1.0) {
        g_object_unref(lt);
        lt = makePreviewLayout(cr, "09:30", preset, fontFamily, px * (maxW / totalW));
        if (lt) {
          getInkBounds(lt, tx, ty, tw, th);
          totalW = std::min(maxW, tw + gap + divW + gap + sideW);
        }
      }
      const double sideH = wh + 1.4 + sh;
      const double startX = cx - totalW * 0.5;

      if (lt) {
        lui::setColor(cr, fg);
        cairo_move_to(cr, startX - tx, cy - th * 0.5 - ty);
        pango_cairo_show_layout(cr, lt);
      }

      const double divX = startX + tw + gap;
      const double divH = std::max(12.0, std::min(th, sideH));
      lui::drawRoundedRect(cr, divX, cy - divH * 0.5, divW, divH, divW * 0.5,
                           fg.withAlpha(0.45));

      const double sideX = divX + divW + gap;
      const double sideTop = cy - sideH * 0.5;
      lui::setColor(cr, fg);
      cairo_move_to(cr, sideX - wx, sideTop - wy);
      pango_cairo_show_layout(cr, lw);

      lui::setColor(cr, fg.withAlpha(0.76));
      cairo_move_to(cr, sideX - sx, sideTop + wh + 1.4 - sy);
      pango_cairo_show_layout(cr, ls);
    }
    if (lt)
      g_object_unref(lt);
    if (lw)
      g_object_unref(lw);
    if (ls)
      g_object_unref(ls);
  } else {
    const double px = 18.5 * scale;
    PangoLayout *lt = makePreviewLayout(cr, "09:30", preset, fontFamily, px);
    PangoLayout *ld =
        makePreviewTextLayout(cr, "Tue, Dec 29", fontFamily, datePx, 500, 100, 0, 0.f);
    if (lt && ld) {
      double tx, ty, tw, th, dx, dy, dw, dh;
      getInkBounds(lt, tx, ty, tw, th);
      if (tw > maxW && tw > 1.0) {
        g_object_unref(lt);
        lt = makePreviewLayout(cr, "09:30", preset, fontFamily, px * (maxW / tw));
        if (lt)
          getInkBounds(lt, tx, ty, tw, th);
      }
      getInkBounds(ld, dx, dy, dw, dh);
      const double dateGap = 3.5;
      const double totalH = th + dateGap + dh;
      const double topY = cy - totalH * 0.5;
      if (lt) {
        lui::setColor(cr, fg);
        cairo_move_to(cr, cx - tw * 0.5 - tx, topY - ty);
        pango_cairo_show_layout(cr, lt);
        drawDateCentered(ld, cx, topY + th + dateGap);
      }
    }
    if (lt)
      g_object_unref(lt);
    if (ld)
      g_object_unref(ld);
  }
  cairo_restore(cr);
}

enum class HitKind { None, Preset, Color, Size, ShowDate, AnimateChange };

struct HitTarget {
  HitKind kind = HitKind::None;
  size_t index = 0;
  lui::Rect rect{};
};

struct TileAnim {
  lui::SpringValue selectSpatial{0.0}; // corner radius / micro-scale (snappy)
  lui::SpringValue selectColor{0.0};   // fill / numeral crossfade (no bounce)
  lui::SpringValue hover{0.0};
  lui::SpringValue press{0.0};
};

struct ChipAnim {
  lui::SpringValue selected{0.0};
  lui::SpringValue hover{0.0};
  lui::SpringValue press{0.0};
};

struct SwitchAnim {
  lui::SpringValue posT{0.0};
  lui::SpringValue colorT{0.0};
  lui::SpringValue hover{0.0};
  lui::SpringValue press{0.0};
};

class DigitalClockPickerSection final : public lset::AdvancedSection {
public:
  DigitalClockPickerSection(const LsetHostApi *host, std::string sectionId, std::string configName)
      : AdvancedSection(host, std::move(sectionId), std::move(configName)) {
    presets_ = llock::digitalClockPresets(presetCount_);
    tileAnims_.resize(presetCount_);
    previewFonts_.reserve(presetCount_);
    for (size_t i = 0; i < presetCount_; ++i)
      previewFonts_.push_back(resolvePreviewFont(presets_[i]));
    loadFromConfig(true);
  }

  double measureHeight(double width) override {
    Layout lay = computeLayout(0.0, 0.0, std::max(220.0, width));
    return lay.totalHeight;
  }

  void render(cairo_t *cr, const lui::Theme &theme, lui::Rect area, uint64_t nowMs) override {
    lastArea_ = area;
    lastLayout_ = computeLayout(area.x, area.y, area.w);
    const Layout &lay = lastLayout_;
    const ClockPresetSpec &active = llock::digitalClockPresetById(presetId_);

    // Subtle container card framing the picker.
    lui::drawCard(cr, {.rect = area,
                       .cornerRadius = theme.roundingNormal,
                       .background = theme.m3.m3surfaceContainerLow,
                       .borderColor = theme.m3.m3outlineVariant.withAlpha(0.35),
                       .borderWidth = 1.0,
                       .darkmode = theme.m3.darkmode,
                       .specularRim = false});

    // Header: section title + active preset name & subtitle.
    lui::drawText(cr, "Clock style", theme.fontMain, 14.5, theme.m3.m3onSurface,
                  area.x + kPadX, area.y + kPadY, 160.0, 22.0, lui::TextAlign::Left, false, 600);
    lui::drawText(cr, active.name, theme.fontMain, 13.5, theme.m3.m3primary,
                  area.x + kPadX + 120.0, area.y + kPadY, area.w - kPadX * 2.0 - 120.0, 20.0,
                  lui::TextAlign::Right, false, 600);
    lui::drawText(cr, active.description, theme.fontMain, 11.5, theme.m3.m3onSurfaceVariant,
                  area.x + kPadX, area.y + kPadY + 20.0, area.w - kPadX * 2.0, 16.0,
                  lui::TextAlign::Left, true, 400);

    // Preset visual card tiles (M3E circle <-> rounded squircle morph).
    for (size_t i = 0; i < presetCount_; ++i) {
      const lui::Rect &tr = lay.tileRects[i];
      const TileAnim &ta = tileAnims_[i];
      const double sp = std::clamp(ta.selectSpatial.value(), -0.15, 1.15);
      const double ct = std::clamp(ta.selectColor.value(), 0.0, 1.0);
      const double hov = std::clamp(ta.hover.value(), 0.0, 1.0);
      const double prs = std::clamp(ta.press.value(), 0.0, 1.0);

      // Subtle press/selection micro-scale.
      const double scale = 1.0 + 0.03 * std::clamp(sp, 0.0, 1.0) - 0.05 * prs;
      const double dw = tr.w * scale;
      const double dh = tr.h * scale;
      const lui::Rect dr{tr.x + (tr.w - dw) * 0.5, tr.y + (tr.h - dh) * 0.5, dw, dh};

      // Corner radius morphs from full circle (kTileSize/2) -> rounded squircle (18px).
      const double maxR = std::min(dw, dh) * 0.5;
      const double radius = std::clamp(maxR + (18.0 - maxR) * sp, 10.0, maxR);

      lui::Color unselBg = lui::Color::mix(theme.m3.m3surfaceContainerHighest,
                                           theme.m3.m3surfaceContainerHigh, hov * 0.7);
      lui::Color selBg = theme.m3.m3primary;
      lui::Color bg = lui::Color::mix(selBg, unselBg, ct);

      lui::Color unselFg = theme.m3.m3onSurface;
      lui::Color selFg = theme.m3.m3onPrimary;
      lui::Color fg = lui::Color::mix(selFg, unselFg, ct);

      lui::Color border = lui::Color::mix(theme.m3.m3primary.withAlpha(0.0),
                                          theme.m3.m3outlineVariant.withAlpha(0.45 * (1.0 - ct)),
                                          ct);
      lui::drawRoundedRect(cr, dr.x, dr.y, dr.w, dr.h, radius, bg, border,
                           (1.0 - ct) * (hov > 0.05 ? 1.5 : 1.0));
      drawPresetPreview(cr, dr, presets_[i], previewFonts_[i], fg);
    }

    // Divider.
    lui::drawRoundedRect(cr, area.x + kPadX, lay.dividerY, area.w - kPadX * 2.0, 1.0, 0.5,
                         theme.m3.m3outlineVariant.withAlpha(0.45));

    // Color role selector row.
    const bool narrowControls = area.w < 460.0;
    if (!narrowControls) {
      lui::drawText(cr, "Color", theme.fontMain, 13.5, theme.m3.m3onSurface,
                    area.x + kPadX, lay.colorLabelRect.y, lay.colorLabelRect.w,
                    lay.colorLabelRect.h, lui::TextAlign::Left, false, 500);
    } else {
      lui::drawText(cr, "Color", theme.fontMain, 13.0, theme.m3.m3onSurfaceVariant,
                    area.x + kPadX, lay.colorLabelRect.y, area.w - kPadX * 2.0, 18.0,
                    lui::TextAlign::Left, false, 500);
    }
    for (size_t i = 0; i < kColorOptions.size(); ++i) {
      const lui::Rect &crRect = lay.colorRects[i];
      const ChipAnim &ca = colorAnims_[i];
      const double sel = std::clamp(ca.selected.value(), 0.0, 1.0);
      const double hov = std::clamp(ca.hover.value(), 0.0, 1.0);
      const double prs = std::clamp(ca.press.value(), 0.0, 1.0);

      lui::Color unselBg = lui::Color::mix(theme.m3.m3surfaceContainerHighest,
                                           theme.m3.m3surfaceContainerHigh, hov * 0.8);
      lui::Color selBg = theme.m3.m3primaryContainer;
      lui::Color bg = lui::Color::mix(selBg, unselBg, sel);
      lui::Color border = lui::Color::mix(theme.m3.m3primary.withAlpha(0.8),
                                          theme.m3.m3outlineVariant.withAlpha(0.4), sel);
      double scale = 1.0 - 0.03 * prs;
      double cw = crRect.w * scale;
      double ch = crRect.h * scale;
      lui::Rect dr{crRect.x + (crRect.w - cw) * 0.5, crRect.y + (crRect.h - ch) * 0.5, cw, ch};
      lui::drawRoundedRect(cr, dr.x, dr.y, dr.w, dr.h, ch * 0.5, bg, border, sel > 0.3 ? 1.5 : 1.0);

      double dotR = 6.0;
      double dotX = dr.x + 12.0;
      double dotY = dr.y + dr.h * 0.5;
      lui::drawRoundedRect(cr, dotX - dotR, dotY - dotR, dotR * 2.0, dotR * 2.0, dotR,
                           roleColor(theme, kColorOptions[i].id),
                           theme.m3.m3outline.withAlpha(0.35), 0.75);

      lui::Color fg = lui::Color::mix(theme.m3.m3onPrimaryContainer, theme.m3.m3onSurface, sel);
      lui::drawText(cr, kColorOptions[i].label, theme.fontMain, 12.5, fg,
                    dotX + dotR + 6.0, dr.y, dr.w - (dotX - dr.x) - dotR - 12.0, dr.h,
                    lui::TextAlign::Left, true, sel > 0.5 ? 600 : 500);
    }

    // Size selector row (lui::drawSegmentedBar).
    if (!narrowControls) {
      lui::drawText(cr, "Size", theme.fontMain, 13.5, theme.m3.m3onSurface,
                    area.x + kPadX, lay.sizeLabelRect.y, lay.sizeLabelRect.w, lay.sizeLabelRect.h,
                    lui::TextAlign::Left, false, 500);
    } else {
      lui::drawText(cr, "Size", theme.fontMain, 13.0, theme.m3.m3onSurfaceVariant,
                    area.x + kPadX, lay.sizeLabelRect.y, area.w - kPadX * 2.0, 18.0,
                    lui::TextAlign::Left, false, 500);
    }
    lui::SegmentedBarProps segProps;
    segProps.rect = lay.sizeBarRect;
    segProps.selectedIndex = sizeIndex_;
    segProps.indicatorPos = sizeIndicator_.value();
    segProps.options.reserve(kSizeOptions.size());
    for (size_t i = 0; i < kSizeOptions.size(); ++i) {
      segProps.options.push_back({kSizeOptions[i].id, kSizeOptions[i].label,
                                  sizeHover_[i].value(), sizePress_[i].value()});
    }
    lui::drawSegmentedBar(cr, theme, segProps);

    // Essential toggles: Show date & Animate time change.
    lui::drawSwitchRow(cr, theme,
                       {.rect = lay.showDateRect,
                        .title = "Show date",
                        .subtitle = "Display weekday and date alongside the clock",
                        .posT = showDateAnim_.posT.value(),
                        .colorT = showDateAnim_.colorT.value(),
                        .hover = showDateAnim_.hover.value(),
                        .press = showDateAnim_.press.value(),
                        .alpha = 1.0});
    lui::drawSwitchRow(cr, theme,
                       {.rect = lay.animateRect,
                        .title = "Animate time change",
                        .subtitle = "Smooth transition when minutes update",
                        .posT = animateAnim_.posT.value(),
                        .colorT = animateAnim_.colorT.value(),
                        .hover = animateAnim_.hover.value(),
                        .press = animateAnim_.press.value(),
                        .alpha = 1.0});

    (void)nowMs;
  }

  bool tick(uint64_t nowMs) override {
    bool active = false;
    for (auto &ta : tileAnims_) {
      active |= ta.selectSpatial.update(nowMs);
      active |= ta.selectColor.update(nowMs);
      active |= ta.hover.update(nowMs);
      active |= ta.press.update(nowMs);
    }
    for (auto &ca : colorAnims_) {
      active |= ca.selected.update(nowMs);
      active |= ca.hover.update(nowMs);
      active |= ca.press.update(nowMs);
    }
    active |= sizeIndicator_.update(nowMs);
    for (auto &s : sizeHover_)
      active |= s.update(nowMs);
    for (auto &s : sizePress_)
      active |= s.update(nowMs);
    auto tickSw = [&](SwitchAnim &sw) {
      active |= sw.posT.update(nowMs);
      active |= sw.colorT.update(nowMs);
      active |= sw.hover.update(nowMs);
      active |= sw.press.update(nowMs);
    };
    tickSw(showDateAnim_);
    tickSw(animateAnim_);
    return active || anySpringRunning();
  }

  uint64_t nextWakeupMs(uint64_t) const override {
    return anySpringRunning() ? 16 : std::numeric_limits<uint64_t>::max();
  }

  void onPointerMotion(double x, double y, uint64_t nowMs) override {
    HitTarget hit = hitTest(x, y);
    if (hit.kind == hovered_.kind && hit.index == hovered_.index)
      return;
    hovered_ = hit;
    updateHoverSprings(nowMs);
    setCursor(hit.kind == HitKind::None ? LSET_CURSOR_DEFAULT : LSET_CURSOR_POINTER);
    requestRedraw();
  }

  void onPointerLeave(uint64_t nowMs) override {
    hovered_ = {};
    pressed_ = {};
    updateHoverSprings(nowMs);
    updatePressSprings(nowMs);
    setCursor(LSET_CURSOR_DEFAULT);
    requestRedraw();
  }

  bool onPointerButton(uint32_t btn, bool pressed, double x, double y, uint64_t nowMs) override {
    if (btn != BTN_LEFT)
      return false;
    HitTarget hit = hitTest(x, y);
    if (pressed) {
      if (hit.kind == HitKind::None)
        return false;
      pressed_ = hit;
      hovered_ = hit;
      updateHoverSprings(nowMs);
      updatePressSprings(nowMs);
      requestRedraw();
      return true;
    }

    HitTarget was = pressed_;
    pressed_ = {};
    updatePressSprings(nowMs);
    if (was.kind == HitKind::None || was.kind != hit.kind || was.index != hit.index) {
      requestRedraw();
      return was.kind != HitKind::None;
    }

    switch (was.kind) {
    case HitKind::Preset:
      if (was.index < presetCount_) {
        presetId_ = presets_[was.index].id;
        syncPresetSprings(false, nowMs);
        patchConfig([&](Json &doc) {
          doc.ensurePath("clock.digital.preset") = Json::makeStr(presetId_);
        });
      }
      break;
    case HitKind::Color:
      if (was.index < kColorOptions.size()) {
        colorRole_ = kColorOptions[was.index].id;
        syncColorSprings(false, nowMs);
        patchConfig([&](Json &doc) {
          doc.ensurePath("clock.digital.colorRole") = Json::makeStr(colorRole_);
          doc.ensurePath("clock.color") = Json::makeStr(colorRole_);
        });
      }
      break;
    case HitKind::Size:
      if (was.index < kSizeOptions.size()) {
        sizeIndex_ = was.index;
        sizeId_ = kSizeOptions[was.index].id;
        sizeIndicator_.animateTo(double(sizeIndex_), lui::SpringSpec::SpatialFast(), nowMs);
        patchConfig([&](Json &doc) {
          doc.ensurePath("clock.digital.size") = Json::makeStr(sizeId_);
        });
      }
      break;
    case HitKind::ShowDate:
      showDate_ = !showDate_;
      syncSwitchSpring(showDateAnim_, showDate_, false, nowMs);
      patchConfig([&](Json &doc) {
        doc.ensurePath("clock.digital.showDate") = Json::makeBool(showDate_);
      });
      break;
    case HitKind::AnimateChange:
      animateChange_ = !animateChange_;
      syncSwitchSpring(animateAnim_, animateChange_, false, nowMs);
      patchConfig([&](Json &doc) {
        doc.ensurePath("clock.digital.animateChange") = Json::makeBool(animateChange_);
      });
      break;
    case HitKind::None:
      break;
    }
    requestRedraw();
    return true;
  }

  void onConfigReloaded(const std::string &cfgName) override {
    if (cfgName.empty() || cfgName == configName()) {
      loadFromConfig(false);
      requestRedraw();
    }
  }

private:
  struct Layout {
    double totalHeight = 320.0;
    std::vector<lui::Rect> tileRects;
    double dividerY = 0.0;
    lui::Rect colorLabelRect{};
    std::array<lui::Rect, 4> colorRects{};
    lui::Rect sizeLabelRect{};
    lui::Rect sizeBarRect{};
    std::vector<lui::Rect> sizeSegRects;
    lui::Rect showDateRect{};
    lui::Rect animateRect{};
  };

  Layout computeLayout(double ox, double oy, double width) const {
    Layout lay;
    const double innerW = std::max(180.0, width - kPadX * 2.0);
    double y = oy + kPadY + kHeaderH + 12.0;

    // Preset tiles: single horizontal row when wide enough, balanced wrap otherwise.
    size_t perRow = std::max<size_t>(1, size_t(std::floor((innerW + kTileGap) / (kTileSize + kTileGap))));
    perRow = std::min(perRow, presetCount_);
    const size_t rows = (presetCount_ + perRow - 1) / perRow;
    lay.tileRects.resize(presetCount_);

    for (size_t r = 0; r < rows; ++r) {
      size_t start = r * perRow;
      size_t count = std::min(perRow, presetCount_ - start);
      double rowW = double(count) * kTileSize + double(count - 1) * kTileGap;
      double startX = ox + kPadX + std::max(0.0, (innerW - rowW) * 0.5);
      for (size_t c = 0; c < count; ++c) {
        lay.tileRects[start + c] = {startX + double(c) * (kTileSize + kTileGap), y, kTileSize,
                                    kTileSize};
      }
      y += kTileSize + (r + 1 < rows ? kTileGap : 0.0);
    }

    y += kDividerGap;
    lay.dividerY = y;
    y += 1.0 + kDividerGap;

    const bool narrowControls = width < 460.0;
    const double labelW = 68.0;

    // Color chips row.
    if (narrowControls) {
      lay.colorLabelRect = {ox + kPadX, y, innerW, 18.0};
      y += 22.0;
      const double chipGap = 8.0;
      const double chipW = (innerW - chipGap) * 0.5;
      const double chipH = 34.0;
      for (size_t i = 0; i < kColorOptions.size(); ++i) {
        size_t col = i % 2;
        size_t row = i / 2;
        lay.colorRects[i] = {ox + kPadX + double(col) * (chipW + chipGap),
                             y + double(row) * (chipH + chipGap), chipW, chipH};
      }
      y += chipH * 2.0 + chipGap + kRowGap;
    } else {
      lay.colorLabelRect = {ox + kPadX, y, labelW, kColorRowH};
      const double chipGap = 8.0;
      const double chipsX = ox + kPadX + labelW;
      const double chipsAvail = std::max(160.0, innerW - labelW);
      const double chipW = (chipsAvail - chipGap * double(kColorOptions.size() - 1)) /
                           double(kColorOptions.size());
      const double chipH = 34.0;
      const double chipY = y + (kColorRowH - chipH) * 0.5;
      for (size_t i = 0; i < kColorOptions.size(); ++i) {
        lay.colorRects[i] = {chipsX + double(i) * (chipW + chipGap), chipY, chipW, chipH};
      }
      y += kColorRowH + kRowGap;
    }

    // Size segmented bar row.
    if (narrowControls) {
      lay.sizeLabelRect = {ox + kPadX, y, innerW, 18.0};
      y += 22.0;
      lay.sizeBarRect = {ox + kPadX, y, innerW, kSizeRowH};
      y += kSizeRowH + kRowGap;
    } else {
      lay.sizeLabelRect = {ox + kPadX, y, labelW, kSizeRowH};
      lay.sizeBarRect = {ox + kPadX + labelW, y, std::max(160.0, innerW - labelW), kSizeRowH};
      y += kSizeRowH + kRowGap;
    }
    lay.sizeSegRects = lui::computeSegmentedBarRects(lay.sizeBarRect, kSizeOptions.size());

    // Toggles.
    lay.showDateRect = {ox + kPadX, y, innerW, kSwitchRowH};
    y += kSwitchRowH + 4.0;
    lay.animateRect = {ox + kPadX, y, innerW, kSwitchRowH};
    y += kSwitchRowH + kPadY;

    lay.totalHeight = y - oy;
    return lay;
  }

  HitTarget hitTest(double x, double y) const {
    if (lastArea_.w <= 0.0 || lastArea_.h <= 0.0)
      return {};
    for (size_t i = 0; i < lastLayout_.tileRects.size(); ++i) {
      if (lastLayout_.tileRects[i].contains(x, y))
        return {HitKind::Preset, i, lastLayout_.tileRects[i]};
    }
    for (size_t i = 0; i < lastLayout_.colorRects.size(); ++i) {
      if (lastLayout_.colorRects[i].contains(x, y))
        return {HitKind::Color, i, lastLayout_.colorRects[i]};
    }
    for (size_t i = 0; i < lastLayout_.sizeSegRects.size(); ++i) {
      if (lastLayout_.sizeSegRects[i].contains(x, y))
        return {HitKind::Size, i, lastLayout_.sizeSegRects[i]};
    }
    if (lastLayout_.showDateRect.contains(x, y))
      return {HitKind::ShowDate, 0, lastLayout_.showDateRect};
    if (lastLayout_.animateRect.contains(x, y))
      return {HitKind::AnimateChange, 0, lastLayout_.animateRect};
    return {};
  }

  void syncPresetSprings(bool immediate, uint64_t nowMs) {
    for (size_t i = 0; i < presetCount_; ++i) {
      double t = (presetId_ == presets_[i].id) ? 1.0 : 0.0;
      if (immediate) {
        tileAnims_[i].selectSpatial.setImmediate(t);
        tileAnims_[i].selectColor.setImmediate(t);
      } else {
        tileAnims_[i].selectSpatial.animateTo(t, lui::SpringSpec::SpatialFast(), nowMs);
        tileAnims_[i].selectColor.animateTo(t, lui::SpringSpec::EffectsDefault(), nowMs);
      }
    }
  }

  void syncColorSprings(bool immediate, uint64_t nowMs) {
    for (size_t i = 0; i < kColorOptions.size(); ++i) {
      double t = (colorRole_ == kColorOptions[i].id) ? 1.0 : 0.0;
      if (immediate)
        colorAnims_[i].selected.setImmediate(t);
      else
        colorAnims_[i].selected.animateTo(t, lui::SpringSpec::EffectsDefault(), nowMs);
    }
  }

  static void syncSwitchSpring(SwitchAnim &sw, bool on, bool immediate, uint64_t nowMs) {
    double t = on ? 1.0 : 0.0;
    if (immediate) {
      sw.posT.setImmediate(t);
      sw.colorT.setImmediate(t);
    } else {
      sw.posT.animateTo(t, lui::SpringSpec::SpatialFast(), nowMs);
      sw.colorT.animateTo(t, lui::SpringSpec::EffectsDefault(), nowMs);
    }
  }

  void updateHoverSprings(uint64_t nowMs) {
    for (size_t i = 0; i < presetCount_; ++i) {
      double t = (hovered_.kind == HitKind::Preset && hovered_.index == i) ? 1.0 : 0.0;
      tileAnims_[i].hover.animateTo(t, lui::SpringSpec::EffectsFast(), nowMs);
    }
    for (size_t i = 0; i < kColorOptions.size(); ++i) {
      double t = (hovered_.kind == HitKind::Color && hovered_.index == i) ? 1.0 : 0.0;
      colorAnims_[i].hover.animateTo(t, lui::SpringSpec::EffectsFast(), nowMs);
    }
    for (size_t i = 0; i < kSizeOptions.size(); ++i) {
      double t = (hovered_.kind == HitKind::Size && hovered_.index == i) ? 1.0 : 0.0;
      sizeHover_[i].animateTo(t, lui::SpringSpec::EffectsFast(), nowMs);
    }
    showDateAnim_.hover.animateTo(hovered_.kind == HitKind::ShowDate ? 1.0 : 0.0,
                                  lui::SpringSpec::EffectsFast(), nowMs);
    animateAnim_.hover.animateTo(hovered_.kind == HitKind::AnimateChange ? 1.0 : 0.0,
                                 lui::SpringSpec::EffectsFast(), nowMs);
  }

  void updatePressSprings(uint64_t nowMs) {
    for (size_t i = 0; i < presetCount_; ++i) {
      double t = (pressed_.kind == HitKind::Preset && pressed_.index == i) ? 1.0 : 0.0;
      tileAnims_[i].press.animateTo(t, lui::SpringSpec::SpatialFast(), nowMs);
    }
    for (size_t i = 0; i < kColorOptions.size(); ++i) {
      double t = (pressed_.kind == HitKind::Color && pressed_.index == i) ? 1.0 : 0.0;
      colorAnims_[i].press.animateTo(t, lui::SpringSpec::SpatialFast(), nowMs);
    }
    for (size_t i = 0; i < kSizeOptions.size(); ++i) {
      double t = (pressed_.kind == HitKind::Size && pressed_.index == i) ? 1.0 : 0.0;
      sizePress_[i].animateTo(t, lui::SpringSpec::SpatialFast(), nowMs);
    }
    showDateAnim_.press.animateTo(pressed_.kind == HitKind::ShowDate ? 1.0 : 0.0,
                                  lui::SpringSpec::SpatialFast(), nowMs);
    animateAnim_.press.animateTo(pressed_.kind == HitKind::AnimateChange ? 1.0 : 0.0,
                                 lui::SpringSpec::SpatialFast(), nowMs);
  }

  bool anySpringRunning() const {
    for (const auto &ta : tileAnims_) {
      if (ta.selectSpatial.running() || ta.selectColor.running() || ta.hover.running() ||
          ta.press.running())
        return true;
    }
    for (const auto &ca : colorAnims_) {
      if (ca.selected.running() || ca.hover.running() || ca.press.running())
        return true;
    }
    if (sizeIndicator_.running())
      return true;
    for (const auto &s : sizeHover_)
      if (s.running())
        return true;
    for (const auto &s : sizePress_)
      if (s.running())
        return true;
    auto swRunning = [](const SwitchAnim &sw) {
      return sw.posT.running() || sw.colorT.running() || sw.hover.running() || sw.press.running();
    };
    return swRunning(showDateAnim_) || swRunning(animateAnim_);
  }

  void loadFromConfig(bool immediate) {
    std::string raw = readConfigText();
    Json doc;
    if (!raw.empty())
      llock::parseJson(raw, doc);

    std::string nextPreset = llock::kDefaultDigitalPresetId;
    if (doc.type == Json::Obj) {
      if (const Json *p = doc.path("clock.digital.preset"); p && p->type == Json::Str)
        nextPreset = llock::digitalClockPresetById(p->s).id;
      else if (const Json *cp = doc.path("clock.digital.clockPreset"); cp && cp->type == Json::Str)
        nextPreset = llock::digitalClockPresetById(cp->s).id;
      else if (const Json *tp = doc.path("clock.preset"); tp && tp->type == Json::Str)
        nextPreset = llock::digitalClockPresetById(tp->s).id;
      else if (const Json *v = doc.path("clock.digital.vertical"); v && v->type == Json::Bool)
        nextPreset = v->b ? "stacked_bold" : "clean_geometric";

      if (const Json *cr = doc.path("clock.digital.colorRole"); cr && cr->type == Json::Str)
        colorRole_ = llock::normalizeClockColorRole(cr->s);
      else if (const Json *c = doc.path("clock.color"); c && c->type == Json::Str)
        colorRole_ = llock::normalizeClockColorRole(c->s);
      else
        colorRole_ = "on_surface";

      if (const Json *sz = doc.path("clock.digital.size"); sz && sz->type == Json::Str)
        sizeId_ = llock::normalizeDigitalSize(sz->s);
      else
        sizeId_ = "medium";

      showDate_ = doc.boolean("clock.digital.showDate", true);
      if (doc.path("clock.digital.animateChange"))
        animateChange_ = doc.boolean("clock.digital.animateChange", true);
      else
        animateChange_ = doc.boolean("clock.digital.animateTimeChange", true);
    } else {
      colorRole_ = "on_surface";
      sizeId_ = "medium";
      showDate_ = true;
      animateChange_ = true;
    }

    presetId_ = nextPreset;
    sizeIndex_ = 1;
    for (size_t i = 0; i < kSizeOptions.size(); ++i) {
      if (sizeId_ == kSizeOptions[i].id)
        sizeIndex_ = i;
    }

    syncPresetSprings(immediate, 0);
    syncColorSprings(immediate, 0);
    if (immediate)
      sizeIndicator_.setImmediate(double(sizeIndex_));
    else
      sizeIndicator_.animateTo(double(sizeIndex_), lui::SpringSpec::SpatialFast(), 0);
    syncSwitchSpring(showDateAnim_, showDate_, immediate, 0);
    syncSwitchSpring(animateAnim_, animateChange_, immediate, 0);
  }

  template <typename MutateFn>
  void patchConfig(MutateFn &&mutate) {
    Json doc;
    std::string raw = readConfigText();
    if (!raw.empty()) {
      if (!llock::parseJson(raw, doc) || doc.type != Json::Obj) {
        doc = Json{};
        doc.type = Json::Obj;
      }
    } else {
      doc.type = Json::Obj;
    }
    mutate(doc);
    std::string out = llock::serializeJson(doc, 2);
    if (writeConfigText(out)) {
      if (host() && host()->notifyConfigChanged)
        host()->notifyConfigChanged(host()->hostData, configName().c_str());
    } else {
      showToast("Failed to save lockscreen clock settings", true);
    }
  }

  const ClockPresetSpec *presets_ = nullptr;
  size_t presetCount_ = 0;
  std::vector<std::string> previewFonts_;

  std::string presetId_ = llock::kDefaultDigitalPresetId;
  std::string colorRole_ = "on_surface";
  std::string sizeId_ = "medium";
  size_t sizeIndex_ = 1;
  bool showDate_ = true;
  bool animateChange_ = true;

  std::vector<TileAnim> tileAnims_;
  std::array<ChipAnim, 4> colorAnims_{};
  lui::SpringValue sizeIndicator_{1.0};
  std::array<lui::SpringValue, 3> sizeHover_{};
  std::array<lui::SpringValue, 3> sizePress_{};
  SwitchAnim showDateAnim_{};
  SwitchAnim animateAnim_{};

  lui::Rect lastArea_{};
  Layout lastLayout_{};
  HitTarget hovered_{};
  HitTarget pressed_{};
};

} // namespace

LSET_EXPORT_PLUGIN(DigitalClockPickerSection)
