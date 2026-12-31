#include "icon_raster.h"
#include "config.h"

#include <cairo.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <librsvg/rsvg.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <set>
#include <string_view>

namespace fs = std::filesystem;

namespace llock {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr uintmax_t kMaxIconFileBytes = 8u * 1024u * 1024u;
constexpr int kMaxIconSourceDim = 4096;
constexpr int kMaxRasterPx = 512;

std::string toLowerAscii(std::string s) {
  for (char &c : s)
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

std::string trimAscii(std::string_view s) {
  size_t b = 0, e = s.size();
  while (b < e && std::isspace(static_cast<unsigned char>(s[b])))
    ++b;
  while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1])))
    --e;
  return std::string(s.substr(b, e - b));
}

int hexDigit(char c) {
  if (c >= '0' && c <= '9')
    return c - '0';
  if (c >= 'a' && c <= 'f')
    return 10 + c - 'a';
  if (c >= 'A' && c <= 'F')
    return 10 + c - 'A';
  return -1;
}

std::string decodeUri(const std::string &uri) {
  if (uri.rfind("file://", 0) != 0)
    return uri;
  std::string p = uri.substr(7);
  if (p.rfind("localhost/", 0) == 0)
    p = p.substr(9);
  std::string out;
  out.reserve(p.size());
  for (size_t i = 0; i < p.size(); ++i) {
    if (p[i] == '%' && i + 2 < p.size()) {
      int hi = hexDigit(p[i + 1]), lo = hexDigit(p[i + 2]);
      if (hi >= 0 && lo >= 0) {
        char decoded = static_cast<char>((hi << 4) | lo);
        if (decoded == '\0')
          return "";
        out.push_back(decoded);
        i += 2;
        continue;
      }
    }
    if (p[i] == '\0')
      return "";
    out.push_back(p[i]);
  }
  return out;
}

std::vector<std::string> iconSearchDirs() {
  const char *envHome = std::getenv("HOME");
  const std::string home = envHome && *envHome ? envHome : "/tmp";
  std::vector<std::string> bases = {
      home + "/.local/share/icons",
      home + "/.icons",
      "/usr/local/share/icons",
      "/usr/share/icons",
      "/var/lib/flatpak/exports/share/icons",
      home + "/.local/share/flatpak/exports/share/icons",
  };
  std::vector<std::string> themes;
  {
    std::ifstream f(configHome() + "/gtk-3.0/settings.ini");
    std::string line;
    while (std::getline(f, line)) {
      std::string t = trimAscii(line);
      if (t.rfind("gtk-icon-theme-name", 0) == 0) {
        size_t eq = t.find('=');
        if (eq != std::string::npos) {
          std::string th = trimAscii(std::string_view(t).substr(eq + 1));
          if (!th.empty())
            themes.push_back(th);
        }
      }
    }
  }
  for (const char *fb : {"WhiteSur-dark", "WhiteSur", "Papirus-Dark", "Papirus",
                         "Tela-dark", "Tela", "Adwaita", "breeze-dark",
                         "breeze", "hicolor"}) {
    if (std::find(themes.begin(), themes.end(), fb) == themes.end())
      themes.emplace_back(fb);
  }
  const char *const subdirs[] = {
      "scalable/apps",   "scalable/status",    "64x64/apps",  "128x128/apps",
      "48x48/apps",      "32x32/apps",         "24x24/apps",  "symbolic/apps",
      "48x48/status",    "32x32/status",       "24x24/status","apps/scalable",
      "status/symbolic", "apps/128",           "apps/64",     "apps/48",
  };
  std::set<std::string> seen;
  std::error_code ec;
  std::vector<std::string> dirs;
  for (const auto &theme : themes) {
    for (const auto &base : bases) {
      fs::path tp = fs::path(base) / theme;
      if (!fs::is_directory(tp, ec))
        continue;
      for (const char *sub : subdirs) {
        fs::path dp = tp / sub;
        if (fs::is_directory(dp, ec) && seen.insert(dp.string()).second)
          dirs.push_back(dp.string());
      }
    }
  }
  for (const char *pix : {"/usr/share/pixmaps", "/usr/local/share/pixmaps"})
    if (fs::is_directory(pix, ec) && seen.insert(pix).second)
      dirs.emplace_back(pix);
  return dirs;
}

