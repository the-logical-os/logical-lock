#include "hypr_windows.h"

#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <cstring>

#include "json.h"
#include "spring.h"

namespace llock {

namespace {

constexpr size_t kMaxIpcResponseBytes = 1024u * 1024u;

int64_t monotonicMs() {
  timespec ts{};
  if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
    return 0;
  return int64_t(ts.tv_sec) * 1000LL + int64_t(ts.tv_nsec) / 1000000LL;
}

float clamp01(float v) { return std::isfinite(v) ? std::clamp(v, 0.f, 1.f) : 0.f; }

float smooth01(float v) {
  const float p = clamp01(v);
  return p * p * (3.f - 2.f * p);
}

struct ScopedFd {
  int fd = -1;
  explicit ScopedFd(int f) : fd(f) {}
  ~ScopedFd() {
    if (fd >= 0)
      close(fd);
  }
  ScopedFd(const ScopedFd &) = delete;
  ScopedFd &operator=(const ScopedFd &) = delete;
  int get() const { return fd; }
};

bool isSafeSignature(std::string_view sig) {
  if (sig.empty())
    return false;
  if (sig.find("..") != std::string_view::npos)
    return false;
  for (unsigned char c : sig) {
    if (c < 0x20u || c == '/' || c == '\\')
      return false;
  }
  return true;
}

bool waitFdEvent(int fd, short events, int64_t deadlineMs) {
  for (;;) {
    const int64_t rem = deadlineMs - monotonicMs();
    if (rem <= 0)
      return false;
    pollfd p{fd, events, 0};
    const int timeoutMs = int(std::min<int64_t>(rem, 1000));
    const int rc = poll(&p, 1, timeoutMs);
    if (rc < 0) {
      if (errno == EINTR)
        continue;
      return false;
    }
    if (rc == 0)
      return false;
    if (p.revents & events)
      return true;
    if (p.revents & (POLLERR | POLLHUP | POLLNVAL))
      return (events & POLLIN) != 0;
    return false;
  }
}

bool readVec2(const Json *arr, float &x, float &y) {
  if (!arr || arr->type != Json::Arr || arr->a.size() < 2)
    return false;
  const Json &a0 = arr->a[0];
  const Json &a1 = arr->a[1];
  if (a0.type != Json::Num || a1.type != Json::Num)
    return false;
  if (!std::isfinite(a0.n) || !std::isfinite(a1.n))
    return false;
  x = float(a0.n);
  y = float(a1.n);
  return true;
}

} // namespace

std::string resolveHyprlandSocketPath() {
  const char *xdg = std::getenv("XDG_RUNTIME_DIR");
  const char *sig = std::getenv("HYPRLAND_INSTANCE_SIGNATURE");
  if (!xdg || !*xdg || !sig || !*sig)
    return {};
  std::string_view sigView(sig);
  if (!isSafeSignature(sigView))
    return {};
  std::string path;
  path.reserve(std::strlen(xdg) + sigView.size() + 24);
  path.append(xdg);
  if (!path.empty() && path.back() != '/')
    path.push_back('/');
  path.append("hypr/");
  path.append(sigView);
  path.append("/.socket.sock");
  if (path.size() >= sizeof(sockaddr_un::sun_path))
    return {};
  return path;
}

bool queryHyprlandSocket(const std::string &socketPath, std::string_view command,
                         int64_t deadlineMs, std::string &outResponse) {
  outResponse.clear();
  if (socketPath.empty() || socketPath.size() >= sizeof(sockaddr_un::sun_path) || command.empty())
    return false;
  if (deadlineMs - monotonicMs() <= 0)
    return false;

  ScopedFd fd(socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0));
  if (fd.get() < 0)
    return false;

  sockaddr_un addr{};
  addr.sun_family = AF_UNIX;
  std::memcpy(addr.sun_path, socketPath.c_str(), socketPath.size() + 1);

  if (connect(fd.get(), reinterpret_cast<const sockaddr *>(&addr), sizeof(addr)) < 0) {
    if (errno != EINPROGRESS && errno != EAGAIN)
      return false;
    if (!waitFdEvent(fd.get(), POLLOUT, deadlineMs))
      return false;
    int soErr = 0;
    socklen_t soLen = sizeof(soErr);
    if (getsockopt(fd.get(), SOL_SOCKET, SO_ERROR, &soErr, &soLen) < 0 || soErr != 0)
      return false;
  }

