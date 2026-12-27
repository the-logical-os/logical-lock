#include "app.h"

#include <gdk-pixbuf/gdk-pixbuf.h>
#include <poll.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <sys/timerfd.h>
#include <time.h>
#include <unistd.h>
#include <xkbcommon/xkbcommon-keysyms.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>

#include "ext-session-lock-v1-client-protocol.h"

namespace llock {

double nowSeconds() {
  timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return double(ts.tv_sec) + double(ts.tv_nsec) * 1e-9;
}

// ------------------------------------------------------------------ listeners
namespace {
App *A(void *d) { return static_cast<App *>(d); }
struct OutCtx {
  App *app;
  Output *out;
};

void regGlobal(void *d, wl_registry *r, uint32_t n, const char *i, uint32_t v) {
  A(d)->onGlobal(r, n, i, v);
}
void regRemove(void *d, wl_registry *, uint32_t n) { A(d)->onGlobalRemove(n); }
const wl_registry_listener regL{regGlobal, regRemove};

void lockLocked(void *d, ext_session_lock_v1 *) { A(d)->onLocked(); }
void lockFinished(void *d, ext_session_lock_v1 *) { A(d)->onFinished(); }
const ext_session_lock_v1_listener lockL{lockLocked, lockFinished};

void lsConfigure(void *d, ext_session_lock_surface_v1 *, uint32_t serial, uint32_t w,
                 uint32_t h) {
  auto *o = static_cast<Output *>(d);
  o->app->onConfigure(o, serial, w, h);
}
const ext_session_lock_surface_v1_listener lsL{lsConfigure};

void frameDone(void *d, wl_callback *cb, uint32_t) {
  auto *o = static_cast<Output *>(d);
  o->app->onFrame(o, cb);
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
void outName(void *, wl_output *, const char *) {}
void outDesc(void *, wl_output *, const char *) {}
const wl_output_listener outL{outGeometry, outMode, outDone, outScale, outName, outDesc};

void seatCaps(void *d, wl_seat *s, uint32_t c) { A(d)->onSeatCaps(s, c); }
void seatName(void *, wl_seat *, const char *) {}
const wl_seat_listener seatL{seatCaps, seatName};

void kbKeymap(void *d, wl_keyboard *, uint32_t f, int fd, uint32_t sz) {
  A(d)->onKeymap(f, fd, sz);
}
void kbEnter(void *, wl_keyboard *, uint32_t, wl_surface *, wl_array *) {}
void kbLeave(void *d, wl_keyboard *, uint32_t, wl_surface *) { A(d)->onKeyboardLeave(); }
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

void ptrEnter(void *d, wl_pointer *, uint32_t serial, wl_surface *surf,
              wl_fixed_t sx, wl_fixed_t sy) {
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
// libwayland aborts if any listener slot up to the bound object version is NULL,
// so every wl_pointer event (including later protocol versions) must be populated.
void ptrFrame(void *, wl_pointer *) {}
void ptrAxisSource(void *, wl_pointer *, uint32_t) {}
void ptrAxisStop(void *, wl_pointer *, uint32_t, uint32_t) {}
void ptrAxisDiscrete(void *, wl_pointer *, uint32_t, int32_t) {}
void ptrAxisValue120(void *, wl_pointer *, uint32_t, int32_t) {}
void ptrAxisRelativeDirection(void *, wl_pointer *, uint32_t, uint32_t) {}
void ptrWarp(void *, wl_pointer *, wl_fixed_t, wl_fixed_t) {}
const wl_pointer_listener ptrL{
    ptrEnter, ptrLeave,     ptrMotion,          ptrButton,
    ptrAxis,  ptrFrame,     ptrAxisSource,      ptrAxisStop,
    ptrAxisDiscrete, ptrAxisValue120, ptrAxisRelativeDirection, ptrWarp};
} // namespace

// ------------------------------------------------------------------ lifecycle
App::App() = default;

#define LLOG(...)                                                                                  \
  do {                                                                                             \
    std::fprintf(stderr, "logical-lock: " __VA_ARGS__);                                            \
    std::fputc('\n', stderr);                                                                      \
  } while (0)

App::~App() {
  LLOG("teardown: begin (exitCode=%d locked=%d finished=%d)", exitCode_, locked_, finished_);
  wipePassword();
  if (wallThread_.joinable())
    wallThread_.join();
  // Order matters: EGL surfaces -> wl_egl_window -> lock surfaces -> EGL display ->
  // remaining wl proxies -> wl_display. Terminating EGL after wl_display_disconnect()
  // crashes inside libwayland-client.
  for (auto &o : outputs_)
    destroyOutput(o.get());
  outputs_.clear();
  LLOG("teardown: outputs destroyed");
  renderer_.shutdown();
  if (lock_) { // still set only if never unlocked (e.g. `finished`)
    ext_session_lock_v1_destroy(lock_);
    lock_ = nullptr;
  }
  if (kbd_)
    wl_keyboard_release(kbd_);
  if (ptr_)
    wl_pointer_release(ptr_);
  if (cursorSurface_)
    wl_surface_destroy(cursorSurface_);
  if (cursorTheme_)
    wl_cursor_theme_destroy(cursorTheme_);
  if (lockMgr_)
    ext_session_lock_manager_v1_destroy(lockMgr_);
  if (reg_)
    wl_registry_destroy(reg_);
  if (dpy_)
    wl_display_flush(dpy_);
  if (repeatFd_ >= 0)
    close(repeatFd_);
  if (wallFd_ >= 0)
    close(wallFd_);
  if (xkbState_)
    xkb_state_unref(xkbState_);
  if (keymap_)
    xkb_keymap_unref(keymap_);
  if (xkb_)
    xkb_context_unref(xkb_);
  if (dpy_) {
    wl_display_disconnect(dpy_);
    dpy_ = nullptr;
  }
  LLOG("teardown: done");
}

void App::onGlobal(wl_registry *r, uint32_t name, const char *iface, uint32_t ver) {
  std::string i = iface;
  if (i == wl_compositor_interface.name) {
    compositor_ = static_cast<wl_compositor *>(
        wl_registry_bind(r, name, &wl_compositor_interface, std::min(ver, 5u)));
  } else if (i == wl_shm_interface.name && !shm_) {
    shm_ = static_cast<wl_shm *>(
        wl_registry_bind(r, name, &wl_shm_interface, std::min(ver, 1u)));
  } else if (i == wl_seat_interface.name && !seat_) {
    seat_ = static_cast<wl_seat *>(
        wl_registry_bind(r, name, &wl_seat_interface, std::min(ver, 5u)));
    wl_seat_add_listener(seat_, &seatL, this);
  } else if (i == ext_session_lock_manager_v1_interface.name) {
    lockMgr_ = static_cast<ext_session_lock_manager_v1 *>(
        wl_registry_bind(r, name, &ext_session_lock_manager_v1_interface, 1));
  } else if (i == wl_output_interface.name) {
    auto o = std::make_unique<Output>();
    o->app = this;
    o->name = name;
    o->wl = static_cast<wl_output *>(
        wl_registry_bind(r, name, &wl_output_interface, std::min(ver, 4u)));
    wl_output_add_listener(o->wl, &outL, o.get());
    Output *raw = o.get();
    outputs_.push_back(std::move(o));
    if (lock_) { // hot-plugged while locked
      wl_display_roundtrip(dpy_);
      createLockSurface(raw);
    }
  }
}

void App::onGlobalRemove(uint32_t name) {
  for (auto it = outputs_.begin(); it != outputs_.end(); ++it)
    if ((*it)->name == name) {
      destroyOutput(it->get());
      outputs_.erase(it);
      return;
    }
}

void App::destroyOutput(Output *o) {
  if (o->frameCb) {
    wl_callback_destroy(o->frameCb);
    o->frameCb = nullptr;
  }
  if (o->egl != EGL_NO_SURFACE) {
    if (renderer_.makeCurrent(o->egl))
      o->gl.destroy();
    renderer_.destroySurface(o->egl);
    o->egl = EGL_NO_SURFACE;
  }
  if (o->win) {
    wl_egl_window_destroy(o->win);
    o->win = nullptr;
  }
  if (o->lockSurface) {
    ext_session_lock_surface_v1_destroy(o->lockSurface);
    o->lockSurface = nullptr;
  }
  if (o->surface) {
    wl_surface_destroy(o->surface);
    o->surface = nullptr;
  }
  if (o->wl) {
    if (wl_output_get_version(o->wl) >= 3)
      wl_output_release(o->wl);
    else
      wl_output_destroy(o->wl);
    o->wl = nullptr;
  }
}

void App::createLockSurface(Output *o) {
  if (o->surface || !lock_)
    return;
  o->surface = wl_compositor_create_surface(compositor_);
  o->lockSurface = ext_session_lock_v1_get_lock_surface(lock_, o->surface, o->wl);
  ext_session_lock_surface_v1_add_listener(o->lockSurface, &lsL, o);
}

void App::onOutputScale(Output *o, int32_t scale) {
  o->scale = std::max(1, scale);
  if (o->configured && o->win) {
    wl_surface_set_buffer_scale(o->surface, o->scale);
    wl_egl_window_resize(o->win, o->w * o->scale, o->h * o->scale, 0, 0);
    requestDraw(o);
  }
}

void App::onLocked() {
  locked_ = true;
  LLOG("session is locked (compositor confirmed)");
}

void App::onFinished() {
  LLOG("ext_session_lock_v1.finished received (locked=%d)", locked_);
  finished_ = true;
  running_ = false;
  if (!locked_) {
    std::fprintf(stderr, "logical-lock: the compositor refused the lock "
                         "(another screen locker is already running?)\n");
    exitCode_ = 1;
  }
}

void App::onConfigure(Output *o, uint32_t serial, uint32_t w, uint32_t h) {
  ext_session_lock_surface_v1_ack_configure(o->lockSurface, serial);
  o->w = int(w);
  o->h = int(h);
  LLOG("configure output %u: %ux%u scale %d", o->name, w, h, o->scale);
  wl_surface_set_buffer_scale(o->surface, o->scale);
  if (!o->win) {
    o->win = wl_egl_window_create(o->surface, o->w * o->scale, o->h * o->scale);
    o->egl = renderer_.createSurface(o->win);
    if (o->egl == EGL_NO_SURFACE) {
      std::fprintf(stderr, "logical-lock: eglCreateWindowSurface failed\n");
      return;
    }
  } else {
    wl_egl_window_resize(o->win, o->w * o->scale, o->h * o->scale, 0, 0);
  }
  o->configured = true;
  requestDraw(o);
}

// ------------------------------------------------------------------ wallpaper
void App::startWallpaperDecode() {
  if (cfg_.wallpaperPath.empty())
    return;
  wallFd_ = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
  std::string path = cfg_.wallpaperPath;
  wallThread_ = std::thread([this, path] {
    constexpr int kMaxDim = 3840;
    int fw = 0, fh = 0;
    GError *err = nullptr;
    GdkPixbuf *pb = nullptr;
    if (gdk_pixbuf_get_file_info(path.c_str(), &fw, &fh) && fw > 0 && fh > 0) {
      if (fw > kMaxDim || fh > kMaxDim)
        pb = gdk_pixbuf_new_from_file_at_scale(path.c_str(), kMaxDim, kMaxDim, TRUE, &err);
      else
        pb = gdk_pixbuf_new_from_file(path.c_str(), &err);
    }
    if (!pb)
      std::fprintf(stderr, "logical-lock: wallpaper decode failed: %s (%s)\n", path.c_str(),
                   err ? err->message : "unreadable");
    if (pb) {
      int w = gdk_pixbuf_get_width(pb), h = gdk_pixbuf_get_height(pb);
      int ch = gdk_pixbuf_get_n_channels(pb), rs = gdk_pixbuf_get_rowstride(pb);
      const guchar *px = gdk_pixbuf_get_pixels(pb);
      wallPixels_.resize(size_t(w) * h * 4);
      for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
          const guchar *s = px + size_t(y) * rs + size_t(x) * ch;
          uint8_t *d = &wallPixels_[(size_t(y) * w + x) * 4];
          d[0] = s[0];
          d[1] = s[1];
          d[2] = s[2];
          d[3] = 255;
        }
      wallW_ = w;
      wallH_ = h;
      g_object_unref(pb);
    }
    if (err)
      g_error_free(err);
    uint64_t one = 1;
    if (write(wallFd_, &one, sizeof one) < 0) {
    }
  });
}

// ------------------------------------------------------------------ input
void App::onSeatCaps(wl_seat *seat, uint32_t caps) {
  if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !kbd_) {
    kbd_ = wl_seat_get_keyboard(seat);
    wl_keyboard_add_listener(kbd_, &kbL, this);
  } else if (!(caps & WL_SEAT_CAPABILITY_KEYBOARD) && kbd_) {
    wl_keyboard_release(kbd_);
    kbd_ = nullptr;
  }
  if ((caps & WL_SEAT_CAPABILITY_POINTER) && !ptr_) {
    ptr_ = wl_seat_get_pointer(seat);
    wl_pointer_add_listener(ptr_, &ptrL, this);
  } else if (!(caps & WL_SEAT_CAPABILITY_POINTER) && ptr_) {
    wl_pointer_release(ptr_);
    ptr_ = nullptr;
    onPointerLeave(0);
  }
}

// ------------------------------------------------------------------ pointer
static DockButton dockButtonFor(DockHit h) {
  switch (h) {
  case DockHit::Submit:
    return DockButton::Submit;
  case DockHit::Sleep:
    return DockButton::Sleep;
  case DockHit::Reboot:
    return DockButton::Reboot;
  case DockHit::Poweroff:
    return DockButton::Poweroff;
  default:
    return DockButton::Count;
  }
}

void App::updateCursor(DockHit hit) {
  if (!cursorSurface_ || !pointerSerial_)
    return;
  wl_cursor *cur = cursorDefault_;
  if (hit == DockHit::Password)
    cur = cursorText_ ? cursorText_ : cursorDefault_;
  else if (hit != DockHit::None)
    cur = cursorPointer_ ? cursorPointer_ : cursorDefault_;
  if (!cur || cur->image_count < 1)
    return;
  wl_cursor_image *img = cur->images[0];
  wl_buffer *buf = wl_cursor_image_get_buffer(img);
  if (!buf)
    return;
  wl_surface_attach(cursorSurface_, buf, 0, 0);
  wl_surface_damage_buffer(cursorSurface_, 0, 0, img->width, img->height);
  if (wl_surface_get_version(cursorSurface_) >= 5)
    wl_surface_offset(cursorSurface_, -int(img->hotspot_x), -int(img->hotspot_y));
  wl_surface_commit(cursorSurface_);
}

void App::updatePointer(DockHit hit) {
  DockButton db = dockButtonFor(hit);
  for (int i = 0; i < int(DockButton::Count); ++i)
    scene_->setHover(DockButton(i), DockButton(i) == db);
  if (hit == hovered_ && pressed_ == DockHit::None)
    return;
  hovered_ = hit;
  updateCursor(hit);
  wakeAll();
}

void App::onPointerEnter(uint32_t serial, wl_surface *surf, double sx, double sy) {
  pointerSerial_ = serial;
  pointerOutput_ = nullptr;
  for (auto &o : outputs_)
    if (o->surface == surf) {
      pointerOutput_ = o.get();
      break;
    }
  pointerX_ = sx;
  pointerY_ = sy;
  if (pointerOutput_) {
    updatePointer(pointerOutput_->layout.hit(sx * pointerOutput_->scale,
                                             sy * pointerOutput_->scale));
  }
}

void App::onPointerLeave(uint32_t serial) {
  (void)serial;
  pointerOutput_ = nullptr;
  pressed_ = DockHit::None;
  scene_->resetPointers();
  hovered_ = DockHit::None;
  if (cursorSurface_) {
    wl_surface_attach(cursorSurface_, nullptr, 0, 0);
    wl_surface_commit(cursorSurface_);
  }
  wakeAll();
}

void App::onPointerMotion(uint32_t time, double sx, double sy) {
  (void)time;
  pointerX_ = sx;
  pointerY_ = sy;
  if (!pointerOutput_ || scene_->unlocking())
    return;
  DockHit h = pointerOutput_->layout.hit(sx * pointerOutput_->scale,
                                         sy * pointerOutput_->scale);
  updatePointer(h);
}

void App::triggerPowerAction(DockHit hit) {
  const char *action = nullptr;
  if (hit == DockHit::Sleep)
    action = "suspend";
  else if (hit == DockHit::Reboot)
    action = "reboot";
  else if (hit == DockHit::Poweroff)
    action = "poweroff";
  if (!action)
    return;
  LLOG("power action: systemctl %s", action);
  pid_t pid = fork();
  if (pid == 0) {
    execlp("systemctl", "systemctl", action, (char *)nullptr);
    _exit(127);
  }
}

void App::onPointerButton(uint32_t serial, uint32_t time, uint32_t button,
                          uint32_t state) {
  (void)time;
  pointerSerial_ = serial;
  if (button != 0x110 || !pointerOutput_ || scene_->unlocking()) // BTN_LEFT
    return;
  DockHit h = pointerOutput_->layout.hit(pointerX_ * pointerOutput_->scale,
                                         pointerY_ * pointerOutput_->scale);
  if (state == WL_POINTER_BUTTON_STATE_PRESSED) {
    pressed_ = h;
    DockButton db = dockButtonFor(h);
    for (int i = 0; i < int(DockButton::Count); ++i)
      scene_->setPressed(DockButton(i), DockButton(i) == db);
    scene_->touch(nowSeconds());
    wakeAll();
  } else if (state == WL_POINTER_BUTTON_STATE_RELEASED) {
    DockHit was = pressed_;
    pressed_ = DockHit::None;
    for (int i = 0; i < int(DockButton::Count); ++i)
      scene_->setPressed(DockButton(i), false);
    updatePointer(h);
    updateCursor(h);
    if (was == DockHit::None || was != h) {
      wakeAll();
      return;
    }
    if (was == DockHit::Submit || was == DockHit::Password) {
      if (pwLen_ == 0)
        scene_->wake(nowSeconds());
      else
        submitPassword();
      wakeAll();
    } else {
      triggerPowerAction(was);
    }
  }
}

// ------------------------------------------------------------------ notifications
void App::refreshNotifications() {
  if (!cfg_.showNotifications)
    return;
  double now = nowSeconds();
  if (lastNotifCheck_ >= 0 && now - lastNotifCheck_ < 1.0)
    return;
  lastNotifCheck_ = now;
  int64_t wallMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                       std::chrono::system_clock::now().time_since_epoch())
                       .count();
  bool changed = false;
  std::error_code ec;
  std::string stamp;
  if (std::filesystem::is_regular_file(notifPath_, ec)) {
    auto mt = std::filesystem::last_write_time(notifPath_, ec);
    if (!ec)
      stamp = std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(
                                 mt.time_since_epoch())
                                 .count()) +
              ':' + std::to_string(std::filesystem::file_size(notifPath_, ec));
  }
  if (stamp != notifStamp_) {
    notifStamp_ = stamp;
    notifications_ = loadNotificationGroups(notifPath_, wallMs,
                                            cfg_.notificationMaxAgeSec);
    changed = true;
  }
  // Relative age labels ("Now" -> "2m") age even when the file is unchanged.
  if (!notifications_.empty() && wallMs / 60000 != notifNowWallMs_ / 60000) {
    for (auto &g : notifications_)
      g.ageLabel = relativeAgeLabel(g.latestMs, wallMs);
    changed = true;
  }
  notifNowWallMs_ = wallMs;
  if (changed)
    wakeAll();
}

