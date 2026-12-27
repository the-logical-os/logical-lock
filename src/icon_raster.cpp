#include "icon_raster.h"
#include "config.h"

#include <gdk-pixbuf/gdk-pixbuf.h>
#include <librsvg/rsvg.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <set>
#include <string_view>

namespace fs = std::filesystem;

namespace llock {
namespace {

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
        out.push_back(static_cast<char>((hi << 4) | lo));
        i += 2;
        continue;
      }
    }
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

std::string resolveIconPath(const std::string &name) {
  std::error_code ec;
  if (!name.empty() && name[0] == '/' && fs::is_regular_file(name, ec))
    return name;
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

} // namespace

IconBitmap rasterizeAppIcon(const std::string &spec, int px) {
  IconBitmap out;
  if (spec.empty() || px <= 0)
    return out;
  std::string file = resolveIconPath(decodeUri(spec));
  if (file.empty())
    return out;

  out.w = out.h = px;
  out.rgba.assign(size_t(px) * px * 4, 0);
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
    cairo_surface_t *surf =
        cairo_image_surface_create(CAIRO_FORMAT_ARGB32, px, px);
    if (!surf || cairo_surface_status(surf) != CAIRO_STATUS_SUCCESS) {
      if (surf)
        cairo_surface_destroy(surf);
      g_object_unref(handle);
      return IconBitmap{};
    }
    cairo_t *cr = cairo_create(surf);
    RsvgRectangle vp{0.0, 0.0, double(px), double(px)};
    GError *rerr = nullptr;
    bool ok = rsvg_handle_render_document(handle, cr, &vp, &rerr) != FALSE;
    if (rerr)
      g_error_free(rerr);
    cairo_surface_flush(surf);
    // Cairo ARGB32 on little-endian is premultiplied BGRA; convert to RGBA8.
    const uint8_t *src = cairo_image_surface_get_data(surf);
    int stride = cairo_image_surface_get_stride(surf);
    for (int y = 0; y < px; ++y)
      for (int x = 0; x < px; ++x) {
        const uint8_t *s = src + y * stride + x * 4;
        uint8_t *d = out.rgba.data() + (size_t(y) * px + x) * 4;
        d[0] = s[2];
        d[1] = s[1];
        d[2] = s[0];
        d[3] = s[3];
      }
    cairo_destroy(cr);
    cairo_surface_destroy(surf);
    g_object_unref(handle);
    if (!ok)
      return IconBitmap{};
    return out;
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
  if (iw <= 0 || ih <= 0 || ch < 3 || !src) {
    g_object_unref(pb);
    return IconBitmap{};
  }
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

} // namespace llock
