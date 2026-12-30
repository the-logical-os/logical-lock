// Native Cairo + logical-ui plugin for logical-settings:
// Android Material 3 Expressive digital clock preset card picker.
#include <logical-settings/PluginAPI.hpp>

#include <cairo/cairo.h>
#include <linux/input-event-codes.h>
#include <pango/pangocairo.h>

#include <algorithm>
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

struct TileAnim {
  lui::SpringValue selectSpatial{0.0}; // corner radius / micro-scale (snappy)
  lui::SpringValue selectColor{0.0};   // fill / numeral crossfade (no bounce)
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

    // Borderless tonal showcase tray sitting seamlessly inside the Clock card.
    lui::drawCard(cr, {.rect = area,
                       .cornerRadius = 16.0,
                       .background = theme.m3.m3surfaceContainerLow,
                       .borderColor = theme.m3.m3outlineVariant.withAlpha(0.0),
                       .borderWidth = 0.0,
                       .darkmode = theme.m3.darkmode,
                       .specularRim = false});

    // Header: label + active preset name & subtitle.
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

      const double scale = 1.0 + 0.03 * std::clamp(sp, 0.0, 1.0) - 0.05 * prs;
      const double dw = tr.w * scale;
      const double dh = tr.h * scale;
      const lui::Rect dr{tr.x + (tr.w - dw) * 0.5, tr.y + (tr.h - dh) * 0.5, dw, dh};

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
    return active || anySpringRunning();
  }

  uint64_t nextWakeupMs(uint64_t) const override {
    return anySpringRunning() ? 16 : std::numeric_limits<uint64_t>::max();
  }

  void onPointerMotion(double x, double y, uint64_t nowMs) override {
    int hit = hitTestTile(x, y);
    if (hit == hoveredIndex_)
      return;
    hoveredIndex_ = hit;
    updateHoverSprings(nowMs);
    setCursor(hit < 0 ? LSET_CURSOR_DEFAULT : LSET_CURSOR_POINTER);
    requestRedraw();
  }

  void onPointerLeave(uint64_t nowMs) override {
    hoveredIndex_ = -1;
    pressedIndex_ = -1;
    updateHoverSprings(nowMs);
    updatePressSprings(nowMs);
    setCursor(LSET_CURSOR_DEFAULT);
    requestRedraw();
  }

  bool onPointerButton(uint32_t btn, bool pressed, double x, double y, uint64_t nowMs) override {
    if (btn != BTN_LEFT)
      return false;
    int hit = hitTestTile(x, y);
    if (pressed) {
      if (hit < 0)
        return false;
      pressedIndex_ = hit;
      hoveredIndex_ = hit;
      updateHoverSprings(nowMs);
      updatePressSprings(nowMs);
      requestRedraw();
      return true;
    }

    int was = pressedIndex_;
    pressedIndex_ = -1;
    updatePressSprings(nowMs);
    if (was < 0 || was != hit || size_t(was) >= presetCount_) {
      requestRedraw();
      return was >= 0;
    }

    presetId_ = presets_[size_t(was)].id;
    syncPresetSprings(false, nowMs);
    patchConfig([&](Json &doc) {
      doc.ensurePath("clock.digital.preset") = Json::makeStr(presetId_);
    });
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
    double totalHeight = 152.0;
    std::vector<lui::Rect> tileRects;
  };

  Layout computeLayout(double ox, double oy, double width) const {
    Layout lay;
    const double innerW = std::max(180.0, width - kPadX * 2.0);
    double y = oy + kPadY + kHeaderH + 12.0;

    size_t perRow =
        std::max<size_t>(1, size_t(std::floor((innerW + kTileGap) / (kTileSize + kTileGap))));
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

    y += kPadY;
    lay.totalHeight = y - oy;
    return lay;
  }

  int hitTestTile(double x, double y) const {
    if (lastArea_.w <= 0.0 || lastArea_.h <= 0.0)
      return -1;
    for (size_t i = 0; i < lastLayout_.tileRects.size(); ++i) {
      if (lastLayout_.tileRects[i].contains(x, y))
        return int(i);
    }
    return -1;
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

  void updateHoverSprings(uint64_t nowMs) {
    for (size_t i = 0; i < presetCount_; ++i) {
      double t = (hoveredIndex_ == int(i)) ? 1.0 : 0.0;
      tileAnims_[i].hover.animateTo(t, lui::SpringSpec::EffectsFast(), nowMs);
    }
  }

  void updatePressSprings(uint64_t nowMs) {
    for (size_t i = 0; i < presetCount_; ++i) {
      double t = (pressedIndex_ == int(i)) ? 1.0 : 0.0;
      tileAnims_[i].press.animateTo(t, lui::SpringSpec::SpatialFast(), nowMs);
    }
  }

  bool anySpringRunning() const {
    for (const auto &ta : tileAnims_) {
      if (ta.selectSpatial.running() || ta.selectColor.running() || ta.hover.running() ||
          ta.press.running())
        return true;
    }
    return false;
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
    }

    presetId_ = nextPreset;
    syncPresetSprings(immediate, 0);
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
  std::vector<TileAnim> tileAnims_;

  lui::Rect lastArea_{};
  Layout lastLayout_{};
  int hoveredIndex_ = -1;
  int pressedIndex_ = -1;
};

} // namespace

LSET_EXPORT_PLUGIN(DigitalClockPickerSection)