void App::onKeymap(uint32_t fmt, int fd, uint32_t size) {
  if (fmt != WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1) {
    close(fd);
    return;
  }
  void *map = mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0);
  close(fd);
  if (map == MAP_FAILED)
    return;
  if (!xkb_)
    xkb_ = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
  xkb_keymap *km = xkb_keymap_new_from_string(xkb_, static_cast<const char *>(map),
                                              XKB_KEYMAP_FORMAT_TEXT_V1,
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
  refreshStatus();
}

void App::onModifiers(uint32_t dep, uint32_t lat, uint32_t lock, uint32_t grp) {
  if (!xkbState_)
    return;
  xkb_state_update_mask(xkbState_, dep, lat, lock, 0, 0, grp);
  std::string before = statusText_;
  refreshStatus();
  if (before != statusText_)
    wakeAll();
}

void App::onRepeatInfo(int32_t rate, int32_t delay) {
  repeatRate_ = rate;
  repeatDelay_ = delay;
}

void App::onKeyboardLeave() { disarmRepeat(); }

void App::armRepeat(uint32_t code) {
  if (repeatFd_ < 0 || repeatRate_ <= 0)
    return;
  repeatCode_ = code;
  itimerspec its{};
  long iv = 1000000000L / repeatRate_;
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
  if (!xkbState_ || scene_->unlocking())
    return;
  uint32_t code = key + 8;
  if (state == WL_KEYBOARD_KEY_STATE_RELEASED) {
    if (code == repeatCode_)
      disarmRepeat();
    xkb_state_update_key(xkbState_, code, XKB_KEY_UP);
    return;
  }
  xkb_state_update_key(xkbState_, code, XKB_KEY_DOWN);
  handleKeySym(code, false);
  if (xkb_keymap_key_repeats(keymap_, code))
    armRepeat(code);
}