  size_t sent = 0;
  while (sent < command.size()) {
    const ssize_t n = send(fd.get(), command.data() + sent, command.size() - sent, MSG_NOSIGNAL);
    if (n > 0) {
      sent += size_t(n);
      continue;
    }
    if (n < 0 && errno == EINTR)
      continue;
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
      if (!waitFdEvent(fd.get(), POLLOUT, deadlineMs))
        return false;
      continue;
    }
    return false;
  }

  char buf[8192];
  for (;;) {
    const ssize_t n = recv(fd.get(), buf, sizeof(buf), 0);
    if (n > 0) {
      if (outResponse.size() + size_t(n) > kMaxIpcResponseBytes) {
        outResponse.clear();
        return false;
      }
      outResponse.append(buf, size_t(n));
      continue;
    }
    if (n == 0)
      return !outResponse.empty();
    if (errno == EINTR)
      continue;
    if (errno == EAGAIN || errno == EWOULDBLOCK) {
      if (!waitFdEvent(fd.get(), POLLIN, deadlineMs)) {
        outResponse.clear();
        return false;
      }
      continue;
    }
    outResponse.clear();
    return false;
  }
}

float parseHyprlandRoundingOption(std::string_view jsonText, float fallback) {
  const float safeFallback = std::isfinite(fallback) ? std::clamp(fallback, 0.f, 64.f)
                                                     : kDefaultHyprRoundingPx;
  Json root;
  if (!parseJson(jsonText, root) || root.type != Json::Obj)
    return safeFallback;
  if (const Json *iv = root.find("int"); iv && iv->type == Json::Num && std::isfinite(iv->n))
    return std::clamp(float(iv->n), 0.f, 64.f);
  if (const Json *fv = root.find("float"); fv && fv->type == Json::Num && std::isfinite(fv->n))
    return std::clamp(float(fv->n), 0.f, 64.f);
  return safeFallback;
}

