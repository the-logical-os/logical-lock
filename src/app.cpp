#include "app.h"
#include "clock_presets.h"
#include "hypr_windows.h"
#include "power_actions.h"
#include "screencopy.h"
#include "xkb_layout.h"

#include <gdk-pixbuf/gdk-pixbuf.h>
#include <poll.h>
#include <signal.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/inotify.h>
#include <sys/mman.h>
#include <sys/signalfd.h>
#include <sys/timerfd.h>
#include <time.h>
#include <unistd.h>
#include <xkbcommon/xkbcommon-keysyms.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>

#include "ext-session-lock-v1-client-protocol.h"
#include "wlr-screencopy-unstable-v1-client-protocol.h"
#define namespace wl_namespace
#include "wlr-layer-shell-unstable-v1-client-protocol.h"
#undef namespace
#ifdef HAVE_FRACTIONAL_SCALE
#include "fractional-scale-v1-client-protocol.h"
#include "viewporter-client-protocol.h"
#endif
#ifdef HAVE_CURSOR_SHAPE
#include "cursor-shape-v1-client-protocol.h"
#endif

namespace fs = std::filesystem;

namespace llock {

double nowSeconds() {
  timespec ts{};
  if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
    return 0.0;
  return double(ts.tv_sec) + double(ts.tv_nsec) * 1e-9;
}

#define LLOG(...)                                                                                  \
  do {                                                                                             \
    std::fprintf(stderr, "logical-lock: " __VA_ARGS__);                                            \
    std::fputc('\n', stderr);                                                                      \
  } while (0)

// ------------------------------------------------------------------ listeners
namespace {
App *A(void *d) { return static_cast<App *>(d); }

void regGlobal(void *d, wl_registry *r, uint32_t n, const char *i, uint32_t v) {
  A(d)->onGlobal(r, n, i, v);
}
void regRemove(void *d, wl_registry *, uint32_t n) { A(d)->onGlobalRemove(n); }
const wl_registry_listener regL{regGlobal, regRemove};

void lockLocked(void *d, ext_session_lock_v1 *) { A(d)->onLocked(); }
void lockFinished(void *d, ext_session_lock_v1 *) { A(d)->onFinished(); }
const ext_session_lock_v1_listener lockL{lockLocked, lockFinished};

void lsConfigure(void *d, ext_session_lock_surface_v1 *, uint32_t serial, uint32_t w, uint32_t h) {
  auto *o = static_cast<Output *>(d);
  o->app->onConfigure(o, serial, w, h);
}
const ext_session_lock_surface_v1_listener lsL{lsConfigure};

void layerConfigure(void *d, zwlr_layer_surface_v1 *, uint32_t serial, uint32_t w, uint32_t h) {
  auto *o = static_cast<Output *>(d);
  o->app->onLayerConfigure(o, serial, w, h);
}
void layerClosed(void *d, zwlr_layer_surface_v1 *) {
  auto *o = static_cast<Output *>(d);
  o->app->onLayerClosed(o);
}
const zwlr_layer_surface_v1_listener layerL{layerConfigure, layerClosed};

void frameDone(void *d, wl_callback *cb, uint32_t) {
  auto *slot = static_cast<SurfaceSlot *>(d);
  if (slot && slot->owner && slot->owner->app)
    slot->owner->app->onSlotFrame(slot->owner, *slot, cb);
}
const wl_callback_listener frameL{frameDone};

void outGeometry(void *, wl_output *, int32_t, int32_t, int32_t, int32_t, int32_t, const char *,
                 const char *, int32_t) {}
void outMode(void *, wl_output *, uint32_t, int32_t, int32_t, int32_t) {}
void outDone(void *, wl_output *) {}
void outScale(void *d, wl_output *, int32_t s) {
  auto *o = static_cast<Output *>(d);
  o->app->onOutputScale(o, s);
}
void outName(void *d, wl_output *, const char *name) {
  auto *o = static_cast<Output *>(d);
  o->app->onOutputName(o, name);
}
void outDesc(void *, wl_output *, const char *) {}
const wl_output_listener outL{outGeometry, outMode, outDone, outScale, outName, outDesc};

#ifdef HAVE_FRACTIONAL_SCALE
void fracPrefScale(void *d, wp_fractional_scale_v1 *, uint32_t scale120) {
  auto *o = static_cast<Output *>(d);
  o->app->onPreferredScale(o, scale120);
}
const wp_fractional_scale_v1_listener fracL{fracPrefScale};
#endif

void seatCaps(void *d, wl_seat *s, uint32_t c) { A(d)->onSeatCaps(s, c); }
void seatName(void *, wl_seat *, const char *) {}
const wl_seat_listener seatL{seatCaps, seatName};

void kbKeymap(void *d, wl_keyboard *, uint32_t f, int fd, uint32_t sz) {
  A(d)->onKeymap(f, fd, sz);
}
void kbEnter(void *d, wl_keyboard *, uint32_t, wl_surface *surf, wl_array *keys) {
  A(d)->onKeyboardEnter(surf, keys);
}
void kbLeave(void *d, wl_keyboard *, uint32_t, wl_surface *surf) {
  A(d)->onKeyboardLeave(surf);
}
void kbKey(void *d, wl_keyboard *, uint32_t, uint32_t, uint32_t key, uint32_t st) {
  A(d)->onKey(key, st);
}
void kbMods(void *d, wl_keyboard *, uint32_t, uint32_t dep, uint32_t lat, uint32_t lock,
            uint32_t grp) {
  A(d)->onModifiers(dep, lat, lock, grp);
}
void kbRepeat(void *d, wl_keyboard *, int32_t rate, int32_t delay) {
  A(d)->onRepeatInfo(rate, delay);
}
const wl_keyboard_listener kbL{kbKeymap, kbEnter, kbLeave, kbKey, kbMods, kbRepeat};

void ptrEnter(void *d, wl_pointer *, uint32_t serial, wl_surface *surf, wl_fixed_t sx,
              wl_fixed_t sy) {
  A(d)->onPointerEnter(serial, surf, wl_fixed_to_double(sx), wl_fixed_to_double(sy));
}
void ptrLeave(void *d, wl_pointer *, uint32_t serial, wl_surface *) {
  A(d)->onPointerLeave(serial);
}
void ptrMotion(void *d, wl_pointer *, uint32_t time, wl_fixed_t sx, wl_fixed_t sy) {
  A(d)->onPointerMotion(time, wl_fixed_to_double(sx), wl_fixed_to_double(sy));
}
void ptrButton(void *d, wl_pointer *, uint32_t serial, uint32_t time, uint32_t button,
               uint32_t state) {
  A(d)->onPointerButton(serial, time, button, state);
}
void ptrAxis(void *, wl_pointer *, uint32_t, uint32_t, wl_fixed_t) {}
void ptrFrame(void *, wl_pointer *) {}
void ptrAxisSource(void *, wl_pointer *, uint32_t) {}
void ptrAxisStop(void *, wl_pointer *, uint32_t, uint32_t) {}
void ptrAxisDiscrete(void *, wl_pointer *, uint32_t, int32_t) {}
void ptrAxisValue120(void *, wl_pointer *, uint32_t, int32_t) {}
void ptrAxisRelativeDirection(void *, wl_pointer *, uint32_t, uint32_t) {}
void ptrWarp(void *, wl_pointer *, wl_fixed_t, wl_fixed_t) {}
const wl_pointer_listener ptrL{ptrEnter,      ptrLeave,      ptrMotion,
                               ptrButton,     ptrAxis,       ptrFrame,
                               ptrAxisSource, ptrAxisStop,   ptrAxisDiscrete,
                               ptrAxisValue120, ptrAxisRelativeDirection, ptrWarp};

DockButton dockButtonFor(DockHit h) {
  switch (h) {
  case DockHit::Confirm:
    return DockButton::Confirm;
  case DockHit::Sleep:
    return DockButton::Sleep;
  case DockHit::Poweroff:
    return DockButton::Poweroff;
  case DockHit::Reboot:
    return DockButton::Reboot;
  default:
    return DockButton::Count;
  }
}

const Box *buttonBoxFor(const LockLayout &L, DockHit h) {
  switch (h) {
  case DockHit::Confirm:
    return &L.confirmBtn;
  case DockHit::Sleep:
    return &L.sleepBtn;
  case DockHit::Poweroff:
    return &L.powerBtn;
  case DockHit::Reboot:
    return &L.rebootBtn;
  default:
    return nullptr;
  }
}

const char *composeLocale() {
  const char *loc = std::getenv("LC_ALL");
  if (!loc || !*loc)
    loc = std::getenv("LC_CTYPE");
  if (!loc || !*loc)
    loc = std::getenv("LANG");
  return (loc && *loc) ? loc : "C";
}

} // namespace

// ------------------------------------------------------------------ lifecycle
App::App() = default;

App::~App() {
  LLOG("teardown: begin (exitCode=%d locked=%d finished=%d)", exitCode_, locked_, finished_);
  wipePassword();
  stopWallpaperThread();

  // Order matters: per-output Wayland/EGL resources -> renderer GL/EGL ->
  // remaining Wayland proxies -> wl_display_disconnect.
  for (auto &o : outputs_)
    destroyOutput(o.get());
  outputs_.clear();
  renderer_.shutdown();
  panelHandoff_.restore();

  if (lock_) {
    ext_session_lock_v1_destroy(lock_);
    lock_ = nullptr;
  }
  cursor_.shutdown();
  if (kbd_) {
    wl_keyboard_release(kbd_);
    kbd_ = nullptr;
  }
  if (ptr_) {
    wl_pointer_release(ptr_);
    ptr_ = nullptr;
  }
#ifdef HAVE_FRACTIONAL_SCALE
  if (fracScaleMgr_) {
    wp_fractional_scale_manager_v1_destroy(fracScaleMgr_);
    fracScaleMgr_ = nullptr;
  }
  if (viewporter_) {
    wp_viewporter_destroy(viewporter_);
    viewporter_ = nullptr;
  }
#endif
  if (lockMgr_) {
    ext_session_lock_manager_v1_destroy(lockMgr_);
    lockMgr_ = nullptr;
  }
  if (layerShell_) {
    if (zwlr_layer_shell_v1_get_version(layerShell_) >= 3)
      zwlr_layer_shell_v1_destroy(layerShell_);
    else
      wl_proxy_destroy(reinterpret_cast<wl_proxy *>(layerShell_));
    layerShell_ = nullptr;
  }
  if (screencopyMgr_) {
    zwlr_screencopy_manager_v1_destroy(screencopyMgr_);
    screencopyMgr_ = nullptr;
  }
  if (shm_) {
    wl_shm_destroy(shm_);
    shm_ = nullptr;
  }
  if (seat_) {
    if (wl_seat_get_version(seat_) >= 5)
      wl_seat_release(seat_);
    else
      wl_seat_destroy(seat_);
    seat_ = nullptr;
  }
  if (compositor_) {
    wl_compositor_destroy(compositor_);
    compositor_ = nullptr;
  }
  if (reg_) {
    wl_registry_destroy(reg_);
    reg_ = nullptr;
  }
  if (dpy_) {
    wl_display_flush(dpy_);
    wl_display_disconnect(dpy_);
    dpy_ = nullptr;
  }
  if (inotifyFd_ >= 0) {
    close(inotifyFd_);
    inotifyFd_ = -1;
  }
  if (sigFd_ >= 0) {
    close(sigFd_);
    sigFd_ = -1;
  }
  if (repeatFd_ >= 0) {
    close(repeatFd_);
    repeatFd_ = -1;
  }
  if (composeState_) {
    xkb_compose_state_unref(composeState_);
    composeState_ = nullptr;
  }
  if (composeTable_) {
    xkb_compose_table_unref(composeTable_);
    composeTable_ = nullptr;
  }
  if (xkbState_) {
    xkb_state_unref(xkbState_);
    xkbState_ = nullptr;
  }
  if (keymap_) {
    xkb_keymap_unref(keymap_);
    keymap_ = nullptr;
  }
  if (xkb_) {
    xkb_context_unref(xkb_);
    xkb_ = nullptr;
  }
  LLOG("teardown: done");
}

void App::onGlobal(wl_registry *r, uint32_t name, const char *iface, uint32_t ver) {
  if (!iface)
    return;
  std::string i = iface;
  if (i == wl_compositor_interface.name && !compositor_) {
    compositor_ = static_cast<wl_compositor *>(
        wl_registry_bind(r, name, &wl_compositor_interface, std::min(ver, 5u)));
  } else if (i == wl_shm_interface.name && !shm_) {
    shm_ = static_cast<wl_shm *>(
        wl_registry_bind(r, name, &wl_shm_interface, std::min(ver, 1u)));
  } else if (i == wl_seat_interface.name && !seat_) {
    seatName_ = name;
    seat_ = static_cast<wl_seat *>(
        wl_registry_bind(r, name, &wl_seat_interface, std::min(ver, 5u)));
    wl_seat_add_listener(seat_, &seatL, this);
  } else if (i == ext_session_lock_manager_v1_interface.name && !lockMgr_) {
    lockMgr_ = static_cast<ext_session_lock_manager_v1 *>(
        wl_registry_bind(r, name, &ext_session_lock_manager_v1_interface, 1));
  } else if (i == zwlr_layer_shell_v1_interface.name && !layerShell_) {
    layerShell_ = static_cast<zwlr_layer_shell_v1 *>(
        wl_registry_bind(r, name, &zwlr_layer_shell_v1_interface, std::min(ver, 4u)));
  } else if (i == zwlr_screencopy_manager_v1_interface.name && !screencopyMgr_) {
    // Bind v1 so wl_shm buffer events are guaranteed for one-shot capture.
    screencopyMgr_ = static_cast<zwlr_screencopy_manager_v1 *>(
        wl_registry_bind(r, name, &zwlr_screencopy_manager_v1_interface, 1));
#ifdef HAVE_FRACTIONAL_SCALE
  } else if (i == wp_viewporter_interface.name && !viewporter_) {
    viewporter_ = static_cast<wp_viewporter *>(
        wl_registry_bind(r, name, &wp_viewporter_interface, 1));
  } else if (i == wp_fractional_scale_manager_v1_interface.name && !fracScaleMgr_) {
    fracScaleMgr_ = static_cast<wp_fractional_scale_manager_v1 *>(
        wl_registry_bind(r, name, &wp_fractional_scale_manager_v1_interface, 1));
#endif
#ifdef HAVE_CURSOR_SHAPE
  } else if (i == wp_cursor_shape_manager_v1_interface.name && !cursor_.hasShapeManager()) {
    auto *mgr = static_cast<wp_cursor_shape_manager_v1 *>(
        wl_registry_bind(r, name, &wp_cursor_shape_manager_v1_interface, 1));
    if (mgr)
      cursor_.setShapeManager(mgr, name);
#endif
  } else if (i == wl_output_interface.name) {
    auto o = std::make_unique<Output>();
    o->app = this;
    o->name = name;
    o->wl = static_cast<wl_output *>(
        wl_registry_bind(r, name, &wl_output_interface, std::min(ver, 4u)));
    wl_output_add_listener(o->wl, &outL, o.get());
    Output *raw = o.get();
    outputs_.push_back(std::move(o));
    // Never call wl_display_roundtrip inside a registry listener callback.
    if (handoff_.phase() == LockPhase::PreLockTop) {
      if (!createTopSurface(raw, /*forUnlock=*/false))
        beginSessionLockHandoff("hotplug TOP surface creation failed");
      if (dpy_)
        wl_display_flush(dpy_);
    } else if (handoff_.phase() == LockPhase::PostUnlockPrepare) {
      fallbackUnlockPrepareToDirect("output hotplug during unlock prepare");
    } else if (handoff_.phase() == LockPhase::PostUnlockTop) {
      createTopSurface(raw, /*forUnlock=*/true);
      if (dpy_)
        wl_display_flush(dpy_);
    }
    if (lock_) {
      createLockSurface(raw);
      if (dpy_)
        wl_display_flush(dpy_);
    }
  }
}

void App::onGlobalRemove(uint32_t name) {
  cursor_.clearShapeManagerIfName(name);
  if (seat_ && name == seatName_) {
    onPointerLeave(0);
    disarmRepeat();
    cursor_.detachPointer();
    if (kbd_) {
      wl_keyboard_release(kbd_);
      kbd_ = nullptr;
    }
    if (ptr_) {
      wl_pointer_release(ptr_);
      ptr_ = nullptr;
    }
    if (wl_seat_get_version(seat_) >= 5)
      wl_seat_release(seat_);
    else
      wl_seat_destroy(seat_);
    seat_ = nullptr;
    seatName_ = 0;
    return;
  }
  for (auto it = outputs_.begin(); it != outputs_.end(); ++it) {
    if ((*it)->name == name) {
      if (pointerOutput_ == it->get())
        onPointerLeave(0);
      destroyOutput(it->get());
      outputs_.erase(it);
      if (handoff_.phase() == LockPhase::HandoffToSessionLock)
        maybeCompleteLockHandoff();
      else if (handoff_.phase() == LockPhase::PostUnlockPrepare)
        maybeCompleteUnlockPrepare();
      else if (handoff_.phase() == LockPhase::PostUnlockTop && outputs_.empty())
        finishPostUnlockTop();
      return;
    }
  }
}

void App::destroySurfaceSlot(SurfaceSlot &slot) {
  wl_surface *s = slot.surface;
  if (s && pointerSurface_ == s)
    onPointerLeave(0);
  if (s && focusedKbdSurface_ == s) {
    focusedKbdSurface_ = nullptr;
    disarmRepeat();
    if (scene_)
      scene_->setCtrlHeld(false);
  }
  if (slot.frameCb) {
    wl_callback_destroy(slot.frameCb);
    slot.frameCb = nullptr;
  }
#ifdef HAVE_FRACTIONAL_SCALE
  if (slot.fracScale) {
    wp_fractional_scale_v1_destroy(slot.fracScale);
    slot.fracScale = nullptr;
  }
  if (slot.viewport) {
    wp_viewport_destroy(slot.viewport);
    slot.viewport = nullptr;
  }
#endif
  if (slot.egl != EGL_NO_SURFACE) {
    renderer_.destroySurface(slot.egl);
    slot.egl = EGL_NO_SURFACE;
  }
  if (slot.win) {
    wl_egl_window_destroy(slot.win);
    slot.win = nullptr;
  }
  if (slot.lockSurface) {
    ext_session_lock_surface_v1_destroy(slot.lockSurface);
    slot.lockSurface = nullptr;
  }
  if (slot.layerSurface) {
    zwlr_layer_surface_v1_destroy(slot.layerSurface);
    slot.layerSurface = nullptr;
  }
  if (slot.surface) {
    wl_surface_destroy(slot.surface);
    slot.surface = nullptr;
  }
  slot.w = slot.h = 0;
  slot.configured = false;
  slot.firstFrameCommitted = false;
  slot.wantDraw = false;
}

void App::destroyAllTopSurfaces() {
  for (auto &o : outputs_) {
    if (o)
      destroySurfaceSlot(o->top);
  }
}

void App::destroyAllLockSurfaces() {
  for (auto &o : outputs_) {
    if (o)
      destroySurfaceSlot(o->lock);
  }
}

void App::destroyOutput(Output *o) {
  if (!o)
    return;
  EGLSurface glSurf = (o->lock.egl != EGL_NO_SURFACE) ? o->lock.egl : o->top.egl;
  if (glSurf != EGL_NO_SURFACE && renderer_.makeCurrent(glSurf))
    o->gl.destroy();
  else if (renderer_.makeCurrent(EGL_NO_SURFACE))
    o->gl.destroy();
  destroySurfaceSlot(o->top);
  destroySurfaceSlot(o->lock);
  if (o->wl) {
    if (wl_output_get_version(o->wl) >= 3)
      wl_output_release(o->wl);
    else
      wl_output_destroy(o->wl);
    o->wl = nullptr;
  }
}

void App::createLockSurface(Output *o) {
  if (!o || o->lock.surface || !lock_ || !compositor_ || !o->wl)
    return;
  o->lock.owner = o;
  o->lock.isLock = true;
  o->lock.configured = false;
  o->lock.firstFrameCommitted = false;
  o->lock.wantDraw = false;
  o->lock.surface = wl_compositor_create_surface(compositor_);
  if (!o->lock.surface)
    return;
#ifdef HAVE_FRACTIONAL_SCALE
  if (viewporter_ && fracScaleMgr_) {
    o->lock.viewport = wp_viewporter_get_viewport(viewporter_, o->lock.surface);
    o->lock.fracScale =
        wp_fractional_scale_manager_v1_get_fractional_scale(fracScaleMgr_, o->lock.surface);
    if (o->lock.fracScale)
      wp_fractional_scale_v1_add_listener(o->lock.fracScale, &fracL, o);
  }
#endif
  o->lock.lockSurface = ext_session_lock_v1_get_lock_surface(lock_, o->lock.surface, o->wl);
  if (!o->lock.lockSurface) {
    destroySurfaceSlot(o->lock);
    return;
  }
  ext_session_lock_surface_v1_add_listener(o->lock.lockSurface, &lsL, o);
}

bool App::createTopSurface(Output *o, bool forUnlock) {
  if (!o || o->top.surface || !layerShell_ || !compositor_ || !o->wl)
    return false;
  o->top.owner = o;
  o->top.isLock = false;
  o->top.configured = false;
  o->top.firstFrameCommitted = false;
  o->top.wantDraw = false;
  o->top.surface = wl_compositor_create_surface(compositor_);
  if (!o->top.surface)
    return false;
#ifdef HAVE_FRACTIONAL_SCALE
  if (viewporter_ && fracScaleMgr_) {
    o->top.viewport = wp_viewporter_get_viewport(viewporter_, o->top.surface);
    o->top.fracScale =
        wp_fractional_scale_manager_v1_get_fractional_scale(fracScaleMgr_, o->top.surface);
    if (o->top.fracScale)
      wp_fractional_scale_v1_add_listener(o->top.fracScale, &fracL, o);
  }
#endif
  o->top.layerSurface = zwlr_layer_shell_v1_get_layer_surface(
      layerShell_, o->top.surface, o->wl, ZWLR_LAYER_SHELL_V1_LAYER_TOP,
      "logical-lock-transition");
  if (!o->top.layerSurface) {
    destroySurfaceSlot(o->top);
    return false;
  }
  zwlr_layer_surface_v1_add_listener(o->top.layerSurface, &layerL, o);
  zwlr_layer_surface_v1_set_anchor(
      o->top.layerSurface, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP |
                               ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
                               ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
                               ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
  zwlr_layer_surface_v1_set_size(o->top.layerSurface, 0, 0);
  zwlr_layer_surface_v1_set_exclusive_zone(o->top.layerSurface, -1);
  zwlr_layer_surface_v1_set_keyboard_interactivity(
      o->top.layerSurface, forUnlock ? ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE
                                     : ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE);
  if (forUnlock) {
    wl_region *empty = wl_compositor_create_region(compositor_);
    if (empty) {
      wl_surface_set_input_region(o->top.surface, empty);
      wl_region_destroy(empty);
    }
  }
  wl_surface_commit(o->top.surface);
  return true;
}

bool App::applySlotGeometry(Output *o, SurfaceSlot &slot) {
  if (!o || !slot.surface || slot.w <= 0 || slot.h <= 0)
    return false;
  int bufW = std::max(1, int(std::lround(double(slot.w) * double(o->scale))));
  int bufH = std::max(1, int(std::lround(double(slot.h) * double(o->scale))));
#ifdef HAVE_FRACTIONAL_SCALE
  if (slot.viewport && o->hasFracScale) {
    wl_surface_set_buffer_scale(slot.surface, 1);
    wp_viewport_set_destination(slot.viewport, slot.w, slot.h);
  } else {
    wl_surface_set_buffer_scale(slot.surface, std::max(1, o->intScale));
  }
#else
  wl_surface_set_buffer_scale(slot.surface, std::max(1, o->intScale));
#endif
  if (!slot.win) {
    slot.win = wl_egl_window_create(slot.surface, bufW, bufH);
    if (!slot.win) {
      LLOG("wl_egl_window_create failed for output %u (%s)", o->name,
           slot.isLock ? "lock" : "top");
      slot.configured = false;
      return false;
    }
    slot.egl = renderer_.createSurface(slot.win);
    if (slot.egl == EGL_NO_SURFACE) {
      LLOG("eglCreateWindowSurface failed for output %u (%s)", o->name,
           slot.isLock ? "lock" : "top");
      wl_egl_window_destroy(slot.win);
      slot.win = nullptr;
      slot.configured = false;
      return false;
    }
  } else {
    wl_egl_window_resize(slot.win, bufW, bufH, 0, 0);
  }
  slot.configured = true;
  return true;
}

void App::onOutputScale(Output *o, int32_t scale) {
  if (!o)
    return;
  o->intScale = std::clamp(scale, 1, 4);
  if (!o->hasFracScale) {
    o->scale = float(o->intScale);
    if (o->lock.configured && applySlotGeometry(o, o->lock))
      requestDrawSlot(o, o->lock);
    if (o->top.configured && applySlotGeometry(o, o->top))
      requestDrawSlot(o, o->top);
  }
}

void App::onOutputName(Output *o, const char *name) {
  if (o && name)
    o->connectorName = name;
}

void App::onPreferredScale(Output *o, uint32_t scale120) {
  if (!o || scale120 == 0)
    return;
  o->hasFracScale = true;
  float nextScale = std::clamp(float(scale120) / 120.f, 0.5f, 4.0f);
  if (std::fabs(nextScale - o->scale) < 0.002f)
    return;
  o->scale = nextScale;
  if (o->lock.configured && applySlotGeometry(o, o->lock))
    requestDrawSlot(o, o->lock);
  if (o->top.configured && applySlotGeometry(o, o->top))
    requestDrawSlot(o, o->top);
}

void App::onLocked() {
  locked_ = true;
  LLOG("session is locked (compositor confirmed)");
}

void App::onFinished() {
  LLOG("ext_session_lock_v1.finished received (locked=%d authVerified=%d phase=%d)", locked_,
       authVerified_, int(handoff_.phase()));
  finished_ = true;
  if (!authVerified_) {
    LLOG("session lock terminated without verified authentication");
    exitCode_ = 1;
    running_ = false;
  } else if (handoff_.phase() != LockPhase::PostUnlockTop) {
    running_ = false;
  }
}

void App::onConfigure(Output *o, uint32_t serial, uint32_t w, uint32_t h) {
  if (!o || !o->lock.lockSurface)
    return;
  ext_session_lock_surface_v1_ack_configure(o->lock.lockSurface, serial);
  if (w == 0 || h == 0) {
    o->lock.configured = false;
    return;
  }
  o->lock.w = int(std::min<uint32_t>(w, 16384u));
  o->lock.h = int(std::min<uint32_t>(h, 16384u));
  LLOG("configure output %u: %dx%d scale %.2f", o->name, o->lock.w, o->lock.h, o->scale);
  if (applySlotGeometry(o, o->lock))
    requestDrawSlot(o, o->lock);
}

void App::onLayerConfigure(Output *o, uint32_t serial, uint32_t w, uint32_t h) {
  if (!o || !o->top.layerSurface)
    return;
  zwlr_layer_surface_v1_ack_configure(o->top.layerSurface, serial);
  if (w == 0 || h == 0) {
    o->top.configured = false;
    if (handoff_.phase() == LockPhase::PreLockTop)
      beginSessionLockHandoff("invalid zero TOP configure");
    else if (handoff_.phase() == LockPhase::PostUnlockPrepare)
      fallbackUnlockPrepareToDirect("invalid zero unlock TOP configure");
    return;
  }
  o->top.w = int(std::min<uint32_t>(w, 16384u));
  o->top.h = int(std::min<uint32_t>(h, 16384u));
  LLOG("layer configure output %u: %dx%d scale %.2f", o->name, o->top.w, o->top.h, o->scale);
  if (!applySlotGeometry(o, o->top)) {
    if (handoff_.phase() == LockPhase::PreLockTop)
      beginSessionLockHandoff("TOP EGL surface init failed");
    else if (handoff_.phase() == LockPhase::PostUnlockPrepare)
      fallbackUnlockPrepareToDirect("unlock TOP EGL surface init failed");
    return;
  }
  requestDrawSlot(o, o->top);
}

void App::onLayerClosed(Output *o) {
  if (!o)
    return;
  LLOG("layer surface closed on output %u (phase=%d)", o->name, int(handoff_.phase()));
  destroySurfaceSlot(o->top);
  if (handoff_.phase() == LockPhase::PreLockTop) {
    beginSessionLockHandoff("TOP layer surface closed by compositor");
  } else if (handoff_.phase() == LockPhase::PostUnlockPrepare) {
    fallbackUnlockPrepareToDirect("unlock TOP layer surface closed");
  } else if (handoff_.phase() == LockPhase::PostUnlockTop) {
    bool anyTop = false;
    for (const auto &out : outputs_) {
      if (out && out->top.surface) {
        anyTop = true;
        break;
      }
    }
    if (!anyTop)
      finishPostUnlockTop();
  }
}

// ------------------------------------------------------------------ signals & inotify
void App::setupSignals() {
  signal(SIGPIPE, SIG_IGN);
  sigset_t mask;
  sigemptyset(&mask);
  sigaddset(&mask, SIGTERM);
  sigaddset(&mask, SIGINT);
  if (sigprocmask(SIG_BLOCK, &mask, nullptr) == 0)
    sigFd_ = signalfd(-1, &mask, SFD_CLOEXEC | SFD_NONBLOCK);
}

void App::syncNotifWatch() {
  if (inotifyFd_ < 0)
    return;
  if (wdNotif_ >= 0) {
    inotify_rm_watch(inotifyFd_, wdNotif_);
    wdNotif_ = -1;
  }
  notifWatchDir_.clear();
  notifWatchFile_.clear();
  if (!cfg_.showNotifications)
    return;
  std::string path =
      notifSource_.path().empty() ? defaultNotificationStatePath() : notifSource_.path();
  if (path.empty())
    return;
  fs::path fp(path);
  std::string dir = fp.parent_path().string();
  std::string file = fp.filename().string();
  if (dir.empty() || file.empty())
    return;
  std::error_code ec;
  if (!fs::is_directory(dir, ec))
    return;
  notifWatchDir_ = dir;
  notifWatchFile_ = file;
  constexpr uint32_t kMask = IN_CLOSE_WRITE | IN_MOVED_TO | IN_CREATE | IN_DELETE;
  wdNotif_ = inotify_add_watch(inotifyFd_, dir.c_str(), kMask);
}

void App::setupInotify() {
  inotifyFd_ = inotify_init1(IN_CLOEXEC | IN_NONBLOCK);
  if (inotifyFd_ < 0)
    return;
  constexpr uint32_t kMask = IN_CLOSE_WRITE | IN_MOVED_TO | IN_CREATE | IN_DELETE;
  std::string cfgDir = configHome() + "/logical";
  std::string stDir = stateHome() + "/logical";
  std::error_code ec;
  if (fs::is_directory(cfgDir, ec))
    wdConfig_ = inotify_add_watch(inotifyFd_, cfgDir.c_str(), kMask);
  if (fs::is_directory(stDir, ec))
    wdState_ = inotify_add_watch(inotifyFd_, stDir.c_str(), kMask);
  syncNotifWatch();
}

void App::handleInotify() {
  if (inotifyFd_ < 0)
    return;
  char buf[4096] __attribute__((aligned(alignof(inotify_event))));
  bool cfgChanged = false, palChanged = false, notifChanged = false;
  while (true) {
    ssize_t n = read(inotifyFd_, buf, sizeof buf);
    if (n <= 0)
      break;
    size_t off = 0;
    while (off + sizeof(inotify_event) <= size_t(n)) {
      const auto *ev = reinterpret_cast<const inotify_event *>(buf + off);
      if (ev->len > 0 && off + sizeof(inotify_event) + ev->len <= size_t(n)) {
        std::string name(ev->name, strnlen(ev->name, ev->len));
        if (ev->wd == wdConfig_ &&
            (name == "lock.json" || name == "system.json" || name == "wallpaper.json"))
          cfgChanged = true;
        if (ev->wd == wdState_ && name == "colors.json")
          palChanged = true;
        if (wdNotif_ >= 0 && ev->wd == wdNotif_ && name == notifWatchFile_)
          notifChanged = true;
      }
      off += sizeof(inotify_event) + ev->len;
    }
  }
  if (cfgChanged) {
    std::string oldWall = cfg_.wallpaperPath;
    if (loadConfigSafe(cfg_)) {
      scene_->applyConfig(cfg_);
      notifSource_.setPath(cfg_.notificationStateFile);
      notifStamp_.clear();
      syncNotifWatch();
      refreshBattery(true);
      refreshNotifications(true);
      if (cfg_.wallpaperPath != oldWall)
        startWallpaperDecode();
      LLOG("live reload: config updated");
      wakeAll();
    } else {
      LLOG("live reload: lock.json invalid, keeping previous config");
    }
  }
  if (notifChanged && !cfgChanged)
    refreshNotifications(true);
  if (palChanged) {
    if (loadPaletteSafe(pal_)) {
      LLOG("live reload: palette updated");
      wakeAll();
    } else {
      LLOG("live reload: colors.json invalid, keeping previous palette");
    }
  }
}

// ------------------------------------------------------------------ wallpaper
void App::stopWallpaperThread() {
  if (wallThread_.joinable())
    wallThread_.join();
  if (wallFd_ >= 0) {
    close(wallFd_);
    wallFd_ = -1;
  }
  wallDecodePending_ = false;
}

void App::harvestWallpaper() {
  if (wallFd_ >= 0) {
    uint64_t n = 0;
    while (read(wallFd_, &n, sizeof n) > 0) {
    }
  }
  stopWallpaperThread();
  std::vector<uint8_t> px;
  int w = 0, h = 0;
  {
    std::lock_guard<std::mutex> g(wallMu_);
    px = std::move(wallPixels_);
    w = wallW_;
    h = wallH_;
    wallW_ = wallH_ = 0;
  }
  if (w > 0 && h > 0)
    renderer_.setWallpaper(std::move(px), w, h);
  else
    renderer_.setWallpaper({}, 0, 0);
}

void App::waitForWallpaperPreload() {
  if (!wallDecodePending_ || wallFd_ < 0)
    return;
  pollfd p{wallFd_, POLLIN, 0};
  int rc = 0;
  do {
    rc = poll(&p, 1, 150);
  } while (rc < 0 && errno == EINTR);
  if (rc <= 0) {
    LLOG("wallpaper preload exceeded 150ms; continuing asynchronously");
    return;
  }
  harvestWallpaper();
}

void App::collectWindowGeometries() {
  auto byMonitor = collectHyprlandWindows(kHyprIpcTimeoutMs);
  if (byMonitor.empty()) {
    for (auto &o : outputs_) {
      if (o)
        renderer_.setOutputWindows(o->gl, {});
    }
    LLOG("hypr-ipc: no window geometries collected (using desktop crossfade fallback)");
    return;
  }
  size_t matchedOutputs = 0;
  size_t totalWindows = 0;
  for (auto &o : outputs_) {
    if (!o)
      continue;
    auto it = !o->connectorName.empty() ? byMonitor.find(o->connectorName) : byMonitor.end();
    if (it == byMonitor.end() && outputs_.size() == 1 && byMonitor.size() == 1 &&
        o->connectorName.empty()) {
      it = byMonitor.begin();
    }
    if (it != byMonitor.end() && !it->second.empty()) {
      totalWindows += it->second.size();
      ++matchedOutputs;
      std::vector<WindowSlice> copy = it->second;
      renderer_.setOutputWindows(o->gl, std::move(copy));
    } else {
      renderer_.setOutputWindows(o->gl, {});
    }
  }
  LLOG("hypr-ipc: collected %zu window(s) across %zu/%zu output(s)", totalWindows,
       matchedOutputs, outputs_.size());
}

void App::captureDesktops() {
  std::vector<std::pair<uint32_t, wl_output *>> targets;
  targets.reserve(outputs_.size());
  for (auto &o : outputs_) {
    if (o && o->wl)
      targets.emplace_back(o->name, o->wl);
  }
  auto frames = captureDesktopOutputs(dpy_, shm_, screencopyMgr_, targets);
  for (auto &fr : frames) {
    for (auto &o : outputs_) {
      if (o && o->name == fr.outputName) {
        renderer_.setDesktopCapture(o->gl, std::move(fr.rgba), fr.width, fr.height);
        break;
      }
    }
  }
}

void App::startWallpaperDecode() {
  stopWallpaperThread();
  {
    std::lock_guard<std::mutex> g(wallMu_);
    wallPixels_.clear();
    wallW_ = wallH_ = 0;
  }
  if (cfg_.wallpaperPath.empty()) {
    renderer_.setWallpaper({}, 0, 0);
    return;
  }
  std::error_code ec;
  if (!fs::is_regular_file(cfg_.wallpaperPath, ec)) {
    LLOG("wallpaper missing or unreadable: %s (using tonal gradient)", cfg_.wallpaperPath.c_str());
    renderer_.setWallpaper({}, 0, 0);
    return;
  }
  // Prime GdkPixbuf loader list on main thread before spawning worker thread.
  if (GSList *fmts = gdk_pixbuf_get_formats())
    g_slist_free(fmts);
  wallFd_ = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
  if (wallFd_ < 0)
    return;
  wallDecodePending_ = true;
  std::string path = cfg_.wallpaperPath;
  const int notifyFd = wallFd_;
  wallThread_ = std::thread([this, path, notifyFd] {
    constexpr int kMaxSrcDim = 16384;
    constexpr int kMaxDim = 3840;
    int fw = 0, fh = 0;
    GError *err = nullptr;
    GdkPixbuf *pb = nullptr;
    if (gdk_pixbuf_get_file_info(path.c_str(), &fw, &fh) && fw > 0 && fh > 0 &&
        fw <= kMaxSrcDim && fh <= kMaxSrcDim) {
      if (fw > kMaxDim || fh > kMaxDim)
        pb = gdk_pixbuf_new_from_file_at_scale(path.c_str(), kMaxDim, kMaxDim, TRUE, &err);
      else
        pb = gdk_pixbuf_new_from_file(path.c_str(), &err);
    }
    std::vector<uint8_t> decoded;
    int dw = 0, dh = 0;
    if (!pb) {
      LLOG("wallpaper decode failed: %s (%s)", path.c_str(), err ? err->message : "unreadable");
    } else {
      int w = gdk_pixbuf_get_width(pb), h = gdk_pixbuf_get_height(pb);
      int ch = gdk_pixbuf_get_n_channels(pb), rs = gdk_pixbuf_get_rowstride(pb);
      const guchar *px = gdk_pixbuf_get_pixels(pb);
      if (w > 0 && h > 0 && ch >= 1 && px && rs >= w * ch) {
        decoded.resize(size_t(w) * size_t(h) * 4);
        for (int y = 0; y < h; ++y) {
          for (int x = 0; x < w; ++x) {
            const guchar *s = px + size_t(y) * rs + size_t(x) * ch;
            uint8_t *d = &decoded[(size_t(y) * w + x) * 4];
            if (ch == 1 || ch == 2) {
              d[0] = d[1] = d[2] = s[0];
            } else {
              d[0] = s[0];
              d[1] = s[1];
              d[2] = s[2];
            }
            d[3] = 255;
          }
        }
        dw = w;
        dh = h;
      }
      g_object_unref(pb);
    }
    if (err)
      g_error_free(err);
    {
      std::lock_guard<std::mutex> g(wallMu_);
      wallPixels_ = std::move(decoded);
      wallW_ = dw;
      wallH_ = dh;
    }
    uint64_t one = 1;
    if (write(notifyFd, &one, sizeof one) < 0) {
    }
  });
}

// ------------------------------------------------------------------ input & cursor
void App::onSeatCaps(wl_seat *seat, uint32_t caps) {
  if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !kbd_) {
    kbd_ = wl_seat_get_keyboard(seat);
    wl_keyboard_add_listener(kbd_, &kbL, this);
  } else if (!(caps & WL_SEAT_CAPABILITY_KEYBOARD) && kbd_) {
    disarmRepeat();
    wl_keyboard_release(kbd_);
    kbd_ = nullptr;
  }
  if ((caps & WL_SEAT_CAPABILITY_POINTER) && !ptr_) {
    ptr_ = wl_seat_get_pointer(seat);
    wl_pointer_add_listener(ptr_, &ptrL, this);
    cursor_.setDisplayObjects(compositor_, shm_);
    cursor_.attachPointer(ptr_);
  } else if (!(caps & WL_SEAT_CAPABILITY_POINTER) && ptr_) {
    onPointerLeave(0);
    cursor_.detachPointer();
    wl_pointer_release(ptr_);
    ptr_ = nullptr;
  }
}

void App::hideCursor() {
  cursor_.hide(pointerEnterSerial_);
  cursorHideAt_ = -1.0;
}

void App::updatePointer(DockHit hit, bool fromMotion) {
  DockButton db = dockButtonFor(hit);
  for (int i = 0; i < int(DockButton::Count); ++i)
    scene_->setHover(DockButton(i), DockButton(i) == db);

  const float outScale = pointerOutput_ ? pointerOutput_->scale : 1.f;
  // Stay hidden on lock until the pointer genuinely moves.
  if (!fromMotion && !pointerMoved_) {
    hideCursor();
  } else if (hit == DockHit::Password) {
    cursor_.apply(pointerEnterSerial_, CursorRole::Text, outScale);
    cursorHideAt_ = -1.0;
  } else if (hit != DockHit::None) {
    cursor_.apply(pointerEnterSerial_, CursorRole::Pointer, outScale);
    cursorHideAt_ = -1.0;
  } else if (fromMotion) {
    cursor_.apply(pointerEnterSerial_, CursorRole::Default, outScale);
    cursorHideAt_ = nowSeconds() + 2.0;
  } else {
    hideCursor();
  }

  if (hit != hovered_ || pressed_ != DockHit::None) {
    hovered_ = hit;
    wakeAll();
  }
}

void App::onPointerEnter(uint32_t serial, wl_surface *surf, double sx, double sy) {
  pointerEnterSerial_ = serial;
  pointerOutput_ = nullptr;
  pointerSurface_ = nullptr;
  for (auto &o : outputs_) {
    if (o->lock.surface == surf || o->top.surface == surf) {
      pointerOutput_ = o.get();
      pointerSurface_ = surf;
      break;
    }
  }
  pointerX_ = sx;
  pointerY_ = sy;
  if (pointerOutput_ && !authVerified_) {
    DockHit h = pointerOutput_->layout.hit(float(sx * pointerOutput_->scale),
                                           float(sy * pointerOutput_->scale));
    updatePointer(h, false);
  } else {
    hideCursor();
  }
}

void App::onPointerLeave(uint32_t serial) {
  (void)serial;
  pointerEnterSerial_ = 0;
  pointerOutput_ = nullptr;
  pointerSurface_ = nullptr;
  pressed_ = DockHit::None;
  hovered_ = DockHit::None;
  cursor_.resetTracking();
  cursorHideAt_ = -1.0;
  if (scene_)
    scene_->resetPointers();
  wakeAll();
}

void App::onPointerMotion(uint32_t time, double sx, double sy) {
  (void)time;
  pointerX_ = sx;
  pointerY_ = sy;
  pointerMoved_ = true;
  if (authVerified_ || !pointerOutput_ || !scene_ || scene_->unlocking())
    return;
  DockHit h = pointerOutput_->layout.hit(float(sx * pointerOutput_->scale),
                                         float(sy * pointerOutput_->scale));
  updatePointer(h, true);
}

void App::triggerPowerAction(const char *action, bool authenticated) {
  if (!action ||
      !canExecutePowerAction(action, cfg_.requirePasswordToPower, cfg_.showPower, authenticated)) {
    LLOG("power action '%s' denied by policy (requirePw=%d showPower=%d auth=%d)",
         action ? action : "null", cfg_.requirePasswordToPower ? 1 : 0, cfg_.showPower ? 1 : 0,
         authenticated ? 1 : 0);
    return;
  }
  double now = nowSeconds();
  if (now - lastPowerActionAt_ < 1.5)
    return;
  lastPowerActionAt_ = now;
  LLOG("power action: %s", action);
  executePowerAction(action);
}

void App::onPointerButton(uint32_t serial, uint32_t time, uint32_t button, uint32_t state) {
  (void)serial;
  (void)time;
  if (authVerified_ || button != 0x110 || !pointerOutput_ || !scene_ || scene_->unlocking())
    return;
  float px = float(pointerX_ * pointerOutput_->scale);
  float py = float(pointerY_ * pointerOutput_->scale);
  DockHit h = pointerOutput_->layout.hit(px, py);
  double now = nowSeconds();

  if (state == WL_POINTER_BUTTON_STATE_PRESSED) {
    pressed_ = h;
    DockButton db = dockButtonFor(h);
    for (int i = 0; i < int(DockButton::Count); ++i)
      scene_->setPressed(DockButton(i), DockButton(i) == db);
    if (db != DockButton::Count) {
      if (const Box *bb = buttonBoxFor(pointerOutput_->layout, h); bb && bb->valid()) {
        float nx = (px - bb->cx()) / std::max(bb->w * 0.5f, 1.f);
        float ny = (py - bb->cy()) / std::max(bb->h * 0.5f, 1.f);
        scene_->startRipple(db, nx, ny);
      }
    }
    scene_->touch(now);
    wakeAll();
  } else if (state == WL_POINTER_BUTTON_STATE_RELEASED) {
    DockHit was = pressed_;
    pressed_ = DockHit::None;
    for (int i = 0; i < int(DockButton::Count); ++i) {
      scene_->setPressed(DockButton(i), false);
      scene_->endRipple(DockButton(i));
    }
    updatePointer(h, false);
    if (was == DockHit::None || was != h) {
      wakeAll();
      return;
    }
    if (was == DockHit::Confirm) {
      if (!pw_.empty())
        submitPassword();
      else
        scene_->touch(now);
    } else if (was == DockHit::Password) {
      scene_->touch(now);
    } else if (was == DockHit::Sleep) {
      if (cfg_.showPower)
        triggerPowerAction("suspend", false);
    } else if (was == DockHit::Poweroff) {
      if (!cfg_.showPower) {
        wakeAll();
        return;
      }
      if (!cfg_.requirePasswordToPower)
        triggerPowerAction("poweroff", false);
      else
        scene_->toggleTargetAction(TargetAction::Poweroff, now);
    } else if (was == DockHit::Reboot) {
      if (!cfg_.showPower) {
        wakeAll();
        return;
      }
      if (!cfg_.requirePasswordToPower)
        triggerPowerAction("reboot", false);
      else
        scene_->toggleTargetAction(TargetAction::Reboot, now);
    }
    wakeAll();
  }
}

void App::onKeymap(uint32_t fmt, int fd, uint32_t size) {
  if (fd < 0)
    return;
  if (fmt != WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1 || size == 0 || size > 16u * 1024u * 1024u) {
    close(fd);
    return;
  }
  void *map = mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0);
  close(fd);
  if (map == MAP_FAILED)
    return;
  if (!xkb_)
    xkb_ = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
  if (!xkb_) {
    munmap(map, size);
    return;
  }
  const char *raw = static_cast<const char *>(map);
  size_t len = (raw[size - 1] == '\0') ? size - 1 : size;
  xkb_keymap *km = xkb_keymap_new_from_buffer(xkb_, raw, len, XKB_KEYMAP_FORMAT_TEXT_V1,
                                              XKB_KEYMAP_COMPILE_NO_FLAGS);
  munmap(map, size);
  if (!km)
    return;
  if (xkbState_)
    xkb_state_unref(xkbState_);
  if (keymap_)
    xkb_keymap_unref(keymap_);
  keymap_ = km;
  xkbState_ = xkb_state_new(keymap_);

