#include "cursor_manager.h"

#include <cmath>
#include <cstdlib>

#ifdef HAVE_CURSOR_SHAPE
#include "cursor-shape-v1-client-protocol.h"
#endif

namespace llock {

CursorManager::~CursorManager() { shutdown(); }

void CursorManager::setDisplayObjects(wl_compositor *compositor, wl_shm *shm) {
  compositor_ = compositor;
  shm_ = shm;
}

void CursorManager::setShapeManager(wp_cursor_shape_manager_v1 *mgr, uint32_t globalName) {
#ifdef HAVE_CURSOR_SHAPE
  if (shapeDev_) {
    wp_cursor_shape_device_v1_destroy(shapeDev_);
    shapeDev_ = nullptr;
  }
  if (shapeMgr_) {
    wp_cursor_shape_manager_v1_destroy(shapeMgr_);
    shapeMgr_ = nullptr;
  }
  shapeMgr_ = mgr;
  shapeMgrName_ = globalName;
  ensureShapeDevice();
#else
  (void)mgr;
  (void)globalName;
#endif
}

void CursorManager::clearShapeManagerIfName(uint32_t globalName) {
#ifdef HAVE_CURSOR_SHAPE
  if (shapeMgr_ && shapeMgrName_ == globalName) {
    if (shapeDev_) {
      wp_cursor_shape_device_v1_destroy(shapeDev_);
      shapeDev_ = nullptr;
    }
    wp_cursor_shape_manager_v1_destroy(shapeMgr_);
    shapeMgr_ = nullptr;
    shapeMgrName_ = 0;
    resetTracking();
  }
#else
  (void)globalName;
#endif
}

void CursorManager::ensureShapeDevice() {
#ifdef HAVE_CURSOR_SHAPE
  if (!shapeDev_ && shapeMgr_ && ptr_)
    shapeDev_ = wp_cursor_shape_manager_v1_get_pointer(shapeMgr_, ptr_);
#endif
}

void CursorManager::attachPointer(wl_pointer *ptr) {
  if (ptr_ == ptr)
    return;
  detachPointer();
  ptr_ = ptr;
  ensureShapeDevice();
}

void CursorManager::detachPointer() {
#ifdef HAVE_CURSOR_SHAPE
  if (shapeDev_) {
    wp_cursor_shape_device_v1_destroy(shapeDev_);
    shapeDev_ = nullptr;
  }
#endif
  ptr_ = nullptr;
  resetTracking();
}

void CursorManager::resetTracking() {
  visible_ = false;
  lastSerial_ = 0;
  lastRole_ = CursorRole::Default;
}

bool CursorManager::ensureFallbackTheme(int intScale) {
  if (!shm_ || !compositor_)
    return false;
  if (cursorTheme_ && loadedScale_ == intScale)
    return true;
  if (cursorTheme_) {
    wl_cursor_theme_destroy(cursorTheme_);
    cursorTheme_ = nullptr;
    cursorDefault_ = cursorText_ = cursorPointer_ = nullptr;
    loadedScale_ = 0;
  }
  CursorEnvConfig env =
      resolveCursorEnv(std::getenv("XCURSOR_THEME"), std::getenv("HYPRCURSOR_THEME"),
                       std::getenv("XCURSOR_SIZE"), std::getenv("HYPRCURSOR_SIZE"));
  const int pixelSize = env.size * intScale;
  if (!env.theme.empty())
    cursorTheme_ = wl_cursor_theme_load(env.theme.c_str(), pixelSize, shm_);
  if (!cursorTheme_)
    cursorTheme_ = wl_cursor_theme_load(nullptr, pixelSize, shm_);
  if (!cursorTheme_)
    return false;

  cursorDefault_ = wl_cursor_theme_get_cursor(cursorTheme_, "default");
  if (!cursorDefault_)
    cursorDefault_ = wl_cursor_theme_get_cursor(cursorTheme_, "left_ptr");

  cursorText_ = wl_cursor_theme_get_cursor(cursorTheme_, "text");
  if (!cursorText_)
    cursorText_ = wl_cursor_theme_get_cursor(cursorTheme_, "xterm");
  if (!cursorText_)
    cursorText_ = wl_cursor_theme_get_cursor(cursorTheme_, "ibeam");

  cursorPointer_ = wl_cursor_theme_get_cursor(cursorTheme_, "pointer");
  if (!cursorPointer_)
    cursorPointer_ = wl_cursor_theme_get_cursor(cursorTheme_, "hand2");
  if (!cursorPointer_)
    cursorPointer_ = wl_cursor_theme_get_cursor(cursorTheme_, "hand1");

  loadedScale_ = intScale;
  return cursorDefault_ != nullptr;
}

wl_cursor *CursorManager::cursorForRole(CursorRole role) const {
  switch (role) {
  case CursorRole::Text:
    return cursorText_ ? cursorText_ : cursorDefault_;
  case CursorRole::Pointer:
    return cursorPointer_ ? cursorPointer_ : cursorDefault_;
  case CursorRole::Default:
  default:
    return cursorDefault_;
  }
}

void CursorManager::apply(uint32_t enterSerial, CursorRole role, float outputScale) {
  if (!ptr_ || !enterSerial)
    return;
  if (visible_ && lastSerial_ == enterSerial && lastRole_ == role)
    return;

#ifdef HAVE_CURSOR_SHAPE
  if (shapeDev_) {
    uint32_t shape = WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT;
    if (role == CursorRole::Text)
      shape = WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_TEXT;
    else if (role == CursorRole::Pointer)
      shape = WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_POINTER;
    wp_cursor_shape_device_v1_set_shape(shapeDev_, enterSerial, shape);
    visible_ = true;
    lastSerial_ = enterSerial;
    lastRole_ = role;
    return;
  }
#endif

  const int intScale = std::clamp(int(std::ceil(std::isfinite(outputScale) ? outputScale : 1.f)),
                                  1, 4);
  if (!ensureFallbackTheme(intScale))
    return;
  wl_cursor *cur = cursorForRole(role);
  if (!cur || cur->image_count < 1 || !cur->images[0])
    return;
  wl_cursor_image *img = cur->images[0];
  wl_buffer *buf = wl_cursor_image_get_buffer(img);
  if (!buf)
    return;
  if (!cursorSurface_) {
    cursorSurface_ = wl_compositor_create_surface(compositor_);
    if (!cursorSurface_)
      return;
  }
  if (wl_surface_get_version(cursorSurface_) >= 3)
    wl_surface_set_buffer_scale(cursorSurface_, intScale);
  wl_surface_attach(cursorSurface_, buf, 0, 0);
  wl_surface_damage_buffer(cursorSurface_, 0, 0, int32_t(img->width), int32_t(img->height));
  wl_surface_commit(cursorSurface_);
  wl_pointer_set_cursor(ptr_, enterSerial, cursorSurface_, int32_t(img->hotspot_x) / intScale,
                        int32_t(img->hotspot_y) / intScale);
  visible_ = true;
  lastSerial_ = enterSerial;
  lastRole_ = role;
}

void CursorManager::hide(uint32_t enterSerial) {
  if (!ptr_ || !enterSerial)
    return;
  if (!visible_ && lastSerial_ == enterSerial)
    return;
  wl_pointer_set_cursor(ptr_, enterSerial, nullptr, 0, 0);
  visible_ = false;
  lastSerial_ = enterSerial;
}

void CursorManager::shutdown() {
  detachPointer();
#ifdef HAVE_CURSOR_SHAPE
  if (shapeMgr_) {
    wp_cursor_shape_manager_v1_destroy(shapeMgr_);
    shapeMgr_ = nullptr;
    shapeMgrName_ = 0;
  }
#endif
  if (cursorSurface_) {
    wl_surface_destroy(cursorSurface_);
    cursorSurface_ = nullptr;
  }
  if (cursorTheme_) {
    wl_cursor_theme_destroy(cursorTheme_);
    cursorTheme_ = nullptr;
    cursorDefault_ = cursorText_ = cursorPointer_ = nullptr;
    loadedScale_ = 0;
  }
  compositor_ = nullptr;
  shm_ = nullptr;
}

} // namespace llock