void App::appendUtf8(const char *s, int n) {
  if (pwLen_ + size_t(n) >= sizeof pw_ - 1)
    return;
  memcpy(pw_ + pwLen_, s, size_t(n));
  pwLen_ += size_t(n);
  scene_->typed(nowSeconds());
}

void App::popUtf8() {
  if (pwLen_ == 0)
    return;
  do {
    --pwLen_;
  } while (pwLen_ > 0 && (static_cast<unsigned char>(pw_[pwLen_]) & 0xC0) == 0x80);
  explicit_bzero(pw_ + pwLen_, sizeof pw_ - pwLen_);
  scene_->backspace(nowSeconds());
}

void App::wipePassword() {
  explicit_bzero(pw_, sizeof pw_);
  pwLen_ = 0;
}

void App::submitPassword() {
  if (pwLen_ == 0 || pam_.busy())
    return;
  if (pam_.submit(pw_, pwLen_)) {
    wipePassword(); // wiped right after handing over to the worker
    scene_->submit(nowSeconds());
  }
}

void App::handleKeySym(uint32_t code, bool repeat) {
  double now = nowSeconds();
  xkb_keysym_t sym = xkb_state_key_get_one_sym(xkbState_, code);
  bool ctrl = xkb_state_mod_name_is_active(xkbState_, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) > 0;
  bool alt = xkb_state_mod_name_is_active(xkbState_, XKB_MOD_NAME_ALT, XKB_STATE_MODS_EFFECTIVE) > 0;
  bool logo = xkb_state_mod_name_is_active(xkbState_, XKB_MOD_NAME_LOGO, XKB_STATE_MODS_EFFECTIVE) > 0;

  scene_->wake(now);
  switch (sym) {
  case XKB_KEY_Return:
  case XKB_KEY_KP_Enter:
    if (!repeat)
      submitPassword();
    break;
  case XKB_KEY_BackSpace:
    popUtf8();
    break;
  case XKB_KEY_Escape:
    wipePassword();
    scene_->collapse(now);
    break;
  default: {
    if (ctrl && (sym == XKB_KEY_u || sym == XKB_KEY_U)) {
      wipePassword();
      scene_->collapse(now);
      break;
    }
    if (ctrl || alt || logo)
      break;
    char buf[8];
    int n = xkb_state_key_get_utf8(xkbState_, code, buf, sizeof buf);
    if (n > 0 && static_cast<unsigned char>(buf[0]) >= 0x20 && buf[0] != 0x7f)
      appendUtf8(buf, n);
    explicit_bzero(buf, sizeof buf);
    break;
  }
  }
  wakeAll();
}