  if (!composeTable_) {
    composeTable_ =
        xkb_compose_table_new_from_locale(xkb_, composeLocale(), XKB_COMPOSE_COMPILE_NO_FLAGS);
    if (composeTable_)
      composeState_ = xkb_compose_state_new(composeTable_, XKB_COMPOSE_STATE_NO_FLAGS);
  } else if (composeState_) {
    xkb_compose_state_reset(composeState_);
  }
  refreshXkbState();
}

void App::refreshXkbState() {
  if (!keymap_ || !xkbState_)
    return;
  xkb_layout_index_t g = xkb_state_serialize_layout(xkbState_, XKB_STATE_LAYOUT_EFFECTIVE);
  if (const char *name = xkb_keymap_layout_get_name(keymap_, g))
    layoutCode_ = loadAndResolveXkbCode(name, xkbBaseMap_);
  capsLock_ =
      xkb_state_mod_name_is_active(xkbState_, XKB_MOD_NAME_CAPS, XKB_STATE_MODS_LOCKED) > 0;
  bool ctrl =
      xkb_state_mod_name_is_active(xkbState_, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) > 0;
  if (scene_) {
    scene_->setLayoutCode(layoutCode_);
    scene_->setCtrlHeld(ctrl);
  }
}

void App::onModifiers(uint32_t dep, uint32_t lat, uint32_t lock, uint32_t grp) {
  if (!xkbState_)
    return;
  std::string prevCode = layoutCode_;
  bool prevCaps = capsLock_;
  xkb_state_update_mask(xkbState_, dep, lat, lock, 0, 0, grp);
  refreshXkbState();
  if (prevCode != layoutCode_ || prevCaps != capsLock_)
    wakeAll();
}