bool hasAllowedIconExt(const std::string &path) {
  std::string ext = toLowerAscii(fs::path(path).extension().string());
  return ext == ".svg" || ext == ".png" || ext == ".jpg" || ext == ".jpeg" ||
         ext == ".webp" || ext == ".xpm";
}

bool isUnderSafeIconPrefix(const std::string &canonicalPath) {
  const char *envHome = std::getenv("HOME");
  const std::string home = envHome && *envHome ? envHome : "/tmp";
  const std::string prefixes[] = {
      "/usr/share/",
      "/usr/local/share/",
      "/var/lib/flatpak/",
      home + "/.local/share/",
      home + "/.icons/",
      home + "/.cache/",
      "/tmp/",
  };
  for (const auto &pref : prefixes) {
    if (canonicalPath.rfind(pref, 0) == 0)
      return true;
  }
  return false;
}

std::string resolveIconPath(const std::string &name) {
  if (name.empty() || name.find('\0') != std::string::npos ||
      name.find('\\') != std::string::npos)
    return "";
  size_t pos = 0;
  while (pos <= name.size()) {
    size_t slash = name.find('/', pos);
    size_t end = (slash == std::string::npos) ? name.size() : slash;
    if (end - pos == 2 && name[pos] == '.' && name[pos + 1] == '.')
      return "";
    if (slash == std::string::npos)
      break;
    pos = slash + 1;
  }
  std::error_code ec;
  if (name[0] == '/') {
    if (!hasAllowedIconExt(name))
      return "";
    fs::path canon = fs::canonical(name, ec);
    if (ec)
      return "";
    std::string cs = canon.string();
    if (!isUnderSafeIconPrefix(cs) || !fs::is_regular_file(canon, ec))
      return "";
    return cs;
  }
  if (name.find('/') != std::string::npos)
    return "";
  static const char *const exts[] = {".svg", ".png", ".xpm", ""};
  static const std::vector<std::string> dirs = iconSearchDirs();
  for (const auto &dir : dirs)
    for (const char *ext : exts) {
      fs::path cand = fs::path(dir) / (name + ext);
      if (fs::is_regular_file(cand, ec))
        return cand.string();
    }
  return "";
}

IconBitmap extractCairoSurface(cairo_surface_t *surf, int px) {
  IconBitmap out;
  out.w = out.h = px;
  out.rgba.assign(size_t(px) * px * 4, 0);
  cairo_surface_flush(surf);
  const uint8_t *src = cairo_image_surface_get_data(surf);
  int stride = cairo_image_surface_get_stride(surf);
  if (!src || stride < px * 4)
    return IconBitmap{};
  for (int y = 0; y < px; ++y)
    for (int x = 0; x < px; ++x) {
      const uint8_t *s = src + size_t(y) * stride + size_t(x) * 4;
      uint8_t *d = out.rgba.data() + (size_t(y) * px + x) * 4;
      // Cairo ARGB32 on little-endian is premultiplied BGRA -> RGBA.
      d[0] = s[2];
      d[1] = s[1];
      d[2] = s[0];
      d[3] = s[3];
    }
  return out;
}

void drawRoundedRect(cairo_t *cr, double x, double y, double w, double h, double r) {
  r = std::clamp(r, 0.0, std::min(w, h) * 0.5);
  cairo_new_sub_path(cr);
  cairo_arc(cr, x + w - r, y + r, r, -kPi * 0.5, 0.0);
  cairo_arc(cr, x + w - r, y + h - r, r, 0.0, kPi * 0.5);
  cairo_arc(cr, x + r, y + h - r, r, kPi * 0.5, kPi);
  cairo_arc(cr, x + r, y + r, r, kPi, kPi * 1.5);
  cairo_close_path(cr);
}

} // namespace