// ------------------------------------------------------------------ drawing
void App::refreshStatus() {
  std::string s;
  if (keymap_ && xkbState_) {
    xkb_layout_index_t g = xkb_state_serialize_layout(xkbState_, XKB_STATE_LAYOUT_EFFECTIVE);
    if (const char *n = xkb_keymap_layout_get_name(keymap_, g))
      s = n;
    if (xkb_state_mod_name_is_active(xkbState_, XKB_MOD_NAME_CAPS, XKB_STATE_MODS_LOCKED) > 0)
      s += s.empty() ? "Caps Lock" : "  \xC2\xB7  Caps Lock";
  }
  // Battery (first BAT*).
  namespace fs = std::filesystem;
  std::error_code ec;
  for (auto &e : fs::directory_iterator("/sys/class/power_supply", ec)) {
    if (e.path().filename().string().rfind("BAT", 0) != 0)
      continue;
    std::ifstream cap(e.path() / "capacity"), st(e.path() / "status");
    int pct = -1;
    std::string status;
    if (cap >> pct) {
      st >> status;
      s += s.empty() ? "" : "  \xC2\xB7  ";
      s += (status == "Charging" ? "Charging " : "Battery ") + std::to_string(pct) + "%";
    }
    break;
  }
  statusText_ = s;
}