void App::onRepeatInfo(int32_t rate, int32_t delay) {
  repeatRate_ = std::max(0, rate);
  repeatDelay_ = std::max(0, delay);
}

void App::onKeyboardEnter(wl_surface *surf, wl_array *) {
  focusedKbdSurface_ = surf;
  refreshXkbState();
}

void App::onKeyboardLeave(wl_surface *surf) {
  if (focusedKbdSurface_ && surf && focusedKbdSurface_ != surf)
    return;
  focusedKbdSurface_ = nullptr;
  disarmRepeat();
  if (scene_)
    scene_->setCtrlHeld(false);
}

void App::armRepeat(uint32_t code) {
  if (repeatFd_ < 0 || repeatRate_ <= 0)
    return;
  repeatCode_ = code;
  itimerspec its{};
  long iv = 1000000000L / std::max(1, repeatRate_);
  its.it_interval.tv_sec = iv / 1000000000L;
  its.it_interval.tv_nsec = iv % 1000000000L;
  its.it_value.tv_sec = repeatDelay_ / 1000;
  its.it_value.tv_nsec = (repeatDelay_ % 1000) * 1000000L;
  timerfd_settime(repeatFd_, 0, &its, nullptr);
}

void App::disarmRepeat() {
  repeatCode_ = 0;
  if (repeatFd_ >= 0) {
    itimerspec its{};
    timerfd_settime(repeatFd_, 0, &its, nullptr);
  }
}

