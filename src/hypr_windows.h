// Fast, fail-safe Hyprland IPC window geometry collector & scatter choreography math.
// Pure logic + POSIX AF_UNIX socket query (no Wayland, GL, or subprocess calls).
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace llock {

inline constexpr int kMaxScatterWindows = 32;
inline constexpr float kDefaultHyprRoundingPx = 12.f;
inline constexpr int kHyprIpcTimeoutMs = 50;
inline constexpr float kScatterEnterDurationSec = 0.280f;
inline constexpr float kScatterFadeDurationSec = 0.240f;
inline constexpr float kScatterMaxStaggerSec = 0.025f;
inline constexpr float kScatterExitDurationSec = 0.200f;
inline constexpr float kScatterExitMaxStaggerSec = 0.018f;

struct WindowSlice {
  // Normalized monitor-local rect in [0, 1], top-left origin.
  float u0 = 0.f, v0 = 0.f, u1 = 0.f, v1 = 0.f;
  float cornerRadiusLogical = kDefaultHyprRoundingPx; // 0 if fullscreen/edge-to-edge

  // Precomputed outward scatter vector & travel profile.
  float dirX = 0.f, dirY = 1.f;
  float travelFrac = 0.24f;  // 0.10 for centered/fullscreen windows
  float targetScale = 0.92f; // 0.90 for centered/fullscreen windows
  float staggerNorm = 0.f;   // [0, 1]: 0 peels first, 1 peels last

  bool centered = false;
  bool floating = false;
  bool fullscreen = false;
  bool specialWorkspace = false;
  int focusHistoryId = 0;
};

struct ScatterTransform {
  float x = 0.f, y = 0.f, w = 0.f, h = 0.f; // device px, top-left origin
  float offsetX = 0.f, offsetY = 0.f;
  float scale = 1.f;
  float alpha = 1.f;
  float cornerRadiusPx = 0.f;
};

struct MonitorWindows {
  std::string name;
  int monitorId = -1;
  float monX = 0.f, monY = 0.f, monW = 0.f, monH = 0.f, scale = 1.f;
  int activeWorkspaceId = 0, specialWorkspaceId = 0;
  bool hasSpecialWorkspace = false;
  std::vector<WindowSlice> windows;
};

// Parses `j/getoption decoration:rounding` response, returning `fallback` on error.
float parseHyprlandRoundingOption(std::string_view jsonText,
                                  float fallback = kDefaultHyprRoundingPx);

// Parses `j/monitors` + `j/clients` JSON into per-monitor back-to-front window slices.
std::vector<MonitorWindows> parseHyprlandWindows(std::string_view monitorsJson,
                                                 std::string_view clientsJson,
                                                 float defaultRounding = kDefaultHyprRoundingPx);

// Computes per-frame scatter rect, scale, alpha, and corner radius in device pixels.
ScatterTransform evalWindowScatter(const WindowSlice &win, float enterElapsedSec, bool exiting,
                                   float exitProgress, float W, float H, float scale);

// Evaluates forward enter scatter at normalized progress t in [0, 1].
ScatterTransform evalWindowScatterAtT(const WindowSlice &win, float t, float W, float H,
                                      float scale = 1.f);

// Resolves `$XDG_RUNTIME_DIR/hypr/$HYPRLAND_INSTANCE_SIGNATURE/.socket.sock`, or "".
std::string resolveHyprlandSocketPath();

// Sends a single command over a non-blocking AF_UNIX socket within `deadlineMs` (CLOCK_MONOTONIC).
bool queryHyprlandSocket(const std::string &socketPath, std::string_view command,
                         int64_t deadlineMs, std::string &outResponse);

// Collects visible windows per monitor connector name within `totalTimeoutMs`.
// Returns an empty map cleanly on any missing env, socket error, timeout, or parse failure.
std::unordered_map<std::string, std::vector<WindowSlice>>
collectHyprlandWindows(int totalTimeoutMs = kHyprIpcTimeoutMs);

} // namespace llock
