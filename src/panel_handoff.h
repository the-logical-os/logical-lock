// Non-blocking fail-safe D-Bus handoff to animate logical-bar and logical-dock
// in parallel with logical-lock's TOP scatter curtain and restore them on unlock.
#pragma once

#include <cstdint>
#include <functional>

struct sd_bus;
struct wl_display;

namespace llock {

class PanelHandoff {
public:
  static constexpr int kProbeBudgetMs = 30;
  static constexpr int kRestoreBudgetMs = 30;
  static constexpr uint64_t kCallTimeoutUsec = 100000ULL;

  PanelHandoff() = default;
  ~PanelHandoff();
  PanelHandoff(const PanelHandoff &) = delete;
  PanelHandoff &operator=(const PanelHandoff &) = delete;

  // Sends async SetExternalHidden(true) to org.logical.Bar and org.logical.Dock
  // and probes replies for at most kProbeBudgetMs (no 220ms sequential wait).
  // Returns true iff at least one panel service accepted the call.
  bool hideAsync(wl_display *dpy, int wallFd = -1,
                 const std::function<void()> &onWallReady = {});

  // Idempotent fire-and-forget SetExternalHidden(false) with zero blocking wait.
  void restoreAsync();

  // Idempotent SetExternalHidden(false) waiting up to kRestoreBudgetMs for replies.
  void restore();

  bool acceptedAny() const { return acceptedAny_; }
  bool active() const { return sentHide_; }

private:
  bool ensureBus();
  void sendSetHiddenBatch(bool hidden, int waitRepliesMs, int *outSent, int *outAccepted,
                          int wallFd = -1, bool *wallDone = nullptr,
                          const std::function<void()> *onWallReady = nullptr);

  sd_bus *bus_ = nullptr;
  bool sentHide_ = false;
  bool acceptedAny_ = false;
};

} // namespace llock