void App::onKey(uint32_t key, uint32_t state) {
  if (authVerified_ || !xkbState_ || !keymap_ || !scene_ || scene_->unlocking())
    return;
  uint32_t code = key + 8;
  if (state == WL_KEYBOARD_KEY_STATE_RELEASED) {
    if (code == repeatCode_)
      disarmRepeat();
    return;
  }
  if (state != WL_KEYBOARD_KEY_STATE_PRESSED)
    return;
  hideCursor();
  handleKeySym(code, false);
  if (xkb_keymap_key_repeats(keymap_, code))
    armRepeat(code);
}

void App::wipePassword() { pw_.wipe(); }

void App::submitPassword() {
  if (authVerified_ || pw_.empty() || pam_.busy() || !scene_ || scene_->unlocking())
    return;
  bool ctrl = xkbState_ &&
              xkb_state_mod_name_is_active(xkbState_, XKB_MOD_NAME_CTRL,
                                           XKB_STATE_MODS_EFFECTIVE) > 0;
  alsoInhibitIdle_ = ctrl;
  pendingAction_ = scene_->targetAction();
  cancelPendingAuth_ = false;
  if (pam_.submit(pw_.data(), pw_.size())) {
    wipePassword();
    scene_->submit(nowSeconds());
  }
}

void App::handleKeySym(uint32_t code, bool repeat) {
  if (!xkbState_ || !scene_)
    return;
  double now = nowSeconds();
  xkb_keysym_t sym = xkb_state_key_get_one_sym(xkbState_, code);
  bool ctrl =
      xkb_state_mod_name_is_active(xkbState_, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) > 0;
  bool alt =
      xkb_state_mod_name_is_active(xkbState_, XKB_MOD_NAME_ALT, XKB_STATE_MODS_EFFECTIVE) > 0;
  bool logo =
      xkb_state_mod_name_is_active(xkbState_, XKB_MOD_NAME_LOGO, XKB_STATE_MODS_EFFECTIVE) > 0;
  scene_->setCtrlHeld(ctrl);
  scene_->wake(now);

  switch (sym) {
  case XKB_KEY_Return:
  case XKB_KEY_KP_Enter:
    if (composeState_)
      xkb_compose_state_reset(composeState_);
    if (!repeat)
      submitPassword();
    break;
  case XKB_KEY_BackSpace:
    if (composeState_)
      xkb_compose_state_reset(composeState_);
    if (pw_.popUtf8())
      scene_->backspace(now);
    break;
  case XKB_KEY_Escape:
    if (composeState_)
      xkb_compose_state_reset(composeState_);
    wipePassword();
    if (pam_.busy())
      cancelPendingAuth_ = true;
    scene_->resetContext(now);
    break;
  default: {
    if (ctrl && (sym == XKB_KEY_u || sym == XKB_KEY_U)) {
      wipePassword();
      scene_->collapse(now);
      break;
    }
    if (ctrl || alt || logo)
      break;

    char buf[64] = {};
    int n = 0;
    if (composeState_) {
      xkb_compose_state_feed(composeState_, sym);
      xkb_compose_status cst = xkb_compose_state_get_status(composeState_);
      if (cst == XKB_COMPOSE_COMPOSING) {
        explicit_bzero(buf, sizeof buf);
        break;
      }
      if (cst == XKB_COMPOSE_CANCELLED) {
        xkb_compose_state_reset(composeState_);
        explicit_bzero(buf, sizeof buf);
        break;
      }
      if (cst == XKB_COMPOSE_COMPOSED) {
        n = xkb_compose_state_get_utf8(composeState_, buf, sizeof buf - 1);
        xkb_compose_state_reset(composeState_);
      } else {
        n = xkb_state_key_get_utf8(xkbState_, code, buf, sizeof buf - 1);
      }
    } else {
      n = xkb_state_key_get_utf8(xkbState_, code, buf, sizeof buf - 1);
    }

    if (n > 0) {
      bool printable = true;
      for (int i = 0; i < n; ++i) {
        unsigned char uc = static_cast<unsigned char>(buf[i]);
        if (uc < 0x20u || uc == 0x7Fu) {
          printable = false;
          break;
        }
      }
      if (printable && pw_.appendUtf8(buf, size_t(n)))
        scene_->typed(now);
    }
    explicit_bzero(buf, sizeof buf);
    break;
  }
  }
  wakeAll();
}