FrameInfo App::makeFrameInfo() {
  FrameInfo fi;
  fi.scene = scene_.get();
  fi.pal = &pal_;
  fi.cfg = &cfg_;
  time_t t = time(nullptr);
  tm lt{};
  localtime_r(&t, &lt);
  char hh[8] = {}, mm[8] = {}, ampm[8] = {}, longDate[96] = {};
  char dayNum[8] = {}, monthNum[8] = {}, rectDay[8] = {}, borderDate[32] = {};
  strftime(hh, sizeof hh, cfg_.hour24 ? "%H" : "%I", &lt);
  strftime(mm, sizeof mm, "%M", &lt);
  if (!cfg_.hour24)
    strftime(ampm, sizeof ampm, "%p", &lt);
  strftime(longDate, sizeof longDate, "%A, %d/%m", &lt);
  std::snprintf(dayNum, sizeof dayNum, "%d", lt.tm_mday);
  std::snprintf(monthNum, sizeof monthNum, "%02d", lt.tm_mon + 1);
  std::snprintf(rectDay, sizeof rectDay, "%02d", lt.tm_mday);
  strftime(borderDate, sizeof borderDate, "%a %d", &lt);

  fi.clockHourText = hh;
  fi.clockMinText = mm;
  fi.clockAmPmText = ampm;
  fi.clockTimeText = std::string(hh) + ":" + mm + (cfg_.hour24 ? "" : std::string(" ") + ampm);
  fi.dateLongText = longDate;
  fi.dayNumText = dayNum;
  fi.monthNumText = monthNum;
  fi.rectDayText = rectDay;
  fi.borderDateText = borderDate;
  fi.hour = lt.tm_hour;
  fi.minute = lt.tm_min;
  fi.second = lt.tm_sec;
  const char *u = std::getenv("USER");
  fi.userText = (u && *u) ? u : "user";
  std::string st = statusText_;
  if (st.rfind("English", 0) == 0)
    st = "us";
  else if (st.rfind("Russian", 0) == 0)
    st = "ru";
  else if (st.size() > 2)
    st = st.substr(0, 2);
  fi.layoutCodeText = st.empty() ? "en" : st;
  fi.passwordEmpty = (pwLen_ == 0);
  fi.notifications = notifications_;
  scene_->setClockTime(lt.tm_hour, lt.tm_min);
  lastMinute_ = lt.tm_min;
  return fi;
}

