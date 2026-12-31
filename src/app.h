#pragma once
#include <wayland-client.h>
#include <wayland-cursor.h>
#include <xkbcommon/xkbcommon-compose.h>
#include <xkbcommon/xkbcommon.h>

#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "config.h"
#include "cursor_manager.h"
#include "layout.h"
#include "lock_handoff.h"
#include "notifications.h"
#include "pam_auth.h"
#include "panel_handoff.h"
#include "password_buf.h"
#include "renderer.h"
#include "scene.h"

struct ext_session_lock_manager_v1;
struct ext_session_lock_v1;
struct ext_session_lock_surface_v1;
struct zwlr_layer_shell_v1;
struct zwlr_layer_surface_v1;
struct zwlr_screencopy_manager_v1;
struct wp_viewporter;
struct wp_viewport;
struct wp_fractional_scale_manager_v1;
struct wp_fractional_scale_v1;

namespace llock {

class App;

struct Output;

struct SurfaceSlot {
  Output *owner = nullptr;
  bool isLock = false;
  wl_surface *surface = nullptr;
  ext_session_lock_surface_v1 *lockSurface = nullptr;
  zwlr_layer_surface_v1 *layerSurface = nullptr;
#ifdef HAVE_FRACTIONAL_SCALE
  wp_viewport *viewport = nullptr;
  wp_fractional_scale_v1 *fracScale = nullptr;
#endif
  wl_egl_window *win = nullptr;
  EGLSurface egl = EGL_NO_SURFACE;
  int w = 0, h = 0; // logical size from configure
  bool configured = false;
  bool firstFrameCommitted = false;
  wl_callback *frameCb = nullptr;
  bool wantDraw = false;
};

struct Output {
  App *app = nullptr;
  wl_output *wl = nullptr;
  uint32_t name = 0;
  std::string connectorName;
  int intScale = 1;
  float scale = 1.f;
  bool hasFracScale = false;
  SurfaceSlot top;
  SurfaceSlot lock;
  OutputGL gl;
  LockLayout layout;
};

class App {
public:
  App();
  ~App();
  // Returns process exit code: 0 unlocked, 1 lock refused / missing protocol / PAM unavailable,
  // 2 EGL/GLES3 unavailable (screen NOT locked), 128+sig on SIGTERM/SIGINT.
  int run();
  // Safe self-check mode (--check / --dry-run): NEVER calls ext_session_lock_manager_v1_lock.
  int runSelfCheck();

  // ---- Wayland callbacks (public for C listener trampolines) ----
  void onGlobal(wl_registry *, uint32_t name, const char *iface, uint32_t ver);
  void onGlobalRemove(uint32_t name);
  void onLocked();
  void onFinished();
  void onConfigure(Output *o, uint32_t serial, uint32_t w, uint32_t h);
  void onLayerConfigure(Output *o, uint32_t serial, uint32_t w, uint32_t h);
  void onLayerClosed(Output *o);
  void onSlotFrame(Output *o, SurfaceSlot &slot, wl_callback *cb);
  void onSeatCaps(wl_seat *seat, uint32_t caps);
  void onKeymap(uint32_t fmt, int fd, uint32_t size);
  void onKey(uint32_t key, uint32_t state);
  void onModifiers(uint32_t dep, uint32_t lat, uint32_t lock, uint32_t grp);
  void onRepeatInfo(int32_t rate, int32_t delay);
  void onKeyboardEnter(wl_surface *surf, wl_array *keys);
  void onKeyboardLeave(wl_surface *surf);
  void onOutputScale(Output *o, int32_t scale);
  void onOutputName(Output *o, const char *name);
  void onPreferredScale(Output *o, uint32_t scale120);
  void onPointerEnter(uint32_t serial, wl_surface *surf, double sx, double sy);
  void onPointerLeave(uint32_t serial);
  void onPointerMotion(uint32_t time, double sx, double sy);
  void onPointerButton(uint32_t serial, uint32_t time, uint32_t button, uint32_t state);

private:
  void createLockSurface(Output *o);
  bool createTopSurface(Output *o, bool forUnlock);
  void destroySurfaceSlot(SurfaceSlot &slot);
  void destroyAllTopSurfaces();
  void destroyAllLockSurfaces();
  void destroyOutput(Output *o);
  bool applySlotGeometry(Output *o, SurfaceSlot &slot);
  void beginSessionLockHandoff(const char *reason);
  void maybeCompleteLockHandoff();
  void beginUnlockFlow();
  void maybeCompleteUnlockPrepare();
  void activatePostUnlockTop();
  void fallbackUnlockPrepareToDirect(const char *reason);
  void finishPostUnlockTop();
  void runPostUnlockActions();
  void setupSignals();
  void setupInotify();
  void syncNotifWatch();
  void handleInotify();
  void startWallpaperDecode();
  void stopWallpaperThread();
  void harvestWallpaper();
  void waitForWallpaperPreload();
  void collectWindowGeometries();
  void captureDesktops();
  void wakeAll();
  void requestDrawSlot(Output *o, SurfaceSlot &slot);
  void drawSlot(Output *o, SurfaceSlot &slot, bool isLockSlot);
  void advanceScene();
  void handleKeySym(uint32_t code, bool repeat);
  void wipePassword();
  void submitPassword();
  void refreshXkbState();
  bool refreshBattery(bool force = false);
  void refreshNotifications(bool force = false);
  void updateNotificationAges();
  FrameInfo makeFrameInfo();
  void doUnlock();
  void armRepeat(uint32_t code);
  void disarmRepeat();
  int nextTimeoutMs();
  void updatePointer(DockHit hit, bool fromMotion);
  void hideCursor();
  void triggerPowerAction(const char *action, bool authenticated = false);