// ------------------------------------------------------------------ battery & notifications
bool App::refreshBattery(bool force) {
  double now = nowSeconds();
  if (!force && lastBatteryCheck_ >= 0.0 && now - lastBatteryCheck_ < 30.0)
    return false;
  lastBatteryCheck_ = now;
  const bool prevAvail = batteryAvailable_;
  const bool prevChg = batteryCharging_;
  const bool prevLow = batteryLow_;
  const int prevPct = batteryPercent_;
  batteryAvailable_ = false;
  batteryCharging_ = false;
  batteryLow_ = false;
  batteryPercent_ = 0;

  std::error_code ec;
  if (fs::is_directory("/sys/class/power_supply", ec)) {
    for (const auto &e : fs::directory_iterator("/sys/class/power_supply", ec)) {
      std::string nm = e.path().filename().string();
      if (nm.rfind("BAT", 0) != 0)
        continue;
      std::ifstream cap(e.path() / "capacity"), st(e.path() / "status");
      int pct = -1;
      std::string status;
      if (cap >> pct) {
        st >> status;
        batteryAvailable_ = true;
        batteryPercent_ = std::clamp(pct, 0, 100);
        batteryCharging_ = (status == "Charging");
        batteryLow_ = batteryAvailable_ && !batteryCharging_ &&
                      batteryPercent_ <= cfg_.batteryLowPercent;
        break;
      }
    }
  }
  return prevAvail != batteryAvailable_ || prevChg != batteryCharging_ ||
         prevLow != batteryLow_ || prevPct != batteryPercent_;
}

void App::updateNotificationAges() {
  if (notifications_.empty())
    return;
  int64_t wallMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                       std::chrono::system_clock::now().time_since_epoch())
                       .count();
  if (wallMs / 60000 != notifNowWallMs_ / 60000) {
    for (auto &g : notifications_)
      g.ageLabel = relativeAgeLabel(g.latestMs, wallMs);
    notifNowWallMs_ = wallMs;
  }
}

void App::refreshNotifications(bool force) {
  if (!cfg_.showNotifications) {
    if (!notifications_.empty()) {
      notifications_.clear();
      wakeAll();
    }
    return;
  }
  if (!force)
    return;
  lastNotifCheck_ = nowSeconds();
  int64_t wallMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                       std::chrono::system_clock::now().time_since_epoch())
                       .count();
  std::string path = notifSource_.path().empty() ? defaultNotificationStatePath()
                                                 : notifSource_.path();
  std::error_code ec;
  std::string stamp;
  if (fs::is_regular_file(path, ec)) {
    auto mt = fs::last_write_time(path, ec);
    if (!ec) {
      stamp = std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(
                                 mt.time_since_epoch())
                                 .count()) +
              ':' + std::to_string(fs::file_size(path, ec));
    }
  }
  bool changed = false;
  if (stamp != notifStamp_) {
    notifStamp_ = stamp;
    notifications_ = loadNotificationGroups(path, wallMs, cfg_.notificationMaxAgeSec);
    changed = true;
  }
  notifNowWallMs_ = wallMs;
  if (changed)
    wakeAll();
}