IconBitmap rasterizeAppIcon(const std::string &spec, int px) {
  IconBitmap out;
  if (spec.empty() || px <= 0 || px > kMaxRasterPx)
    return out;
  std::string file = resolveIconPath(decodeUri(spec));
  if (file.empty())
    return out;
  std::error_code ec;
  if (!fs::is_regular_file(file, ec))
    return out;
  uintmax_t sz = fs::file_size(file, ec);
  if (ec || sz == 0 || sz > kMaxIconFileBytes)
    return out;

  std::string ext = toLowerAscii(fs::path(file).extension().string());

  if (ext == ".svg") {
    GError *err = nullptr;
    RsvgHandle *handle = rsvg_handle_new_from_file(file.c_str(), &err);
    if (err) {
      g_error_free(err);
      if (handle)
        g_object_unref(handle);
      return IconBitmap{};
    }
    if (!handle)
      return IconBitmap{};
    cairo_surface_t *surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, px, px);
    if (!surf || cairo_surface_status(surf) != CAIRO_STATUS_SUCCESS) {
      if (surf)
        cairo_surface_destroy(surf);
      g_object_unref(handle);
      return IconBitmap{};
    }
    cairo_t *cr = cairo_create(surf);
    if (!cr || cairo_status(cr) != CAIRO_STATUS_SUCCESS) {
      if (cr)
        cairo_destroy(cr);
      cairo_surface_destroy(surf);
      g_object_unref(handle);
      return IconBitmap{};
    }
    RsvgRectangle vp{0.0, 0.0, double(px), double(px)};
    GError *rerr = nullptr;
    bool ok = rsvg_handle_render_document(handle, cr, &vp, &rerr) != FALSE;
    if (rerr)
      g_error_free(rerr);
    IconBitmap bm = ok ? extractCairoSurface(surf, px) : IconBitmap{};
    cairo_destroy(cr);
    cairo_surface_destroy(surf);
    g_object_unref(handle);
    return bm;
  }

  // Probe dimensions first to guard against decompression bombs.
  int fw = 0, fh = 0;
  if (!gdk_pixbuf_get_file_info(file.c_str(), &fw, &fh) || fw <= 0 || fh <= 0 ||
      fw > kMaxIconSourceDim || fh > kMaxIconSourceDim) {
    return IconBitmap{};
  }

  GError *err = nullptr;
  GdkPixbuf *pb = gdk_pixbuf_new_from_file_at_scale(file.c_str(), px, px, TRUE, &err);
  if (err) {
    g_error_free(err);
    if (pb)
      g_object_unref(pb);
    return IconBitmap{};
  }
  if (!pb)
    return IconBitmap{};

  int iw = gdk_pixbuf_get_width(pb), ih = gdk_pixbuf_get_height(pb);
  int ch = gdk_pixbuf_get_n_channels(pb), rs = gdk_pixbuf_get_rowstride(pb);
  const guchar *src = gdk_pixbuf_get_pixels(pb);
  if (iw <= 0 || ih <= 0 || ch < 3 || !src || rs < iw * ch) {
    g_object_unref(pb);
    return IconBitmap{};
  }
  out.w = out.h = px;
  out.rgba.assign(size_t(px) * px * 4, 0);
  int ox = (px - iw) / 2, oy = (px - ih) / 2;
  for (int y = 0; y < ih; ++y) {
    int dy = y + oy;
    if (dy < 0 || dy >= px)
      continue;
    for (int x = 0; x < iw; ++x) {
      int dx = x + ox;
      if (dx < 0 || dx >= px)
        continue;
      const guchar *s = src + size_t(y) * rs + size_t(x) * ch;
      uint8_t a = (ch >= 4) ? s[3] : 255;
      uint8_t *d = out.rgba.data() + (size_t(dy) * px + dx) * 4;
      d[0] = static_cast<uint8_t>((s[0] * a + 127) / 255);
      d[1] = static_cast<uint8_t>((s[1] * a + 127) / 255);
      d[2] = static_cast<uint8_t>((s[2] * a + 127) / 255);
      d[3] = a;
    }
  }
  g_object_unref(pb);
  return out;
}

