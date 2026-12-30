#include <cairo/cairo.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <vector>

#include "clock_presets.h"
#include "config.h"
#include "gl_util.h"
#include "layout.h"
#include "renderer.h"
#include "scene.h"

namespace fs = std::filesystem;
using namespace llock;

namespace {

int failures = 0;
#define CHECK(c)                                                                                   \
  do {                                                                                             \
    if (!(c)) {                                                                                    \
      std::fprintf(stderr, "FAIL %s:%d  %s\n", __FILE__, __LINE__, #c);                            \
      ++failures;                                                                                  \
    }                                                                                              \
  } while (0)

struct Pixel {
  float r = 0, g = 0, b = 0;
  float luma() const { return 0.2126f * r + 0.7152f * g + 0.0722f * b; }
};

Pixel sample(const std::vector<uint8_t> &rgba, int W, int H, int x, int y) {
  x = std::clamp(x, 0, W - 1);
  y = std::clamp(y, 0, H - 1);
  size_t i = (size_t(y) * size_t(W) + size_t(x)) * 4;
  return {rgba[i + 0] / 255.f, rgba[i + 1] / 255.f, rgba[i + 2] / 255.f};
}

float colorDist(Pixel a, Rgba b) {
  float dr = a.r - b.r, dg = a.g - b.g, db = a.b - b.b;
  return std::sqrt(dr * dr + dg * dg + db * db);
}

bool savePng(const std::string &path, const std::vector<uint8_t> &rgba, int srcW, int srcH,
             int cx, int cy, int cw, int ch) {
  std::error_code ec;
  fs::create_directories(fs::path(path).parent_path(), ec);
  cairo_surface_t *surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, cw, ch);
  if (!surf || cairo_surface_status(surf) != CAIRO_STATUS_SUCCESS) {
    if (surf)
      cairo_surface_destroy(surf);
    return false;
  }
  uint8_t *dst = cairo_image_surface_get_data(surf);
  int stride = cairo_image_surface_get_stride(surf);
  for (int y = 0; y < ch; ++y) {
    uint8_t *row = dst + size_t(y) * size_t(stride);
    int sy = cy + y;
    for (int x = 0; x < cw; ++x) {
      int sx = cx + x;
      size_t si = (size_t(sy) * size_t(srcW) + size_t(sx)) * 4;
      row[x * 4 + 0] = rgba[si + 2]; // B
      row[x * 4 + 1] = rgba[si + 1]; // G
      row[x * 4 + 2] = rgba[si + 0]; // R
      row[x * 4 + 3] = 255;          // A
    }
  }
  cairo_surface_mark_dirty(surf);
  cairo_status_t st = cairo_surface_write_to_png(surf, path.c_str());
  cairo_surface_destroy(surf);
  return st == CAIRO_STATUS_SUCCESS;
}

std::vector<uint8_t> makeDemoWallpaper(int w, int h) {
  std::vector<uint8_t> px(size_t(w) * size_t(h) * 4);
  for (int y = 0; y < h; ++y) {
    float ty = float(y) / float(std::max(1, h - 1));
    for (int x = 0; x < w; ++x) {
      float tx = float(x) / float(std::max(1, w - 1));
      float r = 0.22f + 0.50f * tx + 0.16f * (1.f - ty);
      float g = 0.18f + 0.26f * ty + 0.18f * tx;
      float b = 0.34f + 0.38f * (1.f - tx) + 0.14f * (1.f - ty);
      float dx = (tx - 0.72f) * 1.77f;
      float dy = (ty - 0.28f);
      float glow = std::exp(-(dx * dx + dy * dy) * 7.f);
      r = std::clamp(r + 0.25f * glow, 0.f, 1.f);
      g = std::clamp(g + 0.19f * glow, 0.f, 1.f);
      b = std::clamp(b + 0.12f * glow, 0.f, 1.f);
      size_t i = (size_t(y) * size_t(w) + size_t(x)) * 4;
      px[i + 0] = uint8_t(r * 255.f);
      px[i + 1] = uint8_t(g * 255.f);
      px[i + 2] = uint8_t(b * 255.f);
      px[i + 3] = 255;
    }
  }
  return px;
}

} // namespace