// ------------------------------------------------------------------ rendering
FrameInfo App::makeFrameInfo() {
  FrameInfo fi;
  fi.scene = scene_.get();
  fi.pal = &pal_;
  fi.cfg = &cfg_;
  time_t t = time(nullptr);
  tm lt{};
  localtime_r(&t, &lt);

  char weekday[48] = {}, shortDate[48] = {}, longDate[96] = {};
  strftime(longDate, sizeof longDate, "%A, %d/%m", &lt);
  strftime(weekday, sizeof weekday, "%a,", &lt);
  strftime(shortDate, sizeof shortDate, "%b %d", &lt);

  FormattedClock fc =
      formatLockClock(lt.tm_hour, lt.tm_min, lt.tm_sec, cfg_.hour24, cfg_.secondPrecision);
  fi.clockHourText = fc.hourText;
  fi.clockMinText = fc.minText;
  fi.clockSubText = fc.stackedSubText;
  fi.clockTimeText = fc.timeText;
  fi.dateLongText = longDate;
  fi.dateWeekdayText = weekday;
  fi.dateShortText = shortDate;
  fi.hour = lt.tm_hour;
  fi.minute = lt.tm_min;
  fi.second = lt.tm_sec;

  fi.userText = userText_.empty() ? "user" : userText_;
  fi.layoutCodeText = layoutCode_.empty() ? "en" : layoutCode_;
  fi.capsLock = capsLock_;
  fi.batteryAvailable = batteryAvailable_;
  fi.batteryCharging = batteryCharging_;
  fi.batteryLow = batteryLow_;
  fi.batteryPercent = batteryPercent_;
  fi.fingerprintsConfigured = false;
  fi.passwordEmpty = pw_.empty();
  fi.notifications = notifications_;
  std::string minuteKey = std::to_string(lt.tm_hour) + ":" + std::to_string(lt.tm_min) +
                          (cfg_.hour24 ? ":24" : ":12");
  scene_->setDigitalClockText(fi.clockTimeText, fi.clockHourText, fi.clockMinText, minuteKey);
  lastMinute_ = lt.tm_min;
  lastSecond_ = lt.tm_sec;
  return fi;
}

void App::advanceScene() {
  if (!scene_)
    return;
  scene_->advance(nowSeconds());
  if (scene_->consumeCollapsed())
    wipePassword();
}

void App::requestDrawSlot(Output *o, SurfaceSlot &slot) {
  if (!o || !slot.configured || slot.egl == EGL_NO_SURFACE)
    return;
  if (slot.frameCb) {
    slot.wantDraw = true;
    return;
  }
  drawSlot(o, slot, slot.isLock);
}

void App::wakeAll() {
  if (scene_)
    scene_->wake(nowSeconds());
  for (auto &o : outputs_) {
    if (!o)
      continue;
    if (o->lock.configured)
      requestDrawSlot(o.get(), o->lock);
    if (o->top.configured)
      requestDrawSlot(o.get(), o->top);
  }
}

void App::onSlotFrame(Output *o, SurfaceSlot &slot, wl_callback *cb) {
  wl_callback_destroy(cb);
  if (slot.frameCb == cb)
    slot.frameCb = nullptr;
  if (slot.wantDraw || (scene_ && scene_->active()))
    drawSlot(o, slot, slot.isLock);
}

void App::drawSlot(Output *o, SurfaceSlot &slot, bool isLockSlot) {
  if (!o || !slot.configured || slot.w <= 0 || slot.h <= 0 || !renderer_.makeCurrent(slot.egl))
    return;
  std::string err;
  if (!renderer_.ensureReady(err)) {
    // Fail closed: NEVER call unlock_and_destroy() on render failure.
    LLOG("late GLES failure: %s (exiting fail-closed without unlocking)", err.c_str());
    exitCode_ = 2;
    running_ = false;
    return;
  }
  const int W = std::max(1, int(std::lround(double(slot.w) * double(o->scale))));
  const int H = std::max(1, int(std::lround(double(slot.h) * double(o->scale))));
  if (!sceneStarted_) {
    // Preload/upload wallpaper and prepare blur FBOs before frame 0/timer start.
    renderer_.prepareBackground(o->gl, W, H, o->scale, cfg_.blurEnable);
    sceneStarted_ = true;
    scene_->start(nowSeconds());
  } else if (handoff_.phase() != LockPhase::PostUnlockPrepare) {
    advanceScene();
  }
  slot.wantDraw = false;

  FrameInfo fi = makeFrameInfo();
  renderer_.render(o->gl, W, H, o->scale, fi);
  o->layout = fi.layout;

  if (slot.frameCb) {
    wl_callback_destroy(slot.frameCb);
    slot.frameCb = nullptr;
  }
  const bool needFrameCb =
      scene_->active() || (!isLockSlot && handoff_.phase() == LockPhase::PostUnlockPrepare);
  if (needFrameCb) {
    slot.frameCb = wl_surface_frame(slot.surface);
    if (slot.frameCb)
      wl_callback_add_listener(slot.frameCb, &frameL, &slot);
  }
  renderer_.swap(slot.egl);
  slot.firstFrameCommitted = true;

  if (isLockSlot && handoff_.phase() == LockPhase::HandoffToSessionLock) {
    destroySurfaceSlot(o->top);
    maybeCompleteLockHandoff();
  } else if (!isLockSlot && handoff_.phase() == LockPhase::PostUnlockPrepare) {
    maybeCompleteUnlockPrepare();
  }

  if (scene_->unlockFinished()) {
    if (handoff_.phase() == LockPhase::PostUnlockTop)
      finishPostUnlockTop();
    else if (handoff_.phase() == LockPhase::UnlockingDirect)
      doUnlock();
  }
}

void App::beginSessionLockHandoff(const char *reason) {
  if (lock_)
    return;
  LLOG("handoff: acquiring ext_session_lock_v1 (%s)", reason ? reason : "unknown");
  handoff_.beginSessionLockHandoff(nowSeconds());
  lock_ = ext_session_lock_manager_v1_lock(lockMgr_);
  if (!lock_) {
    LLOG("ext_session_lock_manager_v1_lock failed");
    destroyAllTopSurfaces();
    exitCode_ = 1;
    running_ = false;
    return;
  }
  ext_session_lock_v1_add_listener(lock_, &lockL, this);
  for (auto &o : outputs_)
    createLockSurface(o.get());
  if (dpy_)
    wl_display_flush(dpy_);
  maybeCompleteLockHandoff();
}

void App::maybeCompleteLockHandoff() {
  if (handoff_.phase() != LockPhase::HandoffToSessionLock)
    return;
  for (const auto &o : outputs_) {
    if (o && !o->lock.firstFrameCommitted)
      return;
  }
  destroyAllTopSurfaces();
  handoff_.onAllLockSurfacesCommitted();
  LLOG("handoff: complete (all lock surfaces committed)");
}