IconBitmap rasterizeMaterialSymbolFallback(const std::string &name, int px, bool filled) {
  if (px <= 0 || px > kMaxRasterPx)
    return IconBitmap{};
  cairo_surface_t *surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, px, px);
  if (!surf || cairo_surface_status(surf) != CAIRO_STATUS_SUCCESS) {
    if (surf)
      cairo_surface_destroy(surf);
    return IconBitmap{};
  }
  cairo_t *cr = cairo_create(surf);
  if (!cr || cairo_status(cr) != CAIRO_STATUS_SUCCESS) {
    if (cr)
      cairo_destroy(cr);
    cairo_surface_destroy(surf);
    return IconBitmap{};
  }
  // Draw normalized in 24x24 viewbox.
  cairo_scale(cr, double(px) / 24.0, double(px) / 24.0);
  cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 1.0);
  cairo_set_line_width(cr, 2.0);
  cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
  cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);

  if (name == "arrow_right_alt") {
    cairo_move_to(cr, 5.0, 12.0);
    cairo_line_to(cr, 18.5, 12.0);
    cairo_stroke(cr);
    cairo_move_to(cr, 13.5, 7.0);
    cairo_line_to(cr, 18.5, 12.0);
    cairo_line_to(cr, 13.5, 17.0);
    cairo_stroke(cr);
  } else if (name == "power_settings_new") {
    cairo_move_to(cr, 12.0, 4.0);
    cairo_line_to(cr, 12.0, 11.5);
    cairo_stroke(cr);
    cairo_arc(cr, 12.0, 12.5, 6.8, -kPi * 0.28, kPi * 1.28);
    cairo_stroke(cr);
  } else if (name == "restart_alt") {
    cairo_arc(cr, 12.0, 12.0, 6.8, -kPi * 0.45, kPi * 1.15);
    cairo_stroke(cr);
    cairo_move_to(cr, 12.0, 2.8);
    cairo_line_to(cr, 12.0, 7.6);
    cairo_line_to(cr, 8.2, 5.2);
    cairo_close_path(cr);
    cairo_fill(cr);
  } else if (name == "dark_mode") {
    if (filled) {
      cairo_arc(cr, 12.0, 12.0, 7.2, 0.0, 2.0 * kPi);
      cairo_fill(cr);
      cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
      cairo_arc(cr, 15.2, 9.2, 5.8, 0.0, 2.0 * kPi);
      cairo_fill(cr);
      cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
    } else {
      cairo_arc(cr, 12.0, 12.0, 7.0, 0.35 * kPi, 1.65 * kPi);
      cairo_arc_negative(cr, 15.0, 9.2, 5.6, 1.50 * kPi, 0.50 * kPi);
      cairo_close_path(cr);
      cairo_stroke(cr);
    }
  } else if (name == "account_circle") {
    if (filled) {
      cairo_arc(cr, 12.0, 12.0, 8.8, 0.0, 2.0 * kPi);
      cairo_fill(cr);
      cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
      cairo_arc(cr, 12.0, 9.5, 2.9, 0.0, 2.0 * kPi);
      cairo_fill(cr);
      cairo_save(cr);
      cairo_arc(cr, 12.0, 12.0, 8.8, 0.0, 2.0 * kPi);
      cairo_clip(cr);
      cairo_arc(cr, 12.0, 19.2, 5.4, 0.0, 2.0 * kPi);
      cairo_fill(cr);
      cairo_restore(cr);
      cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
    } else {
      cairo_arc(cr, 12.0, 12.0, 8.6, 0.0, 2.0 * kPi);
      cairo_stroke(cr);
      cairo_arc(cr, 12.0, 9.5, 2.6, 0.0, 2.0 * kPi);
      cairo_stroke(cr);
      cairo_arc(cr, 12.0, 19.5, 5.6, kPi * 1.18, kPi * 1.82);
      cairo_stroke(cr);
    }
  } else if (name == "keyboard_alt") {
    drawRoundedRect(cr, 3.0, 6.0, 18.0, 12.0, 2.4);
    if (filled) {
      cairo_fill(cr);
      cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
    } else {
      cairo_stroke(cr);
    }
    for (int row = 0; row < 2; ++row) {
      for (int col = 0; col < 4; ++col) {
        cairo_arc(cr, 7.2 + col * 3.2, 9.5 + row * 2.8, 0.85, 0.0, 2.0 * kPi);
        cairo_fill(cr);
      }
    }
    drawRoundedRect(cr, 8.0, 14.3, 8.0, 1.5, 0.7);
    cairo_fill(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
  } else if (name == "bolt") {
    cairo_move_to(cr, 13.5, 3.0);
    cairo_line_to(cr, 6.2, 13.0);
    cairo_line_to(cr, 11.5, 13.0);
    cairo_line_to(cr, 10.5, 21.0);
    cairo_line_to(cr, 17.8, 11.0);
    cairo_line_to(cr, 12.5, 11.0);
    cairo_close_path(cr);
    if (filled)
      cairo_fill(cr);
    else
      cairo_stroke(cr);
  } else if (name == "battery_android_full") {
    drawRoundedRect(cr, 9.6, 3.0, 4.8, 2.2, 0.8);
    cairo_fill(cr);
    drawRoundedRect(cr, 6.8, 5.2, 10.4, 15.8, 2.2);
    if (filled)
      cairo_fill(cr);
    else {
      cairo_stroke(cr);
      drawRoundedRect(cr, 8.8, 7.4, 6.4, 11.4, 1.0);
      cairo_fill(cr);
    }
  } else if (name == "lock") {
    cairo_arc(cr, 12.0, 8.5, 3.8, kPi, 2.0 * kPi);
    cairo_line_to(cr, 15.8, 11.0);
    cairo_move_to(cr, 8.2, 8.5);
    cairo_line_to(cr, 8.2, 11.0);
    cairo_stroke(cr);
    drawRoundedRect(cr, 5.5, 10.8, 13.0, 9.6, 2.2);
    if (filled) {
      cairo_fill(cr);
      cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
      cairo_arc(cr, 12.0, 15.6, 1.6, 0.0, 2.0 * kPi);
      cairo_fill(cr);
      cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
    } else {
      cairo_stroke(cr);
      cairo_arc(cr, 12.0, 15.6, 1.3, 0.0, 2.0 * kPi);
      cairo_fill(cr);
    }
  } else if (name == "coffee") {
    drawRoundedRect(cr, 5.5, 6.5, 10.5, 10.5, 2.0);
    if (filled)
      cairo_fill(cr);
    else
      cairo_stroke(cr);
    cairo_arc(cr, 16.0, 10.8, 2.7, -kPi * 0.48, kPi * 0.48);
    cairo_stroke(cr);
    cairo_move_to(cr, 4.5, 19.5);
    cairo_line_to(cr, 18.0, 19.5);
    cairo_stroke(cr);
  } else if (name == "fingerprint") {
    cairo_set_line_width(cr, 1.7);
    cairo_arc(cr, 12.0, 12.5, 2.5, kPi * 1.1, kPi * 1.9);
    cairo_stroke(cr);
    cairo_arc(cr, 12.0, 12.5, 5.0, kPi * 0.9, kPi * 2.1);
    cairo_stroke(cr);
    cairo_arc(cr, 12.0, 12.5, 7.6, kPi * 0.85, kPi * 2.15);
    cairo_stroke(cr);
    cairo_move_to(cr, 12.0, 12.5);
    cairo_line_to(cr, 12.0, 18.5);
    cairo_stroke(cr);
  } else if (name == "format_quote") {
    for (double ox : {6.5, 13.5}) {
      cairo_arc(cr, ox + 1.5, 10.0, 2.4, 0.0, 2.0 * kPi);
      cairo_fill(cr);
      cairo_move_to(cr, ox + 3.6, 10.5);
      cairo_curve_to(cr, ox + 3.6, 14.0, ox + 1.8, 16.2, ox - 0.2, 17.0);
      cairo_stroke(cr);
    }
  } else {
    // "notifications" bell fallback
    cairo_move_to(cr, 6.2, 16.8);
    cairo_line_to(cr, 17.8, 16.8);
    cairo_line_to(cr, 16.2, 14.2);
    cairo_line_to(cr, 16.2, 10.5);
    cairo_arc_negative(cr, 12.0, 10.5, 4.2, 0.0, kPi);
    cairo_line_to(cr, 7.8, 14.2);
    cairo_close_path(cr);
    if (filled)
      cairo_fill(cr);
    else
      cairo_stroke(cr);
    cairo_arc(cr, 12.0, 18.6, 1.8, 0.0, kPi);
    cairo_fill(cr);
  }

  IconBitmap bm = extractCairoSurface(surf, px);
  cairo_destroy(cr);
  cairo_surface_destroy(surf);
  return bm;
}

} // namespace llock
