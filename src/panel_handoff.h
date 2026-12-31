// Non-blocking fail-safe D-Bus handoff to smoothly hide logical-bar and
// logical-dock before ext-session-lock-v1 takes over, and restore them on unlock.
#pragma once

#include <cstdint>
#include <functional>

struct sd_bus;
struct wl_display;

namespace llock {

class PanelHandoff {
public:
  static constexpr int kReplyBudgetMs = 60;
  static constexpr int kHandoffDelayMs = 220;
  static constexpr uint64_t kCallTimeoutUsec = 150000ULL;

  PanelHandoff() = default;
  ~PanelHandoff();
  PanelHandoff(const PanelHandoff &) = delete;
  PanelHandoff &operator=(const PanelHandoff &) = delete;

  // Sends async SetExternalHidden(true) to org.logical.Bar and org.logical.Dock.
  // Returns immediately if D-Bus is unavailable or neither service responds;
  // otherwise waits up to kHandoffDelayMs while optionally harvesting wallFd.
  void hideAndWait(wl_display *dpy, int wallFd, const std::function<void()> &onWallReady);

  // Idempotently sends SetExternalHidden(false) to both services.
  void restore();

  bool active() const { return hiddenActive_; }

private:
  bool ensureBus();
  void sendSetHiddenBatch(bool hidden, int waitRepliesMs, int *outAccepted,
                          int wallFd = -1, bool *wallDone = nullptr,
                          const std::function<void()> *onWallReady = nullptr);

  sd_bus *bus_ = nullptr;
  bool hiddenActive_ = false;
};

} // namespace llock