std::vector<MonitorWindows> parseHyprlandWindows(std::string_view monitorsJson,
                                                 std::string_view clientsJson,
                                                 float defaultRounding) {
  std::vector<MonitorWindows> result;
  Json monitorsDoc, clientsDoc;
  if (!parseJson(monitorsJson, monitorsDoc) || monitorsDoc.type != Json::Arr)
    return result;
  if (!parseJson(clientsJson, clientsDoc) || clientsDoc.type != Json::Arr)
    return result;

  const float baseRounding = std::isfinite(defaultRounding)
                                 ? std::clamp(defaultRounding, 0.f, 64.f)
                                 : kDefaultHyprRoundingPx;

  result.reserve(monitorsDoc.a.size());
  for (const Json &m : monitorsDoc.a) {
    if (m.type != Json::Obj)
      continue;
    if (m.boolean("disabled", false))
      continue;
    std::string name = m.str("name", "");
    const double physW = m.num("width", 0.0);
    const double physH = m.num("height", 0.0);
    if (name.empty() || !std::isfinite(physW) || !std::isfinite(physH) || physW <= 0.0 ||
        physH <= 0.0) {
      continue;
    }
    double scaleD = m.num("scale", 1.0);
    if (!std::isfinite(scaleD) || scaleD < 0.1)
      scaleD = 1.0;
    const float scale = float(scaleD);
    const int transform = int(std::lround(m.num("transform", 0.0)));
    const bool swapped = (transform & 1) != 0;
    const float monW = float((swapped ? physH : physW) / scaleD);
    const float monH = float((swapped ? physW : physH) / scaleD);
    if (!std::isfinite(monW) || !std::isfinite(monH) || monW <= 0.f || monH <= 0.f)
      continue;

    MonitorWindows mw;
    mw.name = std::move(name);
    mw.monitorId = int(std::lround(m.num("id", -1.0)));
    mw.monX = float(m.num("x", 0.0));
    mw.monY = float(m.num("y", 0.0));
    mw.monW = monW;
    mw.monH = monH;
    mw.scale = scale;
    mw.activeWorkspaceId = int(std::lround(m.num("activeWorkspace.id", 0.0)));
    mw.specialWorkspaceId = int(std::lround(m.num("specialWorkspace.id", 0.0)));
    const Json *spNameNode = m.path("specialWorkspace.name");
    const std::string spName = m.str("specialWorkspace.name", "");
    mw.hasSpecialWorkspace =
        (mw.specialWorkspaceId != 0) && (spNameNode == nullptr || !spName.empty());
    result.push_back(std::move(mw));
  }

  if (result.empty())
    return result;

  for (const Json &c : clientsDoc.a) {
    if (c.type != Json::Obj)
      continue;
    if (!c.boolean("mapped", false) || c.boolean("hidden", false))
      continue;
    float ax = 0.f, ay = 0.f, aw = 0.f, ah = 0.f;
    if (!readVec2(c.find("at"), ax, ay) || !readVec2(c.find("size"), aw, ah))
      continue;
    if (aw <= 0.f || ah <= 0.f)
      continue;
    const int wsId = int(std::lround(c.num("workspace.id", 0.0)));
    if (wsId == 0)
      continue;

    bool isFs = false;
    if (const Json *fsNode = c.find("fullscreen")) {
      if (fsNode->type == Json::Bool)
        isFs = fsNode->b && (std::lround(c.num("fullscreenMode", 0.0)) == 0);
      else if (fsNode->type == Json::Num && std::isfinite(fsNode->n))
        isFs = (std::lround(fsNode->n) >= 2);
    }
    const bool floating = c.boolean("floating", false);
    const int focusHistoryId = int(std::lround(c.num("focusHistoryID", 0.0)));

    for (MonitorWindows &mon : result) {
      const bool onSpecial = mon.hasSpecialWorkspace && (wsId == mon.specialWorkspaceId);
      const bool onActive = (mon.activeWorkspaceId != 0) && (wsId == mon.activeWorkspaceId);
      if (!onSpecial && !onActive)
        continue;

      const float lx0 = std::clamp(ax - mon.monX, 0.f, mon.monW);
      const float ly0 = std::clamp(ay - mon.monY, 0.f, mon.monH);
      const float lx1 = std::clamp(ax + aw - mon.monX, 0.f, mon.monW);
      const float ly1 = std::clamp(ay + ah - mon.monY, 0.f, mon.monH);
      if (lx1 - lx0 < 1.f || ly1 - ly0 < 1.f)
        continue;

      const bool edgeToEdge =
          lx0 <= 1.f && ly0 <= 1.f && lx1 >= mon.monW - 1.f && ly1 >= mon.monH - 1.f;
      const bool winFullscreen = isFs || edgeToEdge;

      WindowSlice ws;
      ws.u0 = lx0 / mon.monW;
      ws.v0 = ly0 / mon.monH;
      ws.u1 = lx1 / mon.monW;
      ws.v1 = ly1 / mon.monH;
      ws.fullscreen = winFullscreen;
      ws.cornerRadiusLogical = winFullscreen ? 0.f : baseRounding;
      ws.floating = floating;
      ws.specialWorkspace = onSpecial;
      ws.focusHistoryId = focusHistoryId;

      const float winCx = 0.5f * (lx0 + lx1);
      const float winCy = 0.5f * (ly0 + ly1);
      const float dx = winCx - 0.5f * mon.monW;
      const float dy = winCy - 0.5f * mon.monH;
      const float len = std::hypot(dx, dy);
      const float thresh = 0.08f * std::min(mon.monW, mon.monH);
      if (len <= thresh) {
        ws.centered = true;
        ws.dirX = 0.f;
        ws.dirY = 1.f;
        ws.travelFrac = 0.10f;
        ws.targetScale = 0.90f;
      } else {
        ws.centered = false;
        const float nx = dx / len;
        const float ny = dy / len;
        float bx = 0.f;
        float by = 0.f;
        if (std::fabs(nx) >= std::fabs(ny)) {
          bx = nx + 0.30f * (nx >= 0.f ? 1.f : -1.f);
          by = ny * 0.85f;
        } else {
          bx = nx * 0.85f;
          by = ny + 0.30f * (ny >= 0.f ? 1.f : -1.f);
        }
        const float blen = std::hypot(bx, by);
        ws.dirX = blen > 1e-6f ? (bx / blen) : nx;
        ws.dirY = blen > 1e-6f ? (by / blen) : ny;
        ws.travelFrac = 0.24f;
        ws.targetScale = 0.92f;
      }

      mon.windows.push_back(ws);
    }
  }

  for (MonitorWindows &mon : result) {
    std::stable_sort(mon.windows.begin(), mon.windows.end(),
                     [](const WindowSlice &a, const WindowSlice &b) {
                       if (a.specialWorkspace != b.specialWorkspace)
                         return !a.specialWorkspace;
                       if (a.floating != b.floating)
                         return !a.floating;
                       return a.focusHistoryId > b.focusHistoryId;
                     });
    if (mon.windows.size() > size_t(kMaxScatterWindows)) {
      mon.windows.erase(mon.windows.begin(), mon.windows.end() - kMaxScatterWindows);
    }

    const size_t n = mon.windows.size();
    const float maxDist = 0.5f * std::hypot(mon.monW, mon.monH);
    for (size_t i = 0; i < n; ++i) {
      WindowSlice &ws = mon.windows[i];
      if (n <= 1) {
        ws.staggerNorm = 0.f;
      } else {
        const float cx = (0.5f * (ws.u0 + ws.u1) - 0.5f) * mon.monW;
        const float cy = (0.5f * (ws.v0 + ws.v1) - 0.5f) * mon.monH;
        const float distNorm =
            maxDist > 1e-4f ? clamp01(std::hypot(cx, cy) / maxDist) : 0.f;
        const float zNorm = float(i) / float(n - 1);
        const float peelPriority =
            clamp01(0.55f * distNorm + 0.30f * zNorm + (ws.floating ? 0.15f : 0.f));
        ws.staggerNorm = 1.f - peelPriority;
      }
    }
  }

  return result;
}