void App::advanceScene() {
  scene_->advance(nowSeconds());
  if (scene_->consumeCollapsed())
    wipePassword();
}

void App::requestDraw(Output *o) {
  if (!o->configured || o->egl == EGL_NO_SURFACE)
    return;
  if (o->frameCb) {
    o->wantDraw = true;
    return;
  }
  draw(o);
}

void App::wakeAll() {
  scene_->wake(nowSeconds());
  for (auto &o : outputs_)
    requestDraw(o.get());
}

void App::onFrame(Output *o, wl_callback *cb) {
  wl_callback_destroy(cb);
  o->frameCb = nullptr;
  if (o->wantDraw || scene_->active())
    draw(o);
}

void App::draw(Output *o) {
  if (!renderer_.makeCurrent(o->egl))
    return;
  std::string err;
  if (!renderer_.ensureReady(err)) {
    // Late GLES failure (surfaceless validation was unavailable): fail safe by
    // unlocking so the user is not stuck behind a blank, unusable screen.
    std::fprintf(stderr, "logical-lock: %s\n", err.c_str());
    exitCode_ = 2;
    doUnlock();
    return;
  }
  if (!sceneStarted_) {
    sceneStarted_ = true;
    scene_->start(nowSeconds());
  }
  advanceScene();
  o->wantDraw = false;

  FrameInfo fi = makeFrameInfo();
  int W = o->w * o->scale, H = o->h * o->scale;
  renderer_.render(o->gl, W, H, float(o->scale), fi);
  o->layout = fi.layout;

  if (scene_->active()) {
    o->frameCb = wl_surface_frame(o->surface);
    wl_callback_add_listener(o->frameCb, &frameL, o);
  }
  renderer_.swap(o->egl);

  if (scene_->unlockFinished())
    doUnlock();
}

