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
#include "hypr_windows.h"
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

std::vector<uint8_t> makeSolidRgba(int w, int h, uint8_t r, uint8_t g, uint8_t b) {
  std::vector<uint8_t> px(size_t(w) * size_t(h) * 4);
  for (size_t i = 0; i < px.size(); i += 4) {
    px[i + 0] = r;
    px[i + 1] = g;
    px[i + 2] = b;
    px[i + 3] = 255;
  }
  return px;
}

std::vector<uint8_t> makeSplitDesktop(int w, int h) {
  std::vector<uint8_t> px(size_t(w) * size_t(h) * 4);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      size_t i = (size_t(y) * size_t(w) + size_t(x)) * 4;
      if (x < w / 2) {
        px[i + 0] = 235;
        px[i + 1] = 30;
        px[i + 2] = 30;
      } else {
        px[i + 0] = 30;
        px[i + 1] = 80;
        px[i + 2] = 235;
      }
      px[i + 3] = 255;
    }
  }
  return px;
}

std::vector<uint8_t> readbackTopDown(RenderTarget &fbo, int W, int H) {
  std::vector<uint8_t> raw(size_t(W) * size_t(H) * 4);
  glBindFramebuffer(GL_FRAMEBUFFER, fbo.fbo);
  glPixelStorei(GL_PACK_ALIGNMENT, 1);
  glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, raw.data());
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  std::vector<uint8_t> img(raw.size());
  size_t rowBytes = size_t(W) * 4;
  for (int y = 0; y < H; ++y) {
    const uint8_t *srcRow = raw.data() + size_t(H - 1 - y) * rowBytes;
    uint8_t *dstRow = img.data() + size_t(y) * rowBytes;
    std::copy(srcRow, srcRow + rowBytes, dstRow);
  }
  return img;
}