ScatterTransform evalWindowScatter(const WindowSlice &win, float enterElapsedSec, bool exiting,
                                   float exitProgress, float W, float H, float scale) {
  ScatterTransform out;
  const float safeW = (std::isfinite(W) && W > 0.f) ? W : 0.f;
  const float safeH = (std::isfinite(H) && H > 0.f) ? H : 0.f;
  const float safeScale = (std::isfinite(scale) && scale > 0.f) ? scale : 1.f;
  const float el = std::isfinite(enterElapsedSec) ? std::max(0.f, enterElapsedSec) : 0.f;
  const float stag = clamp01(win.staggerNorm);

  const float origX = win.u0 * safeW;
  const float origY = win.v0 * safeH;
  const float origW = std::max(0.f, (win.u1 - win.u0) * safeW);
  const float origH = std::max(0.f, (win.v1 - win.v0) * safeH);
  const float origCx = origX + 0.5f * origW;
  const float origCy = origY + 0.5f * origH;

  const float delaySec = stag * kScatterMaxStaggerSec;
  const float rawMove =
      clamp01((el - delaySec) / std::max(0.01f, kScatterEnterDurationSec - delaySec));
  const float rawFade =
      clamp01((el - delaySec) / std::max(0.01f, kScatterFadeDurationSec - delaySec));
  float moveAmt = clamp01(evalCurve(CurveId::ExpressiveEffects, rawMove));
  float fadeAmt = smooth01(rawFade);

  if (exiting) {
    const float ep = clamp01(exitProgress);
    const float exitStag = stag * (kScatterExitMaxStaggerSec / kScatterExitDurationSec);
    const float localEp = clamp01((ep - exitStag) / std::max(0.05f, 1.f - exitStag));
    const float ret = clamp01(evalCurve(CurveId::EmphasizedDecel, localEp));
    moveAmt *= (1.f - ret);
    fadeAmt *= (1.f - ret);
  }

  const float travelPx =
      win.centered ? (win.travelFrac * safeH) : (win.travelFrac * std::max(safeW, safeH));
  out.offsetX = win.dirX * travelPx * moveAmt;
  out.offsetY = win.dirY * travelPx * moveAmt;
  out.scale = 1.f + (win.targetScale - 1.f) * moveAmt;
  out.alpha = clamp01(1.f - fadeAmt);
  out.w = origW * out.scale;
  out.h = origH * out.scale;
  out.x = origCx + out.offsetX - 0.5f * out.w;
  out.y = origCy + out.offsetY - 0.5f * out.h;
  out.cornerRadiusPx = win.fullscreen ? 0.f : (win.cornerRadiusLogical * safeScale * out.scale);
  return out;
}

ScatterTransform evalWindowScatterAtT(const WindowSlice &win, float t, float W, float H,
                                      float scale) {
  return evalWindowScatter(win, clamp01(t) * kScatterEnterDurationSec, false, 0.f, W, H, scale);
}

std::unordered_map<std::string, std::vector<WindowSlice>>
collectHyprlandWindows(int totalTimeoutMs) {
  std::unordered_map<std::string, std::vector<WindowSlice>> out;
  const std::string sockPath = resolveHyprlandSocketPath();
  if (sockPath.empty())
    return out;

  const int budgetMs = std::clamp(totalTimeoutMs, 1, 200);
  const int64_t deadlineMs = monotonicMs() + int64_t(budgetMs);

  std::string monitorsResp, clientsResp;
  if (!queryHyprlandSocket(sockPath, "j/monitors", deadlineMs, monitorsResp))
    return out;
  if (!queryHyprlandSocket(sockPath, "j/clients", deadlineMs, clientsResp))
    return out;

  float rounding = kDefaultHyprRoundingPx;
  if (deadlineMs - monotonicMs() >= 5) {
    std::string roundingResp;
    if (queryHyprlandSocket(sockPath, "j/getoption decoration:rounding", deadlineMs, roundingResp))
      rounding = parseHyprlandRoundingOption(roundingResp, kDefaultHyprRoundingPx);
  }

  std::vector<MonitorWindows> parsed = parseHyprlandWindows(monitorsResp, clientsResp, rounding);
  for (MonitorWindows &mw : parsed) {
    if (!mw.name.empty() && !mw.windows.empty())
      out.emplace(std::move(mw.name), std::move(mw.windows));
  }
  return out;
}

} // namespace llock
