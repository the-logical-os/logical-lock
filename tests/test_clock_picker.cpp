#include <logical-settings/PluginAPI.hpp>

#include <cairo/cairo.h>
#include <dlfcn.h>
#include <linux/input-event-codes.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>

#include "json.h"

namespace {

int failures = 0;
#define CHECK(c)                                                                                   \
  do {                                                                                             \
    if (!(c)) {                                                                                    \
      std::fprintf(stderr, "FAIL %s:%d  %s\n", __FILE__, __LINE__, #c);                            \
      ++failures;                                                                                  \
    }                                                                                              \
  } while (0)

struct MockHost {
  std::string jsonText = R"({
  "clock": {
    "style": "digital",
    "cookie": {
      "sides": 14
    },
    "digital": {
      "preset": "stacked_bold",
      "colorRole": "on_surface",
      "size": "medium",
      "showDate": true,
      "animateChange": true
    }
  },
  "background": {
    "blur": {
      "radius": 80
    }
  }
}
)";
  int redrawCount = 0;
  int notifyCount = 0;
  int writeCount = 0;
  int toastCount = 0;
  LsetCursorKind lastCursor = LSET_CURSOR_DEFAULT;
};

const char *mockGetConfigPath(void *, const char *) { return "/tmp/mock-lock.json"; }

char *mockAllocReadConfigJson(void *hd, const char *) {
  auto *mh = static_cast<MockHost *>(hd);
  char *buf = static_cast<char *>(std::malloc(mh->jsonText.size() + 1));
  if (!buf)
    return nullptr;
  std::memcpy(buf, mh->jsonText.c_str(), mh->jsonText.size() + 1);
  return buf;
}

void mockFreeString(void *, char *p) { std::free(p); }

bool mockWriteConfigJson(void *hd, const char *, const char *jsonUtf8) {
  auto *mh = static_cast<MockHost *>(hd);
  if (!jsonUtf8)
    return false;
  mh->jsonText = jsonUtf8;
  ++mh->writeCount;
  return true;
}

void mockRequestRedraw(void *hd) { ++static_cast<MockHost *>(hd)->redrawCount; }
void mockSetCursor(void *hd, LsetCursorKind k) { static_cast<MockHost *>(hd)->lastCursor = k; }
void mockShowToast(void *hd, const char *, bool) { ++static_cast<MockHost *>(hd)->toastCount; }
void mockNotifyConfigChanged(void *hd, const char *) { ++static_cast<MockHost *>(hd)->notifyCount; }
void mockOpenPage(void *, const char *) {}
void mockSpawnDetached(void *, const char *const *) {}

void click(LsetPluginInstance &inst, double x, double y, uint64_t &nowMs) {
  inst.vtable.onPointerMotion(inst.userdata, x, y, nowMs);
  inst.vtable.onPointerButton(inst.userdata, BTN_LEFT, true, x, y, nowMs);
  nowMs += 30;
  inst.vtable.onPointerButton(inst.userdata, BTN_LEFT, false, x, y, nowMs);
}

int countNonTransparentPixels(cairo_surface_t *surf, int w, int h) {
  cairo_surface_flush(surf);
  const unsigned char *data = cairo_image_surface_get_data(surf);
  int stride = cairo_image_surface_get_stride(surf);
  int count = 0;
  for (int y = 0; y < h; ++y) {
    const uint32_t *row = reinterpret_cast<const uint32_t *>(data + y * stride);
    for (int x = 0; x < w; ++x) {
      if ((row[x] >> 24) > 0)
        ++count;
    }
  }
  return count;
}

} // namespace