int main() {
  constexpr int W = 1920;
  constexpr int H = 1080;
  constexpr float kScale = 1.0f;

  Renderer renderer;
  std::string err;
  if (!renderer.initSurfaceless(err)) {
    std::fprintf(stderr, "initSurfaceless failed: %s\n", err.c_str());
    return 1;
  }

  RenderTarget fbo;
  if (!fbo.create(W, H)) {
    std::fprintf(stderr, "RenderTarget create(%dx%d) failed\n", W, H);
    renderer.shutdown();
    return 1;
  }

  OutputGL out;
  renderer.setWallpaper(makeDemoWallpaper(640, 360), 640, 360);

  LockConfig cfg;
  cfg.blurEnable = true;
  cfg.digital.preset = "stacked_bold";
  cfg.digital.colorRole = "on_surface";
  cfg.digital.showDate = true;
  cfg.hour24 = true;
  cfg.secondPrecision = false;
  cfg.showNotifications = true;
  cfg.showPower = true;

  Palette pal;
  AppearanceColors ac = deriveAppearance(pal, cfg.extraBackgroundTint);

  Scene scene(cfg);
  double t = 1.0;
  scene.start(t);
  for (int i = 0; i < 120; ++i) {
    t += 1.0 / 60.0;
    scene.advance(t);
  }
  CHECK(!scene.active());

  FormattedClock fc = formatLockClock(9, 30, 0, cfg.hour24, cfg.secondPrecision);
  scene.setDigitalClockText(fc.timeText, fc.hourText, fc.minText, "9:30:24");

  FrameInfo fi;
  fi.scene = &scene;
  fi.pal = &pal;
  fi.cfg = &cfg;
  fi.clockHourText = fc.hourText;
  fi.clockMinText = fc.minText;
  fi.clockTimeText = fc.timeText;
  fi.clockSubText = fc.stackedSubText;
  fi.dateLongText = "Wednesday, 30/12";
  fi.dateWeekdayText = "Wed,";
  fi.dateShortText = "Dec 30";
  fi.userText = "fb24m";
  fi.layoutCodeText = "en";
  fi.batteryAvailable = true;
  fi.batteryPercent = 86;
  fi.passwordEmpty = true;
  fi.notifications = {
      {"Telegram", "T", "", 3, 1000, "Now"},
      {"Discord", "D", "", 12, 900, "2m"},
      {"Firefox", "F", "", 1, 800, "5m"},
      {"Signal", "S", "", 2, 700, "10m"},
      {"Slack", "S", "", 1, 600, "14m"},
  };

  renderer.render(out, W, H, kScale, fi, fbo.fbo);

  std::vector<uint8_t> raw(size_t(W) * size_t(H) * 4);
  glBindFramebuffer(GL_FRAMEBUFFER, fbo.fbo);
  glPixelStorei(GL_PACK_ALIGNMENT, 1);
  glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, raw.data());
  glBindFramebuffer(GL_FRAMEBUFFER, 0);

  // Flip vertically from OpenGL bottom-left origin to top-left origin.
  std::vector<uint8_t> img(raw.size());
  size_t rowBytes = size_t(W) * 4;
  for (int y = 0; y < H; ++y) {
    const uint8_t *srcRow = raw.data() + size_t(H - 1 - y) * rowBytes;
    uint8_t *dstRow = img.data() + size_t(y) * rowBytes;
    std::copy(srcRow, srcRow + rowBytes, dstRow);
  }

  std::string snapDir = LOGICAL_LOCK_SNAPSHOT_DIR;
  CHECK(savePng(snapDir + "/lockscreen_notifications.png", img, W, H, 0, 0, W, H));
  CHECK(savePng(snapDir + "/lockscreen_notifications_crop.png", img, W, H, 700, 0, 520, 260));

  // Verify geometry matching drawNotifications()
  const float u = responsiveUnit(float(W), float(H));
  const float pillW = std::min(float(W) - 32.f * u,
                               std::max(260.f, std::clamp(0.22f * float(W), 280.f * u, 380.f * u)));
  const float pillHh = std::max(20.f, 24.f * u);
  const float gap = 8.f * u;
  const float top = std::clamp(0.032f * float(H), 20.f * u, 40.f * u);
  const int cx = W / 2;

  // All 3 top-center pills match tonal ac.colSurfaceContainer fill (sample clean blank interior).
  for (int i = 0; i < 3; ++i) {
    int pillCy = int(std::round(top + pillHh + float(i) * (pillHh * 2.f + gap)));
    Pixel p = sample(img, W, H, cx + 20, pillCy);
    CHECK(colorDist(p, ac.colSurfaceContainer) < 0.04f);
  }

  // Top-right area must NOT contain a notification stack (matches nearby background).
  Pixel refBg = sample(img, W, H, 1520, 120);
  for (int y = 40; y <= 200; y += 40) {
    Pixel tr = sample(img, W, H, 1740, y);
    float dRef = std::hypot(tr.r - refBg.r, std::hypot(tr.g - refBg.g, tr.b - refBg.b));
    CHECK(dRef < 0.14f);
    CHECK(colorDist(tr, ac.colSurfaceContainer) > 0.05f);
  }

  // Verify zero dark outline/shadow halo around pill 1 sides and between pills 1 & 2.
  int pill1Cy = int(std::round(top + pillHh));
  int pill1Left = int(std::round(float(W) * 0.5f - pillW * 0.5f));
  int pill1Right = int(std::round(float(W) * 0.5f + pillW * 0.5f));
  Pixel farLeftBg = sample(img, W, H, pill1Left - 24, pill1Cy);
  Pixel farRightBg = sample(img, W, H, pill1Right + 24, pill1Cy);
  for (int off : {2, 4, 6}) {
    Pixel nearL = sample(img, W, H, pill1Left - off, pill1Cy);
    Pixel nearR = sample(img, W, H, pill1Right + off, pill1Cy);
    CHECK(nearL.luma() >= farLeftBg.luma() - 0.025f);
    CHECK(nearR.luma() >= farRightBg.luma() - 0.025f);
  }
  int gapY = int(std::round(top + pillHh * 2.f + gap * 0.5f));
  Pixel gapFarBg = sample(img, W, H, pill1Left - 24, gapY);
  Pixel gapMid = sample(img, W, H, cx, gapY);
  CHECK(gapMid.luma() >= gapFarBg.luma() - 0.03f);

  // Verify +2 more pill is centered beneath the 3rd pill.
  int moreY = int(std::round(top + 3.f * (pillHh * 2.f + gap) + 12.f));
  Pixel morePx = sample(img, W, H, cx, moreY);
  Pixel moreSide = sample(img, W, H, cx - 120, moreY);
  CHECK(colorDist(morePx, Rgba{moreSide.r, moreSide.g, moreSide.b, 1.f}) > 0.05f);

  // Ensure top-center notification stack does not overlap the centered clock.
  float notifBottom = top + 3.f * (pillHh * 2.f + gap) + 32.f;
  CHECK(fi.layout.clock.clockBox.y > notifBottom);

  out.destroy();
  fbo.destroy();
  renderer.shutdown();

  if (failures == 0)
    std::puts("render snapshot test passed");
  return failures ? 1 : 0;
}