  wl_display *dpy_ = nullptr;
  wl_registry *reg_ = nullptr;
  wl_compositor *compositor_ = nullptr;
  wl_shm *shm_ = nullptr;
  wl_seat *seat_ = nullptr;
  uint32_t seatName_ = 0;
  wl_keyboard *kbd_ = nullptr;
  wl_pointer *ptr_ = nullptr;
  ext_session_lock_manager_v1 *lockMgr_ = nullptr;
  ext_session_lock_v1 *lock_ = nullptr;
  zwlr_layer_shell_v1 *layerShell_ = nullptr;
  zwlr_screencopy_manager_v1 *screencopyMgr_ = nullptr;
#ifdef HAVE_FRACTIONAL_SCALE
  wp_viewporter *viewporter_ = nullptr;
  wp_fractional_scale_manager_v1 *fracScaleMgr_ = nullptr;
#endif
  std::vector<std::unique_ptr<Output>> outputs_;

  // Pointer / cursor state
  CursorManager cursor_;
  uint32_t pointerEnterSerial_ = 0;
  Output *pointerOutput_ = nullptr;
  wl_surface *pointerSurface_ = nullptr;
  wl_surface *focusedKbdSurface_ = nullptr;
  DockHit hovered_ = DockHit::None;
  DockHit pressed_ = DockHit::None;
  double pointerX_ = 0.0, pointerY_ = 0.0;
  bool pointerMoved_ = false;
  double cursorHideAt_ = -1.0;

  // XKB + Compose
  xkb_context *xkb_ = nullptr;
  xkb_keymap *keymap_ = nullptr;
  xkb_state *xkbState_ = nullptr;
  xkb_compose_table *composeTable_ = nullptr;
  xkb_compose_state *composeState_ = nullptr;
  std::unordered_map<std::string, std::string> xkbBaseMap_;
  std::string layoutCode_ = "en";
  bool capsLock_ = false;
  int repeatRate_ = 25, repeatDelay_ = 400;
  int repeatFd_ = -1;
  uint32_t repeatCode_ = 0;

  // Signals & live reload
  int sigFd_ = -1;
  int inotifyFd_ = -1;
  int wdConfig_ = -1;
  int wdState_ = -1;
  int wdNotif_ = -1;
  std::string notifWatchDir_;
  std::string notifWatchFile_;

  LockConfig cfg_;
  Palette pal_;
  Renderer renderer_;
  std::unique_ptr<Scene> scene_;
  LockHandoffState handoff_;
  PanelHandoff panelHandoff_;
  PamAuth pam_;
  PasswordBuffer pw_;
  bool cancelPendingAuth_ = false;
  bool alsoInhibitIdle_ = false;
  TargetAction pendingAction_ = TargetAction::Unlock;
  double lastPowerActionAt_ = -10.0;

  // Battery state
  bool batteryAvailable_ = false;
  bool batteryCharging_ = false;
  bool batteryLow_ = false;
  int batteryPercent_ = 0;
  double lastBatteryCheck_ = -1.0;

  bool locked_ = false, finished_ = false, running_ = true, sceneStarted_ = false;
  bool authVerified_ = false;
  int exitCode_ = 0;
  double unlockStartedAt_ = -1.0;
  int lastMinute_ = -1;
  int lastSecond_ = -1;
  std::string userText_;

  // Redacted notification history adapter
  NotificationSource notifSource_;
  std::vector<NotifGroup> notifications_;
  std::string notifStamp_;
  double lastNotifCheck_ = -1.0;
  int64_t notifNowWallMs_ = 0;

  // Wallpaper decoding (CPU only; GL upload happens on the render thread).
  int wallFd_ = -1;
  bool wallDecodePending_ = false;
  std::thread wallThread_;
  std::mutex wallMu_;
  std::vector<uint8_t> wallPixels_;
  int wallW_ = 0, wallH_ = 0;
};

double nowSeconds();

} // namespace llock
