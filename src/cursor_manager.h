// Wayland cursor manager for logical-lock.
// Primary path: wp-cursor-shape-v1 (matches compositor cursor theme & size).
// Fallback path: wl_cursor_theme_load honoring XCURSOR_*/HYPRCURSOR_* & output scale.
#pragma once

#include <wayland-client.h>
#include <wayland-cursor.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <string>

struct wp_cursor_shape_manager_v1;
struct wp_cursor_shape_device_v1;

namespace llock {

enum class CursorRole { Default, Text, Pointer };

struct CursorEnvConfig {
  std::string theme; // empty means libwayland-cursor default
  int size = 24;
};

inline CursorEnvConfig resolveCursorEnv(const char *xcursorTheme, const char *hyprcursorTheme,
                                        const char *xcursorSize, const char *hyprcursorSize) {
  auto trimNonEmpty = [](const char *s) -> std::string {
    if (!s)
      return "";
    std::string out(s);
    size_t b = 0, e = out.size();
    while (b < e && std::isspace(static_cast<unsigned char>(out[b])))
      ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(out[e - 1])))
      --e;
    return out.substr(b, e - b);
  };
  auto parsePositiveSize = [](const char *s) -> int {
    if (!s)
      return 0;
    while (*s && std::isspace(static_cast<unsigned char>(*s)))
      ++s;
    if (*s < '0' || *s > '9')
      return 0;
    long v = 0;
    while (*s >= '0' && *s <= '9') {
      v = v * 10 + (*s - '0');
      if (v > 1024)
        return 128;
      ++s;
    }
    return v > 0 ? int(v) : 0;
  };

  CursorEnvConfig cfg;
  cfg.theme = trimNonEmpty(xcursorTheme);
  if (cfg.theme.empty())
    cfg.theme = trimNonEmpty(hyprcursorTheme);

  int sz = parsePositiveSize(xcursorSize);
  if (sz <= 0)
    sz = parsePositiveSize(hyprcursorSize);
  if (sz <= 0)
    sz = 24;
  cfg.size = std::clamp(sz, 12, 128);
  return cfg;
}

class CursorManager {
public:
  CursorManager() = default;
  ~CursorManager();
  CursorManager(const CursorManager &) = delete;
  CursorManager &operator=(const CursorManager &) = delete;

  void setDisplayObjects(wl_compositor *compositor, wl_shm *shm);
  void setShapeManager(wp_cursor_shape_manager_v1 *mgr, uint32_t globalName);
  void clearShapeManagerIfName(uint32_t globalName);
  bool hasShapeManager() const { return shapeMgr_ != nullptr; }
  bool hasShapeDevice() const { return shapeDev_ != nullptr; }

  void attachPointer(wl_pointer *ptr);
  void detachPointer();
  void apply(uint32_t enterSerial, CursorRole role, float outputScale);
  void hide(uint32_t enterSerial);
  void resetTracking();
  void shutdown();

private:
  void ensureShapeDevice();
  bool ensureFallbackTheme(int intScale);
  wl_cursor *cursorForRole(CursorRole role) const;

  wl_compositor *compositor_ = nullptr;
  wl_shm *shm_ = nullptr;
  wl_pointer *ptr_ = nullptr;

  wp_cursor_shape_manager_v1 *shapeMgr_ = nullptr;
  uint32_t shapeMgrName_ = 0;
  wp_cursor_shape_device_v1 *shapeDev_ = nullptr;

  wl_cursor_theme *cursorTheme_ = nullptr;
  wl_cursor *cursorDefault_ = nullptr;
  wl_cursor *cursorText_ = nullptr;
  wl_cursor *cursorPointer_ = nullptr;
  wl_surface *cursorSurface_ = nullptr;
  int loadedScale_ = 0;

  bool visible_ = false;
  uint32_t lastSerial_ = 0;
  CursorRole lastRole_ = CursorRole::Default;
};

} // namespace llock