void App::doUnlock() {
  if (!lock_)
    return;
  LLOG("unlocking (unlock_and_destroy)");
  wipePassword();
  ext_session_lock_v1_unlock_and_destroy(lock_);
  lock_ = nullptr;
  wl_display_roundtrip(dpy_);
  running_ = false;
}

int App::nextTimeoutMs() {
  double now = nowSeconds();
  double best = -1;
  auto consider = [&](double t) {
    if (t >= 0 && (best < 0 || t < best))
      best = t;
  };
  consider(scene_->nextDeadline());
  if (unlockStartedAt_ >= 0)
    consider(unlockStartedAt_ + 1.5);
  // Minute rollover so the clock texture refreshes while otherwise idle.
  time_t t = time(nullptr);
  double toMinute = 60.0 - double(t % 60);
  consider(now + toMinute + 0.02);
  // Cached stat of the notification history file (no D-Bus, no redraw unless changed).
  if (cfg_.showNotifications)
    consider(std::max(0.0, lastNotifCheck_) + 1.0);
  if (best < 0)
    return -1;
  return std::max(0, int(std::ceil((best - now) * 1000.0)));
}

// ------------------------------------------------------------------ main loop
int App::run() {
  cfg_ = loadConfig();
  pal_ = loadPalette();
  LLOG("startup: config loaded (wallpaper='%s', preset=%d, style=%d)",
       cfg_.wallpaperPath.c_str(), int(cfg_.preset), int(cfg_.clockStyle));
  scene_ = std::make_unique<Scene>(cfg_);
  notifPath_ = cfg_.notificationStateFile.empty() ? defaultNotificationStatePath()
                                                  : cfg_.notificationStateFile;

  dpy_ = wl_display_connect(nullptr);
  if (!dpy_) {
    std::fprintf(stderr, "logical-lock: cannot connect to the Wayland display "
                         "(WAYLAND_DISPLAY=%s)\n",
                 getenv("WAYLAND_DISPLAY") ? getenv("WAYLAND_DISPLAY") : "unset");
    return 1;
  }
  reg_ = wl_display_get_registry(dpy_);
  wl_registry_add_listener(reg_, &regL, this);
  wl_display_roundtrip(dpy_);
  wl_display_roundtrip(dpy_); // outputs / seat capabilities
  LLOG("startup: connected; %zu output(s), compositor=%d seat=%d lock-manager=%d",
       outputs_.size(), compositor_ != nullptr, seat_ != nullptr, lockMgr_ != nullptr);
  if (!compositor_ || !lockMgr_) {
    std::fprintf(stderr, "logical-lock: compositor lacks %s\n",
                 !compositor_ ? "wl_compositor" : "ext-session-lock-v1");
    return 1;
  }
  if (outputs_.empty()) {
    std::fprintf(stderr, "logical-lock: no outputs\n");
    return 1;
  }

  // EGL/GLES3 must work *before* we take the lock so a failure never strands the user.
  std::string err;
  if (!renderer_.init(dpy_, err)) {
    std::fprintf(stderr,
                 "logical-lock: EGL/GLES3 initialisation failed: %s\n"
                 "logical-lock: not locking. Use a fallback locker, e.g. "
                 "`logical-lock || hyprlock`.\n",
                 err.c_str());
    return 2;
  }

  LLOG("startup: EGL/GLES3 ok, requesting session lock");
  repeatFd_ = timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC | TFD_NONBLOCK);

  if (shm_) {
    cursorTheme_ = wl_cursor_theme_load(nullptr, 24, shm_);
    if (cursorTheme_) {
      cursorDefault_ = wl_cursor_theme_get_cursor(cursorTheme_, "left_ptr");
      cursorPointer_ = wl_cursor_theme_get_cursor(cursorTheme_, "hand2");
      cursorText_ = wl_cursor_theme_get_cursor(cursorTheme_, "text");
    }
    cursorSurface_ = wl_compositor_create_surface(compositor_);
  }
  refreshNotifications();

  // Take the lock, then immediately create a cover surface for every output.
  lock_ = ext_session_lock_manager_v1_lock(lockMgr_);
  ext_session_lock_v1_add_listener(lock_, &lockL, this);
  for (auto &o : outputs_)
    createLockSurface(o.get());
  wl_display_flush(dpy_);
  refreshStatus();
  startWallpaperDecode();

  const char *why = "running_ cleared (unlock/finished)";
  while (running_) {
    while (wl_display_prepare_read(dpy_) != 0)
      wl_display_dispatch_pending(dpy_);
    if (wl_display_flush(dpy_) < 0 && errno != EAGAIN) {
      wl_display_cancel_read(dpy_);
      why = "wl_display_flush failed";
      break;
    }
    pollfd fds[4] = {{wl_display_get_fd(dpy_), POLLIN, 0},
                     {pam_.eventFd(), POLLIN, 0},
                     {repeatFd_, POLLIN, 0},
                     {wallFd_, POLLIN, 0}};
    int r = poll(fds, wallFd_ >= 0 ? 4 : 3, nextTimeoutMs());
    if (r < 0 && errno != EINTR) {
      wl_display_cancel_read(dpy_);
      why = "poll() failed";
      break;
    }
    if (r > 0 && (fds[0].revents & POLLIN)) {
      if (wl_display_read_events(dpy_) < 0) {
        why = "wl_display_read_events failed";
        break;
      }
    } else {
      wl_display_cancel_read(dpy_);
    }
    if (r > 0 && (fds[0].revents & (POLLERR | POLLHUP))) {
      why = "Wayland socket error/hangup (compositor gone?)";
      break;
    }
    wl_display_dispatch_pending(dpy_);
    if (!running_)
      break;

    if (r > 0 && (fds[1].revents & POLLIN)) {
      bool ok;
      if (pam_.poll(ok)) {
        LLOG("authentication %s", ok ? "succeeded" : "failed");
        scene_->wake(nowSeconds());
        scene_->authResult(ok, nowSeconds());
        if (ok) {
          unlockStartedAt_ = nowSeconds();
          wipePassword();
        }
        wakeAll();
      }
    }
    if (r > 0 && (fds[2].revents & POLLIN)) {
      uint64_t n;
      if (read(repeatFd_, &n, sizeof n) > 0 && repeatCode_ && xkbState_)
        handleKeySym(repeatCode_, true);
    }
    if (wallFd_ >= 0 && r > 0 && (fds[3].revents & POLLIN)) {
      uint64_t n;
      if (read(wallFd_, &n, sizeof n) > 0) {
        wallThread_.join();
        if (wallW_ > 0)
          renderer_.setWallpaper(std::move(wallPixels_), wallW_, wallH_);
        close(wallFd_);
        wallFd_ = -1;
        wakeAll();
      }
    }
    // Timers: scene deadlines, forced unlock, clock minute rollover, notifications.
    refreshNotifications();
    double now = nowSeconds();
    if (scene_->nextDeadline() >= 0 && scene_->nextDeadline() <= now) {
      wakeAll();
    }
    if (unlockStartedAt_ >= 0 && now > unlockStartedAt_ + 1.5)
      doUnlock(); // never hang if no output could draw the exit animation
    time_t t = time(nullptr);
    tm lt;
    localtime_r(&t, &lt);
    if (lastMinute_ >= 0 && lt.tm_min != lastMinute_) {
      refreshStatus();
      wakeAll();
    }
  }
  int perr = dpy_ ? wl_display_get_error(dpy_) : 0;
  LLOG("event loop ended: %s (exitCode=%d, wl_display_error=%d)", why, exitCode_, perr);
  return exitCode_;
}

} // namespace llock
