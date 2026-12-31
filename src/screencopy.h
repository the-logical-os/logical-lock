// One-shot wlr-screencopy-v1 desktop capture used to blend cleanly on enter/exit.
#pragma once

#include <cstdint>
#include <utility>
#include <vector>

struct wl_display;
struct wl_output;
struct wl_shm;
struct zwlr_screencopy_manager_v1;

namespace llock {

struct CapturedFrame {
  uint32_t outputName = 0;
  int width = 0;
  int height = 0;
  std::vector<uint8_t> rgba;
};

// Captures one frame per output with a bounded 500ms deadline.
// Returns only successfully captured & converted RGBA8 frames.
std::vector<CapturedFrame> captureDesktopOutputs(
    wl_display *dpy, wl_shm *shm, zwlr_screencopy_manager_v1 *screencopyMgr,
    const std::vector<std::pair<uint32_t, wl_output *>> &outputs);

} // namespace llock
