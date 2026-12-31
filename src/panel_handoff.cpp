#include "panel_handoff.h"

#include <poll.h>
#include <systemd/sd-bus.h>
#include <time.h>
#include <wayland-client.h>

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstdio>

namespace llock {

namespace {

struct PanelTarget {
  const char *service;
  const char *path;
  const char *iface;
};

constexpr PanelTarget kTargets[2] = {
    {"org.logical.Bar", "/org/logical/Bar", "org.logical.Bar"},
    {"org.logical.Dock", "/org/logical/Dock", "org.logical.Dock"},
};

int64_t monotonicMs() {
  timespec ts{};
  if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
    return 0;
  return int64_t(ts.tv_sec) * 1000LL + int64_t(ts.tv_nsec) / 1000000LL;
}

struct ReplyState {
  int replies = 0;
  int accepted = 0;
};

int onSetHiddenReply(sd_bus_message *reply, void *userdata, sd_bus_error *) {
  auto *st = static_cast<ReplyState *>(userdata);
  if (st) {
    ++st->replies;
    if (reply && !sd_bus_message_is_method_error(reply, nullptr))
      ++st->accepted;
  }
  return 0;
}

} // namespace

PanelHandoff::~PanelHandoff() {
  restore();
  if (bus_) {
    sd_bus_flush_close_unref(bus_);
    bus_ = nullptr;
  }
}

bool PanelHandoff::ensureBus() {
  if (bus_)
    return true;
  if (sd_bus_open_user(&bus_) < 0 || !bus_) {
    bus_ = nullptr;
    return false;
  }
  sd_bus_set_method_call_timeout(bus_, kCallTimeoutUsec);
  return true;
}

void PanelHandoff::sendSetHiddenBatch(bool hidden, int waitRepliesMs, int *outAccepted,
                                      int wallFd, bool *wallDone,
                                      const std::function<void()> *onWallReady) {
  if (outAccepted)
    *outAccepted = 0;
  if (!ensureBus())
    return;

  ReplyState state{};
  sd_bus_slot *slots[2] = {nullptr, nullptr};
  int sent = 0;
  const int bval = hidden ? 1 : 0;

  for (size_t i = 0; i < 2; ++i) {
    sd_bus_message *msg = nullptr;
    int r = sd_bus_message_new_method_call(bus_, &msg, kTargets[i].service, kTargets[i].path,
                                           kTargets[i].iface, "SetExternalHidden");
    if (r < 0 || !msg)
      continue;
    if (sd_bus_message_append(msg, "b", bval) >= 0 &&
        sd_bus_call_async(bus_, &slots[i], msg, onSetHiddenReply, &state, kCallTimeoutUsec) >= 0) {
      ++sent;
    }
    sd_bus_message_unref(msg);
  }

  if (sent == 0)
    return;
  sd_bus_flush(bus_);

  const int64_t deadline = monotonicMs() + waitRepliesMs;
  while (state.replies < sent) {
    while (sd_bus_process(bus_, nullptr) > 0) {
    }
    if (state.replies >= sent)
      break;
    int64_t rem = deadline - monotonicMs();
    if (rem <= 0)
      break;

    pollfd fds[2]{};
    nfds_t nfds = 0;
    const int bfd = sd_bus_get_fd(bus_);
    int idxBus = -1;
    int idxWall = -1;
    if (bfd >= 0) {
      idxBus = int(nfds++);
      int ev = sd_bus_get_events(bus_);
      fds[idxBus] = {bfd, short(ev ? ev : POLLIN), 0};
    }
    if (wallFd >= 0 && wallDone && !*wallDone && onWallReady && *onWallReady) {
      idxWall = int(nfds++);
      fds[idxWall] = {wallFd, POLLIN, 0};
    }
    if (nfds == 0)
      break;

    uint64_t busUsec = UINT64_MAX;
    if (sd_bus_get_timeout(bus_, &busUsec) >= 0 && busUsec != UINT64_MAX) {
      uint64_t nowUsec = uint64_t(monotonicMs()) * 1000ULL;
      int64_t busRemMs = busUsec > nowUsec ? int64_t((busUsec - nowUsec + 999ULL) / 1000ULL) : 0;
      rem = std::min<int64_t>(rem, busRemMs);
    }

    int rc = poll(fds, nfds, int(std::clamp<int64_t>(rem, 0, waitRepliesMs)));
    if (rc < 0 && errno == EINTR)
      continue;
    if (idxWall >= 0 && rc > 0 && (fds[idxWall].revents & POLLIN)) {
      *wallDone = true;
      (*onWallReady)();
    }
    while (sd_bus_process(bus_, nullptr) > 0) {
    }
  }

  for (auto *&sl : slots) {
    if (sl) {
      sd_bus_slot_unref(sl);
      sl = nullptr;
    }
  }
  if (outAccepted)
    *outAccepted = state.accepted;
}

void PanelHandoff::hideAndWait(wl_display *dpy, int wallFd,
                               const std::function<void()> &onWallReady) {
  const int64_t startMs = monotonicMs();
  if (dpy)
    wl_display_flush(dpy);

  int accepted = 0;
  bool wallDone = false;
  hiddenActive_ = true;
  sendSetHiddenBatch(true, kReplyBudgetMs, &accepted, wallFd, &wallDone, &onWallReady);

  if (accepted == 0)
    return;

  const int64_t targetMs = startMs + kHandoffDelayMs;
  while (true) {
    int64_t rem = targetMs - monotonicMs();
    if (rem <= 0)
      break;
    if (wallFd >= 0 && !wallDone && onWallReady) {
      pollfd p{wallFd, POLLIN, 0};
      int rc = poll(&p, 1, int(rem));
      if (rc > 0 && (p.revents & POLLIN)) {
        wallDone = true;
        onWallReady();
      } else if (rc < 0 && errno == EINTR) {
        continue;
      }
    } else {
      timespec ts{};
      ts.tv_sec = time_t(rem / 1000);
      ts.tv_nsec = long((rem % 1000) * 1000000L);
      nanosleep(&ts, nullptr);
      break;
    }
  }
}

void PanelHandoff::restore() {
  if (!hiddenActive_)
    return;
  hiddenActive_ = false;
  sendSetHiddenBatch(false, kReplyBudgetMs, nullptr);
}

} // namespace llock