void App::beginUnlockFlow() {
  if (!authVerified_)
    return;
  double now = nowSeconds();
  LockPhase next = handoff_.onAuthVerified(now, panelHandoff_.acceptedAny(),
                                           layerShell_ != nullptr, !outputs_.empty(),
                                           lock_ != nullptr);
  if (next == LockPhase::PostUnlockTop) {
    LLOG("unlock: auth verified during PreLockTop; transitioning directly to exit curtain");
    disarmRepeat();
    if (dpy_) {
      for (auto &o : outputs_) {
        if (o && o->top.layerSurface && o->top.surface) {
          zwlr_layer_surface_v1_set_keyboard_interactivity(
              o->top.layerSurface, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
          if (compositor_) {
            wl_region *empty = wl_compositor_create_region(compositor_);
            if (empty) {
              wl_surface_set_input_region(o->top.surface, empty);
              wl_region_destroy(empty);
            }
          }
          wl_surface_commit(o->top.surface);
        }
      }
      wl_display_flush(dpy_);
    }
    panelHandoff_.restoreAsync();
    unlockStartedAt_ = now;
    scene_->wake(now);
    scene_->authResult(true, now);
    wakeAll();
    return;
  }
  if (next == LockPhase::PostUnlockPrepare) {
    LLOG("unlock: preparing TOP curtain before releasing ext_session_lock_v1");
    disarmRepeat();
    bool ok = true;
    for (auto &o : outputs_) {
      if (o && !createTopSurface(o.get(), /*forUnlock=*/true)) {
        ok = false;
        break;
      }
    }
    if (!ok) {
      fallbackUnlockPrepareToDirect("failed to create unlock TOP surface");
      return;
    }
    if (dpy_)
      wl_display_flush(dpy_);
    return;
  }
  unlockStartedAt_ = now;
  scene_->wake(now);
  scene_->authResult(true, now);
  wakeAll();
}

void App::maybeCompleteUnlockPrepare() {
  if (handoff_.phase() != LockPhase::PostUnlockPrepare)
    return;
  if (outputs_.empty()) {
    fallbackUnlockPrepareToDirect("no outputs remaining");
    return;
  }
  for (const auto &o : outputs_) {
    if (o && !o->top.firstFrameCommitted)
      return;
  }
  activatePostUnlockTop();
}

void App::activatePostUnlockTop() {
  if (!authVerified_ || handoff_.phase() != LockPhase::PostUnlockPrepare)
    return;
  LLOG("unlock: TOP curtain ready; releasing session lock and restoring panels in parallel");
  disarmRepeat();
  wipePassword();
  if (lock_) {
    ext_session_lock_v1_unlock_and_destroy(lock_);
    lock_ = nullptr;
  }
  destroyAllLockSurfaces();
  if (dpy_)
    wl_display_flush(dpy_);
  panelHandoff_.restoreAsync();
  handoff_.onPostUnlockTopActivated();
  double now = nowSeconds();
  unlockStartedAt_ = now;
  scene_->wake(now);
  scene_->authResult(true, now);
  wakeAll();
}

void App::fallbackUnlockPrepareToDirect(const char *reason) {
  if (handoff_.phase() != LockPhase::PostUnlockPrepare)
    return;
  LLOG("unlock: falling back to direct session-lock exit (%s)", reason ? reason : "unknown");
  destroyAllTopSurfaces();
  handoff_.fallbackUnlockPrepareToDirect();
  double now = nowSeconds();
  unlockStartedAt_ = now;
  if (scene_) {
    scene_->wake(now);
    scene_->authResult(true, now);
  }
  wakeAll();
}

void App::runPostUnlockActions() {
  panelHandoff_.restore();
  if (pendingAction_ == TargetAction::Poweroff)
    triggerPowerAction("poweroff", true);
  else if (pendingAction_ == TargetAction::Reboot)
    triggerPowerAction("reboot", true);
  if (alsoInhibitIdle_) {
    LLOG("note: Ctrl+Enter idle-inhibit requested (no documented dock IPC adapter)");
    alsoInhibitIdle_ = false;
  }
}

void App::finishPostUnlockTop() {
  if (!authVerified_)
    return;
  LLOG("unlock: exit animation complete; tearing down TOP curtain");
  disarmRepeat();
  wipePassword();
  destroyAllTopSurfaces();
  if (dpy_)
    wl_display_flush(dpy_);
  handoff_.onExitCompleted();
  running_ = false;
  runPostUnlockActions();
}

void App::doUnlock() {
  if (!authVerified_)
    return;
  if (handoff_.phase() == LockPhase::PostUnlockTop) {
    finishPostUnlockTop();
    return;
  }
  if (!lock_)
    return;
  LLOG("unlocking (unlock_and_destroy)");
  disarmRepeat();
  wipePassword();
  ext_session_lock_v1_unlock_and_destroy(lock_);
  lock_ = nullptr;
  if (dpy_)
    wl_display_roundtrip(dpy_);
  handoff_.onExitCompleted();
  running_ = false;
  runPostUnlockActions();
}

int App::nextTimeoutMs() {
  double now = nowSeconds();
  double best = -1.0;
  auto consider = [&](double t) {
    if (t >= 0.0 && (best < 0.0 || t < best))
      best = t;
  };
  consider(handoff_.nextDeadline());
  if (scene_)
    consider(scene_->nextDeadline());
  if (unlockStartedAt_ >= 0.0)
    consider(unlockStartedAt_ + 1.5);
  if (cursorHideAt_ >= 0.0)
    consider(cursorHideAt_);
  if (batteryAvailable_ && lastBatteryCheck_ >= 0.0)
    consider(lastBatteryCheck_ + 30.0);

  timespec rt{};
  if (clock_gettime(CLOCK_REALTIME, &rt) == 0) {
    double frac = double(rt.tv_nsec) * 1e-9;
    if (cfg_.secondPrecision)
      consider(now + (1.0 - frac) + 0.02);
    else
      consider(now + (60.0 - double(rt.tv_sec % 60) - frac) + 0.02);
  } else {
    time_t t = time(nullptr);
    if (cfg_.secondPrecision)
      consider(now + 1.02);
    else
      consider(now + (60.0 - double(t % 60)) + 0.02);
  }

  if (best < 0.0)
    return -1;
  return std::clamp(int(std::ceil((best - now) * 1000.0)), 0, 60000);
}

// ------------------------------------------------------------------ --check self-test
int App::runSelfCheck() {
  bool ok = true;
  bool cfgOk = loadConfigSafe(cfg_);
  bool palOk = loadPaletteSafe(pal_);
  std::printf("[check] config: %s (preset=%s, color=%s, hour24=%d, sec=%d, blur=%s, shapeChars=%d)\n",
              cfgOk ? "ok" : "fallback-defaults",
              cfg_.digital.preset.c_str(), cfg_.digital.colorRole.c_str(),
              cfg_.hour24 ? 1 : 0, cfg_.secondPrecision ? 1 : 0,
              cfg_.blurEnable ? "on" : "off", cfg_.materialShapeChars ? 1 : 0);
  std::printf("[check] palette: %s\n", palOk ? "loaded" : "default-baseline");

  if (!cfg_.wallpaperPath.empty()) {
    int fw = 0, fh = 0;
    std::error_code ec;
    if (fs::is_regular_file(cfg_.wallpaperPath, ec) &&
        gdk_pixbuf_get_file_info(cfg_.wallpaperPath.c_str(), &fw, &fh) && fw > 0 && fh > 0) {
      std::printf("[check] wallpaper: ok (%s, %dx%d)\n", cfg_.wallpaperPath.c_str(), fw, fh);
    } else {
      std::printf("[check] wallpaper: missing/unreadable (%s) -> tonal gradient fallback\n",
                  cfg_.wallpaperPath.c_str());
    }
  } else {
    std::printf("[check] wallpaper: unset -> tonal gradient fallback\n");
  }

  std::string nPath = cfg_.notificationStateFile.empty() ? defaultNotificationStatePath()
                                                         : cfg_.notificationStateFile;
  int64_t wallMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                       std::chrono::system_clock::now().time_since_epoch())
                       .count();
  auto groups = loadNotificationGroups(nPath, wallMs, cfg_.notificationMaxAgeSec);
  std::printf("[check] notifications: %zu group(s) from %s (enabled=%d)\n", groups.size(),
              nPath.c_str(), cfg_.showNotifications ? 1 : 0);

  // Responsive layout & scale metrics check across required aspect ratios + 0x0.
  const struct {
    float w, h, s;
    const char *label;
  } modes[] = {
      {1920, 1080, 1.0f, "16:9 1080p"},    {1920, 1200, 1.0f, "16:10 1200p"},
      {2560, 1440, 1.0f, "16:9 1440p"},    {3440, 1440, 1.0f, "21:9 UWQHD"},
      {5120, 1440, 1.0f, "32:9 DQHD"},     {1080, 1920, 1.0f, "9:16 portrait"},
      {640, 480, 1.0f, "640x480"},         {1920, 1080, 2.0f, "4K@2.0x"},
      {1920, 1080, 1.25f, "1080p@1.25x"},  {0, 0, 1.0f, "0x0"},
  };
  std::printf("[check] metrics table (logical px at scale=1, device px on HiDPI):\n");
  std::printf("  %-14s %6s %11s %11s %7s %8s %9s %10s\n", "mode", "u_log", "dig_horiz",
              "dig_stack", "date", "toolbar", "pw_box", "notif_wxh");
  for (const auto &md : modes) {
    LockMetrics lm;
    lm.W = md.w * md.s;
    lm.H = md.h * md.s;
    lm.scale = md.s;
    lm.userTextW = 70.f * md.s;
    lm.langTextW = 20.f * md.s;
    lm.batteryAvailable = true;
    lm.batteryTextW = 24.f * md.s;
    LockLayout L = makeLockLayout(lm, cfg_, 0.f);
    if (md.w > 0 && md.h > 0) {
      bool inBounds = std::isfinite(L.mainIsland.x) && L.leftIsland.x >= -0.5f &&
                      L.rightIsland.x + L.rightIsland.w <= lm.W + 0.5f &&
                      L.mainIsland.y + L.mainIsland.h <= lm.H + 0.5f;
      if (!inBounds) {
        std::printf("[check] layout FAIL: %s\n", md.label);
        ok = false;
      }
      float uLog = responsiveUnit(md.w, md.h);
      float uDev = uLog * md.s;
      float horizPx = digitalClockPresetById("clean_geometric").basePx *
                      kDigitalClockSizeMultiplier * uDev;
      float stackPx = digitalClockPresetById("stacked_bold").basePx *
                      kDigitalClockSizeMultiplier * uDev;
      float datePx = digitalClockPresetById("stacked_bold").datePx *
                     kDigitalClockSizeMultiplier * uDev;
      float notifW = std::min(lm.W - 32.f * uDev,
                              std::max(260.f * md.s,
                                       std::clamp(0.22f * lm.W, 280.f * uDev, 380.f * uDev)));
      float notifH = 2.f * std::max(20.f * md.s, 24.f * uDev);
      std::printf("  %-14s %6.3f %11.1f %11.1f %7.1f %8.1f %9.1f %5.0fx%-4.0f\n",
                  md.label, uLog, horizPx, stackPx, datePx, L.mainIsland.h, L.passwordBox.w,
                  notifW, notifH);
    }
  }
  std::printf("[check] layouts: %s\n", ok ? "ok" : "FAIL");

  // Verify all 6 curated digital presets (locked to Large) rasterize cleanly across viewports.
  size_t presetCount = 0;
  const ClockPresetSpec *presets = digitalClockPresets(presetCount);
  const struct {
    float w, h;
    const char *label;
  } viewports[] = {
      {1920.f, 1080.f, "16:9"},
      {3440.f, 1440.f, "21:9"},
      {1080.f, 1920.f, "9:16"},
      {640.f, 480.f, "640x480"},
  };
  const char *samples[] = {"09:30", "9:30:45 AM"};
  bool presetsOk = true;
  const float mul = kDigitalClockSizeMultiplier;
  for (size_t i = 0; i < presetCount; ++i) {
    const ClockPresetSpec &pr = presets[i];
    std::string fam =
        resolveFontFamily(pr.preferredFont, pr.fallbackFont, pr.genericFallback);
    for (const auto &vp : viewports) {
      float uVp = responsiveUnit(vp.w, vp.h);
      for (const char *sample : samples) {
        FontSpec df;
        df.family = fam;
        df.px = std::max(16.f, pr.basePx * mul * uVp);
        df.weight = pr.weight;
        df.width = pr.width;
        df.round = pr.roundness;
        df.letterSpacingEm = pr.letterSpacingEm;
        df.variable = true;
        df.tabularDigits = true;
        df.padding = 4;

        float measuredW = 0.f;
        bool nonEmpty = false;
        if (pr.layout == ClockPresetLayout::Stacked) {
          TextBitmap bh = rasterizeText("09", df);
          TextBitmap bm = rasterizeText("30", df);
          nonEmpty = !bh.empty() && !bm.empty();
          measuredW = float(std::max(bh.inkW, bm.inkW));
        } else {
          TextBitmap bt = rasterizeText(sample, df);
          nonEmpty = !bt.empty();
          measuredW = float(bt.inkW);
          if (pr.layout == ClockPresetLayout::EditorialSide) {
            FontSpec wf;
            wf.family = fam;
            wf.px = std::max(10.f, pr.datePx * mul * uVp);
            wf.weight = 600;
            wf.variable = false;
            wf.padding = 3;
            TextBitmap bw = rasterizeText("Tue,", wf);
            nonEmpty = nonEmpty && !bw.empty();
            measuredW += pr.dateGapPx * mul * uVp * 2.f + 1.25f * uVp + float(bw.inkW);
          }
        }
        // Renderer applies the same 0.86*W anti-clipping clamp.
        float maxW = vp.w * 0.86f;
        if (measuredW > maxW && measuredW > 1.f) {
          df.px = std::max(16.0, df.px * double(maxW / measuredW));
          TextBitmap re = rasterizeText(pr.layout == ClockPresetLayout::Stacked ? "09" : sample, df);
          nonEmpty = nonEmpty && !re.empty();
          measuredW = std::min(measuredW, float(re.inkW));
        }
        if (!nonEmpty || measuredW > vp.w) {
          std::printf("[check] preset FAIL: %s (%s @ %s, w=%.1f, empty=%d)\n", pr.id, sample,
                      vp.label, measuredW, nonEmpty ? 0 : 1);
          presetsOk = false;
        }
      }
    }
  }
  std::printf("[check] presets (%zu x 2 formats x 4 viewports): %s\n", presetCount,
              presetsOk ? "ok" : "FAIL");
  if (!presetsOk)
    ok = false;

  bool symFont = hasFontFamily("Material Symbols Rounded");
  std::printf("[check] symbols: %s\n",
              symFont ? "Material Symbols Rounded font found" : "Cairo vector fallbacks active");

  const std::string hyprSock = resolveHyprlandSocketPath();
  if (hyprSock.empty()) {
    std::printf("[check] hypr-ipc: unavailable (using desktop crossfade fallback)\n");
  } else {
    auto wins = collectHyprlandWindows(kHyprIpcTimeoutMs);
    size_t total = 0;
    for (const auto &kv : wins)
      total += kv.second.size();
    std::printf("[check] hypr-ipc: ok (socket=%s, monitors=%zu, windows=%zu)\n",
                hyprSock.c_str(), wins.size(), total);
  }

  std::string svc, pamErr;
  if (pam_.checkAvailable(svc, pamErr)) {
    std::printf("[check] pam: ok (service=%s, user=%s)\n", svc.c_str(), pam_.user().c_str());
  } else {
    std::printf("[check] pam: FAIL (%s)\n", pamErr.c_str());
    ok = false;
  }

  if (const char *wd = std::getenv("WAYLAND_DISPLAY"); wd && *wd) {
    dpy_ = wl_display_connect(nullptr);
    if (!dpy_) {
      std::printf("[check] wayland: FAIL (cannot connect WAYLAND_DISPLAY=%s)\n", wd);
      ok = false;
    } else {
      reg_ = wl_display_get_registry(dpy_);
      wl_registry_add_listener(reg_, &regL, this);
      wl_display_roundtrip(dpy_);
      wl_display_roundtrip(dpy_);
      bool hasFrac = false;
#ifdef HAVE_FRACTIONAL_SCALE
      hasFrac = (viewporter_ != nullptr && fracScaleMgr_ != nullptr);
#endif
      std::printf("[check] wayland: ok (outputs=%zu, compositor=%d, lock=%d, layerShell=%d, seat=%d, frac=%d, cursorShape=%d)\n",
                  outputs_.size(), compositor_ != nullptr, lockMgr_ != nullptr,
                  layerShell_ != nullptr, seat_ != nullptr, hasFrac ? 1 : 0,
                  cursor_.hasShapeManager() ? 1 : 0);
      if (!compositor_ || !lockMgr_)
        ok = false;
      std::string glErr;
      if (renderer_.init(dpy_, glErr)) {
        std::printf("[check] egl/gles3: ok (%s, surfaceless=%d)\n",
                    renderer_.surfacelessReady() ? "shaders compiled"
                                                 : "context ready; shaders deferred until surface",
                    renderer_.surfacelessReady() ? 1 : 0);
      } else {
        std::printf("[check] egl/gles3: FAIL (%s)\n", glErr.c_str());
        ok = false;
      }
    }
  } else {
    std::printf("[check] wayland: skipped (WAYLAND_DISPLAY unset)\n");
  }
  return ok ? 0 : 1;
}

