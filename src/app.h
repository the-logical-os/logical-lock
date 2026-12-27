#pragma once
#include <wayland-client.h>
#include <wayland-cursor.h>
#include <xkbcommon/xkbcommon.h>

#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "config.h"
#include "layout.h"
#include "notifications.h"
#include "pam_auth.h"
#include "renderer.h"
#include "scene.h"

struct ext_session_lock_manager_v1;
struct ext_session_lock_v1;
struct ext_session_lock_surface_v1;

namespace llock {

class App;

struct Output {
  App *app = nullptr;
  wl_output *wl = nullptr;
  uint32_t name = 0;
  int scale = 1;
  wl_surface *surface = nullptr;
  ext_session_lock_surface_v1 *lockSurface = nullptr;
  wl_egl_window *win = nullptr;
  EGLSurface egl = EGL_NO_SURFACE;
  int w = 0, h = 0; // logical size from configure
  bool configured = false;
  wl_callback *frameCb = nullptr;
  bool wantDraw = false;
  OutputGL gl;
  LockLayout layout; // latest device-pixel lockscreen geometry for pointer hit tests
};

class App {
public:
  App();
  ~App();
  // Returns a process exit code. 0 = unlocked normally, 2 = EGL/GLES unavailable.
  int run();

  // ---- wayland callbacks (public for the C listener trampolines) ----
  void onGlobal(wl_registry *, uint32_t name, const char *iface, uint32_t ver);
  void onGlobalRemove(uint32_t name);
  void onLocked();
  void onFinished();
  void onConfigure(Output *o, uint32_t serial, uint32_t w, uint32_t h);
  void onFrame(Output *o, wl_callback *cb);
  void onSeatCaps(wl_seat *seat, uint32_t caps);
  void onKeymap(uint32_t fmt, int fd, uint32_t size);
  void onKey(uint32_t key, uint32_t state);
  void onModifiers(uint32_t dep, uint32_t lat, uint32_t lock, uint32_t grp);
  void onRepeatInfo(int32_t rate, int32_t delay);
  void onKeyboardLeave();
  void onOutputScale(Output *o, int32_t scale);
  void onPointerEnter(uint32_t serial, wl_surface *surf, double sx, double sy);
  void onPointerLeave(uint32_t serial);
  void onPointerMotion(uint32_t time, double sx, double sy);
  void onPointerButton(uint32_t serial, uint32_t time, uint32_t button, uint32_t state);

private:
  void createLockSurface(Output *o);
  void destroyOutput(Output *o);
  void startWallpaperDecode();
  void wakeAll();
  void requestDraw(Output *o);
  void draw(Output *o);
  void advanceScene();
  void handleKeySym(uint32_t code, bool repeat);
  void appendUtf8(const char *s, int n);
  void popUtf8();
  void wipePassword();
  void submitPassword();
  void refreshStatus();
  void refreshNotifications();
  FrameInfo makeFrameInfo();
  void doUnlock();
  void armRepeat(uint32_t code);
  void disarmRepeat();
  int nextTimeoutMs();
  void updatePointer(DockHit hit);
  void updateCursor(DockHit hit);
  void triggerPowerAction(DockHit hit);

  wl_display *dpy_ = nullptr;
  wl_registry *reg_ = nullptr;
  wl_compositor *compositor_ = nullptr;
  wl_shm *shm_ = nullptr;
  wl_seat *seat_ = nullptr;
  wl_keyboard *kbd_ = nullptr;
  wl_pointer *ptr_ = nullptr;
  ext_session_lock_manager_v1 *lockMgr_ = nullptr;
  ext_session_lock_v1 *lock_ = nullptr;
  std::vector<std::unique_ptr<Output>> outputs_;

  // Pointer / cursor state
  wl_cursor_theme *cursorTheme_ = nullptr;
  wl_cursor *cursorDefault_ = nullptr;
  wl_cursor *cursorPointer_ = nullptr;
  wl_cursor *cursorText_ = nullptr;
  wl_surface *cursorSurface_ = nullptr;
  uint32_t pointerSerial_ = 0;
  Output *pointerOutput_ = nullptr;
  DockHit hovered_ = DockHit::None;
  DockHit pressed_ = DockHit::None;
  double pointerX_ = 0, pointerY_ = 0;

  xkb_context *xkb_ = nullptr;
  xkb_keymap *keymap_ = nullptr;
  xkb_state *xkbState_ = nullptr;
  int repeatRate_ = 25, repeatDelay_ = 400;
  int repeatFd_ = -1;
  uint32_t repeatCode_ = 0;

  LockConfig cfg_;
  Palette pal_;
  Renderer renderer_;
  std::unique_ptr<Scene> scene_;
  PamAuth pam_;

  char pw_[512] = {};
  size_t pwLen_ = 0;

  bool locked_ = false, finished_ = false, running_ = true, sceneStarted_ = false;
  int exitCode_ = 0;
  double unlockStartedAt_ = -1;
  std::string statusText_;
  int lastMinute_ = -1;

  // Redacted notification history state (read-only from logical-notifications).
  std::string notifPath_;
  std::vector<NotifGroup> notifications_;
  std::string notifStamp_;
  double lastNotifCheck_ = -1;
  int64_t notifNowWallMs_ = 0;

  // Wallpaper decoding (CPU only; GL upload happens on the render thread).
  int wallFd_ = -1;
  std::thread wallThread_;
  std::vector<uint8_t> wallPixels_;
  int wallW_ = 0, wallH_ = 0;
};

double nowSeconds();

} // namespace llock