int main(int argc, char **argv) {
  const char *pluginPath = (argc > 1) ? argv[1] : "./logical-lock-clock-picker.so";
  void *dl = dlopen(pluginPath, RTLD_NOW | RTLD_LOCAL);
  if (!dl) {
    std::fprintf(stderr, "dlopen(%s) failed: %s\n", pluginPath, dlerror());
    return 1;
  }
  auto createFn = reinterpret_cast<LsetPluginCreateFn>(dlsym(dl, "lset_plugin_create"));
  CHECK(createFn != nullptr);
  if (!createFn) {
    dlclose(dl);
    return 1;
  }

  MockHost mh;
  LsetHostApi host{};
  host.apiVersion = LSET_PLUGIN_API_VERSION;
  host.hostData = &mh;
  host.requestRedraw = mockRequestRedraw;
  host.setCursor = mockSetCursor;
  host.showToast = mockShowToast;
  host.getConfigPath = mockGetConfigPath;
  host.allocReadConfigJson = mockAllocReadConfigJson;
  host.freeString = mockFreeString;
  host.writeConfigJson = mockWriteConfigJson;
  host.notifyConfigChanged = mockNotifyConfigChanged;
  host.openPage = mockOpenPage;
  host.spawnDetached = mockSpawnDetached;

  LsetPluginInstance inst{};
  CHECK(createFn(&host, "logical-lock.digital-clock", "lock", &inst));
  CHECK(inst.userdata != nullptr);

  double hWide = inst.vtable.measureHeight(inst.userdata, 700.0);
  double hNarrow = inst.vtable.measureHeight(inst.userdata, 360.0);
  CHECK(std::isfinite(hWide) && hWide > 200.0);
  CHECK(std::isfinite(hNarrow) && hNarrow > hWide); // wraps cleanly when narrow

  lui::Theme theme;
  theme.recomputeColors(lui::ThemeConfig{});
  const int W = 700;
  const int H = int(std::ceil(hWide));
  cairo_surface_t *surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, W, H);
  CHECK(surf != nullptr && cairo_surface_status(surf) == CAIRO_STATUS_SUCCESS);
  cairo_t *cr = cairo_create(surf);
  lui::Rect area{0.0, 0.0, double(W), double(H)};

  uint64_t nowMs = 1000;
  inst.vtable.render(inst.userdata, cr, &theme, area, nowMs);
  CHECK(countNonTransparentPixels(surf, W, H) > W * H / 2);

  // Idle initially (no wakeup requested)
  CHECK(inst.vtable.nextWakeupMs(inst.userdata, nowMs) == std::numeric_limits<uint64_t>::max());

  // Click second preset tile ("tall_condensed"): row starts at y=64, 6 tiles centered in 668px
  // tileW=74, gap=12 => total=6*74+5*12=504 => startX=16+(668-504)/2=98 => tile[1] center=(221, 101)
  click(inst, 221.0, 101.0, nowMs);
  CHECK(mh.lastCursor == LSET_CURSOR_POINTER);
  CHECK(mh.writeCount == 1);
  CHECK(mh.notifyCount == 1);
  CHECK(mh.redrawCount > 0);
  CHECK(inst.vtable.nextWakeupMs(inst.userdata, nowMs) != std::numeric_limits<uint64_t>::max());

  // Advance springs while rendering mid-transition frames until settled
  for (int i = 0; i < 120; ++i) {
    nowMs += 16;
    bool running = inst.vtable.tick(inst.userdata, nowMs);
    if (i < 3)
      inst.vtable.render(inst.userdata, cr, &theme, area, nowMs);
    if (!running)
      break;
  }
  CHECK(inst.vtable.nextWakeupMs(inst.userdata, nowMs) == std::numeric_limits<uint64_t>::max());

  // Click first color chip ("primary")
  // dividerY = 64 + 74 + 16 = 154; colorRowY = 171; chipsX = 84, w=(600-24)/4=144 => chip[0] center=(156, 191)
  click(inst, 156.0, 191.0, nowMs);
  // Click third size segment ("large"): sizeRowY = 171 + 40 + 12 = 223 => seg[2] center=(584, 244)
  click(inst, 584.0, 244.0, nowMs);
  // Click Show date switch row: y = 223 + 42 + 12 = 277 => center y = 303
  click(inst, 350.0, 303.0, nowMs);
  // Click Animate time change switch row: y = 277 + 52 + 4 = 333 => center y = 359
  click(inst, 350.0, 359.0, nowMs);

  llock::Json parsed;
  CHECK(llock::parseJson(mh.jsonText, parsed));
  CHECK(parsed.str("clock.digital.preset", "") == "tall_condensed");
  CHECK(parsed.str("clock.digital.colorRole", "") == "primary");
  CHECK(parsed.str("clock.color", "") == "primary");
  CHECK(parsed.str("clock.digital.size", "") == "large");
  CHECK(!parsed.boolean("clock.digital.showDate", true));
  CHECK(!parsed.boolean("clock.digital.animateChange", true));
  // Untouched keys strictly preserved
  CHECK(int(parsed.num("clock.cookie.sides", 0.0)) == 14);
  CHECK(int(parsed.num("background.blur.radius", 0.0)) == 80);

  // Settle all springs again
  for (int i = 0; i < 120; ++i) {
    nowMs += 16;
    if (!inst.vtable.tick(inst.userdata, nowMs))
      break;
  }
  CHECK(inst.vtable.nextWakeupMs(inst.userdata, nowMs) == std::numeric_limits<uint64_t>::max());

  // Verify narrow render doesn't crash or leave blank canvas
  const int NW = 360;
  const int NH = int(std::ceil(hNarrow));
  cairo_surface_t *nsurf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, NW, NH);
  cairo_t *ncr = cairo_create(nsurf);
  inst.vtable.render(inst.userdata, ncr, &theme, {0.0, 0.0, double(NW), double(NH)}, nowMs);
  CHECK(countNonTransparentPixels(nsurf, NW, NH) > NW * NH / 2);
  cairo_destroy(ncr);
  cairo_surface_destroy(nsurf);

  cairo_destroy(cr);
  cairo_surface_destroy(surf);
  inst.vtable.destroy(inst.userdata);
  dlclose(dl);

  if (failures == 0)
    std::puts("clock picker plugin smoke test passed");
  return failures ? 1 : 0;
}