// ------------------------------------------------------------------ main loop
int App::run() {
  bool cfgOk = loadConfigSafe(cfg_);
  applyStartupConfigFailClosed(cfg_, cfgOk);
  if (!cfgOk)
    LLOG("warning: lock.json invalid/unreadable; failing closed "
         "(requirePasswordToPower=true, showNotifications=false)");
  loadPaletteSafe(pal_);
  userText_ = pam_.user().empty() ? (std::getenv("USER") ? std::getenv("USER") : "user")
                                  : pam_.user();
  // Start decoding the wallpaper immediately so it overlaps PAM/Wayland/EGL
  // startup and is ready before the first frame is ever drawn.
  startWallpaperDecode();
  LLOG("startup: config loaded (preset=%s, hour24=%d, sec=%d, wallpaper='%s')",
       cfg_.digital.preset.c_str(), cfg_.hour24 ? 1 : 0, cfg_.secondPrecision ? 1 : 0,
       cfg_.wallpaperPath.c_str());

  // 1. Verify PAM availability BEFORE connecting/locking.
  std::string svc, pamErr;
  if (!pam_.checkAvailable(svc, pamErr)) {
    LLOG("PAM unavailable: %s (not locking)", pamErr.c_str());
    return 1;
  }
  LLOG("startup: PAM service '%s' ok for user '%s'", svc.c_str(), pam_.user().c_str());

  // 2. Connect Wayland and bind required + optional globals.
  dpy_ = wl_display_connect(nullptr);
  if (!dpy_) {
    LLOG("cannot connect to Wayland display (WAYLAND_DISPLAY=%s)",
         getenv("WAYLAND_DISPLAY") ? getenv("WAYLAND_DISPLAY") : "unset");
    return 1;
  }
  reg_ = wl_display_get_registry(dpy_);
  if (!reg_) {
    LLOG("wl_display_get_registry failed");
    return 1;
  }
  wl_registry_add_listener(reg_, &regL, this);
  wl_display_roundtrip(dpy_);
  wl_display_roundtrip(dpy_);
  LLOG("startup: connected; %zu output(s), compositor=%d seat=%d lockMgr=%d", outputs_.size(),
       compositor_ != nullptr, seat_ != nullptr, lockMgr_ != nullptr);
  if (!compositor_ || !lockMgr_) {
    LLOG("compositor lacks %s", !compositor_ ? "wl_compositor" : "ext-session-lock-v1");
    return 1;
  }

  // 3. EGL/GLES3 + shader validation MUST succeed BEFORE locking.
  std::string err;
  if (!renderer_.init(dpy_, err)) {
    LLOG("EGL/GLES3 initialization failed: %s (not locking)", err.c_str());
    return 2;
  }
  if (outputs_.empty() && !renderer_.surfacelessReady()) {
    LLOG("no outputs and surfaceless GLES validation unavailable (not locking)");
    return 1;
  }

  // 4. Auxiliary subsystems (non-fatal on failure).
  scene_ = std::make_unique<Scene>(cfg_);
  xkbBaseMap_ = loadXkbBaseLstFile();
  notifSource_.setPath(cfg_.notificationStateFile);
  setupSignals();
  setupInotify();
  repeatFd_ = timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC | TFD_NONBLOCK);
  cursor_.setDisplayObjects(compositor_, shm_);
  refreshBattery(true);
  refreshNotifications(true);
  refreshXkbState();
  // Ensure wallpaper pixels are decoded before frame 0 so the dark fallback
  // gradient never flashes while waiting for image loading.
  waitForWallpaperPreload();
  // Collect visible Hyprland window geometry and grab one live-desktop frame per
  // output while panels are still visible (no 220ms sequential pre-wait!).
  collectWindowGeometries();
  captureDesktops();
  // Send async SetExternalHidden(true) with a short <=30ms acceptance probe.
  const bool panelsAccepted =
      panelHandoff_.hideAsync(dpy_, wallFd_, [this]() { harvestWallpaper(); });

  // 5. All critical checks succeeded — enter parallel TOP pre-lock curtain or
  // fast-path directly into ext_session_lock_v1.
  const LockPhase startPhase =
      handoff_.enter(nowSeconds(), panelsAccepted, layerShell_ != nullptr, !outputs_.empty());
  if (startPhase == LockPhase::PreLockTop) {
    LLOG("startup: starting parallel TOP pre-lock curtain (panels accepted)");
    bool topOk = true;
    for (auto &o : outputs_) {
      if (o && !createTopSurface(o.get(), /*forUnlock=*/false)) {
        topOk = false;
        break;
      }
    }
    if (!topOk) {
      destroyAllTopSurfaces();
      beginSessionLockHandoff("failed to create pre-lock TOP surface");
    } else {
      wl_display_flush(dpy_);
    }
  } else {
    LLOG("startup: fast-path ext_session_lock_v1 (panelsAccepted=%d layerShell=%d outputs=%zu)",
         panelsAccepted ? 1 : 0, layerShell_ != nullptr ? 1 : 0, outputs_.size());
    lock_ = ext_session_lock_manager_v1_lock(lockMgr_);
    if (!lock_) {
      LLOG("ext_session_lock_manager_v1_lock failed");
      return 1;
    }
    ext_session_lock_v1_add_listener(lock_, &lockL, this);
    for (auto &o : outputs_)
      createLockSurface(o.get());
    wl_display_flush(dpy_);
  }

  const char *why = "running_ cleared";
  while (running_) {
    bool prepared = false;
    while (!prepared) {
      if (wl_display_prepare_read(dpy_) == 0) {
        prepared = true;
        break;
      }
      if (wl_display_dispatch_pending(dpy_) < 0) {
        why = "wl_display_dispatch_pending failed";
        running_ = false;
        break;
      }
    }
    if (!prepared)
      break;
    if (wl_display_flush(dpy_) < 0 && errno != EAGAIN) {
      wl_display_cancel_read(dpy_);
      why = "wl_display_flush failed";
      break;
    }

    pollfd fds[6]{};
    nfds_t nfds = 0;
    const nfds_t idxWl = nfds++;
    fds[idxWl] = {wl_display_get_fd(dpy_), POLLIN, 0};
    const nfds_t idxPam = nfds++;
    fds[idxPam] = {pam_.eventFd(), POLLIN, 0};
    int idxRep = -1, idxSig = -1, idxIno = -1, idxWall = -1;
    if (repeatFd_ >= 0) {
      idxRep = int(nfds++);
      fds[idxRep] = {repeatFd_, POLLIN, 0};
    }
    if (sigFd_ >= 0) {
      idxSig = int(nfds++);
      fds[idxSig] = {sigFd_, POLLIN, 0};
    }
    if (inotifyFd_ >= 0) {
      idxIno = int(nfds++);
      fds[idxIno] = {inotifyFd_, POLLIN, 0};
    }
    if (wallFd_ >= 0) {
      idxWall = int(nfds++);
      fds[idxWall] = {wallFd_, POLLIN, 0};
    }

    int r = poll(fds, nfds, nextTimeoutMs());
    if (r < 0 && errno != EINTR) {
      wl_display_cancel_read(dpy_);
      why = "poll() failed";
      break;
    }
    if (r > 0 && (fds[idxWl].revents & POLLIN)) {
      if (wl_display_read_events(dpy_) < 0) {
        why = "wl_display_read_events failed";
        break;
      }
    } else {
      wl_display_cancel_read(dpy_);
    }
    if (r > 0 && (fds[idxWl].revents & (POLLERR | POLLHUP))) {
      why = "Wayland socket error/hangup";
      break;
    }
    if (wl_display_dispatch_pending(dpy_) < 0) {
      why = "wl_display_dispatch_pending failed";
      break;
    }
    if (!running_)
      break;

    if (idxSig >= 0 && r > 0 && (fds[idxSig].revents & POLLIN)) {
      signalfd_siginfo si{};
      if (read(sigFd_, &si, sizeof si) == sizeof si) {
        LLOG("received signal %u, shutting down without unlocking", si.ssi_signo);
        wipePassword();
        exitCode_ = 128 + int(si.ssi_signo);
        running_ = false;
        why = "signal";
        break;
      }
    }
    if (r > 0 && (fds[idxPam].revents & POLLIN)) {
      bool ok = false;
      if (pam_.poll(ok)) {
        LLOG("authentication %s", ok ? "succeeded" : "failed");
        if (cancelPendingAuth_) {
          cancelPendingAuth_ = false;
          pendingAction_ = TargetAction::Unlock;
          wipePassword();
          scene_->cancelVerifying(nowSeconds());
          wakeAll();
        } else if (ok) {
          authVerified_ = true;
          wipePassword();
          beginUnlockFlow();
        } else {
          scene_->wake(nowSeconds());
          scene_->authResult(false, nowSeconds());
          pendingAction_ = TargetAction::Unlock;
          wipePassword();
          wakeAll();
        }
      }
    }
    if (idxRep >= 0 && r > 0 && (fds[idxRep].revents & POLLIN)) {
      uint64_t n = 0;
      if (read(repeatFd_, &n, sizeof n) > 0 && !authVerified_ && repeatCode_ && xkbState_ &&
          scene_ && !scene_->unlocking())
        handleKeySym(repeatCode_, true);
    }
    if (idxIno >= 0 && r > 0 && (fds[idxIno].revents & POLLIN))
      handleInotify();
    if (idxWall >= 0 && r > 0 && (fds[idxWall].revents & POLLIN)) {
      harvestWallpaper();
      wakeAll();
    }

    double now = nowSeconds();
    if (handoff_.shouldBeginSessionLockHandoff(now))
      beginSessionLockHandoff("220ms parallel handoff deadline");
    if (handoff_.shouldForceCompleteLockHandoff(now)) {
      LLOG("handoff: safety deadline reached; forcing TOP curtain teardown");
      destroyAllTopSurfaces();
      handoff_.onAllLockSurfacesCommitted();
    }
    if (handoff_.shouldFallbackUnlockPrepare(now))
      fallbackUnlockPrepareToDirect("unlock TOP configure timeout");
    if (cursorHideAt_ >= 0.0 && now >= cursorHideAt_)
      hideCursor();
    if (batteryAvailable_ && refreshBattery(false))
      wakeAll();
    if (scene_->nextDeadline() >= 0.0 && scene_->nextDeadline() <= now)
      wakeAll();
    if (unlockStartedAt_ >= 0.0 && now > unlockStartedAt_ + 1.5) {
      if (handoff_.phase() == LockPhase::PostUnlockTop)
        finishPostUnlockTop();
      else
        doUnlock();
    }

    time_t t = time(nullptr);
    tm lt{};
    localtime_r(&t, &lt);
    if ((lastMinute_ >= 0 && lt.tm_min != lastMinute_) ||
        (cfg_.secondPrecision && lastSecond_ >= 0 && lt.tm_sec != lastSecond_)) {
      updateNotificationAges();
      wakeAll();
    }
  }
  LLOG("event loop ended: %s (exitCode=%d)", why, exitCode_);
  return exitCode_;
}

} // namespace llock