void testWindowScatterRender(Renderer &renderer, RenderTarget &fbo, int W, int H, float scale) {
  const char *monJson = R"([{"id":0,"name":"DP-1","x":0,"y":0,"width":1920,"height":1080,
    "scale":1.0,"transform":0,"activeWorkspace":{"id":1}}])";
  const char *cliJson = R"([
    {"mapped":true,"hidden":false,"at":[0,0],"size":[960,1080],"workspace":{"id":1},"focusHistoryID":1},
    {"mapped":true,"hidden":false,"at":[960,0],"size":[960,1080],"workspace":{"id":1},"focusHistoryID":0}
  ])";
  auto parsed = parseHyprlandWindows(monJson, cliJson, 12.f);
  CHECK(parsed.size() == 1 && parsed[0].windows.size() == 2);
  if (parsed.empty() || parsed[0].windows.size() != 2)
    return;

  LockConfig cfg;
  cfg.blurEnable = true;
  cfg.showNotifications = false;
  cfg.showPower = true;
  Palette pal;
  Scene scene(cfg);

  OutputGL sout;
  renderer.setWallpaper(makeSolidRgba(320, 180, 20, 180, 110), 320, 180);
  renderer.setDesktopCapture(sout, makeSplitDesktop(320, 180), 320, 180);
  renderer.setOutputWindows(sout, std::vector<WindowSlice>(parsed[0].windows));

  FrameInfo fi;
  fi.scene = &scene;
  fi.pal = &pal;
  fi.cfg = &cfg;
  fi.clockHourText = "09";
  fi.clockMinText = "30";
  fi.clockTimeText = "09:30";
  fi.dateLongText = "Wednesday, 30/12";
  fi.userText = "fb24m";
  fi.layoutCodeText = "en";
  fi.passwordEmpty = true;

  // t = 0ms: exact desktop slices at original pixel positions
  double t = 10.0;
  scene.start(t);
  renderer.render(sout, W, H, scale, fi, fbo.fbo);
  CHECK(glGetError() == GL_NO_ERROR);
  auto img0 = readbackTopDown(fbo, W, H);
  Pixel l0 = sample(img0, W, H, 480, 540);
  Pixel r0 = sample(img0, W, H, 1440, 540);
  CHECK(l0.r > 0.8f && l0.g < 0.25f && l0.b < 0.25f);
  CHECK(r0.b > 0.8f && r0.r < 0.25f);

  // t = 120ms: center seam reveals clean teal wallpaper, outer edges still show red/blue slices
  for (int i = 0; i < 6; ++i) {
    t += 0.020;
    scene.advance(t);
  }
  renderer.render(sout, W, H, scale, fi, fbo.fbo);
  CHECK(glGetError() == GL_NO_ERROR);
  auto imgMid = readbackTopDown(fbo, W, H);
  Pixel midSeam = sample(imgMid, W, H, 960, 260);
  Pixel midLeft = sample(imgMid, W, H, 220, 260);
  Pixel midRight = sample(imgMid, W, H, 1700, 260);
  CHECK(midSeam.g > midSeam.r + 0.15f && midSeam.g > midSeam.b + 0.05f);
  CHECK(midLeft.r > midLeft.g);
  CHECK(midRight.b > midRight.g);

  // t = 350ms+: windows completely faded out, clean wallpaper + veil everywhere
  for (int i = 0; i < 20; ++i) {
    t += 0.020;
    scene.advance(t);
  }
  renderer.render(sout, W, H, scale, fi, fbo.fbo);
  CHECK(glGetError() == GL_NO_ERROR);
  auto imgEnd = readbackTopDown(fbo, W, H);
  for (int sx : {220, 960, 1700}) {
    Pixel p = sample(imgEnd, W, H, sx, 260);
    CHECK(p.g > p.r + 0.10f && p.g > p.b + 0.05f);
  }

  // Exit at exitProgress = 1.0: slices return pixel-exact to original desktop positions
  scene.authResult(true, t);
  for (int i = 0; i < 15; ++i) {
    t += 0.020;
    scene.advance(t);
  }
  CHECK(scene.unlockFinished());
  renderer.render(sout, W, H, scale, fi, fbo.fbo);
  CHECK(glGetError() == GL_NO_ERROR);
  auto imgExit = readbackTopDown(fbo, W, H);
  Pixel le = sample(imgExit, W, H, 480, 540);
  Pixel re = sample(imgExit, W, H, 1440, 540);
  CHECK(le.r > 0.8f && le.g < 0.25f && le.b < 0.25f);
  CHECK(re.b > 0.8f && re.r < 0.25f);
  sout.destroy();

  // Wallpaper-not-ready fallback: renders desktop capture without flashing black
  OutputGL fbOut;
  Scene fbScene(cfg);
  renderer.setWallpaper({}, 0, 0);
  renderer.setDesktopCapture(fbOut, makeSplitDesktop(320, 180), 320, 180);
  renderer.setOutputWindows(fbOut, std::vector<WindowSlice>(parsed[0].windows));
  FrameInfo fbFi = fi;
  fbFi.scene = &fbScene;
  fbScene.start(20.0);
  renderer.render(fbOut, W, H, scale, fbFi, fbo.fbo);
  CHECK(glGetError() == GL_NO_ERROR);
  CHECK(fbOut.enterUsedFallback);
  auto imgFb = readbackTopDown(fbo, W, H);
  Pixel fl = sample(imgFb, W, H, 480, 540);
  Pixel fr = sample(imgFb, W, H, 1440, 540);
  CHECK(fl.r > 0.8f && fl.g < 0.25f && fl.b < 0.25f);
  CHECK(fr.b > 0.8f && fr.r < 0.25f);
  fbOut.destroy();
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

  testWindowScatterRender(renderer, fbo, W, H, kScale);

  out.destroy();
  fbo.destroy();
  renderer.shutdown();

  if (failures == 0)
    std::puts("render snapshot test passed");
  return failures ? 1 : 0;
}
