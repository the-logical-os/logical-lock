// EGL / GLES 3.0 renderer: GPU dual-Kawase blur, SDF pill + shapes, Cairo text textures.
#pragma once
#include <wayland-egl.h>

#include <cstdint>
#include <string>
#include <vector>

#include "config.h"
#include "gl_util.h"
#include "icon_raster.h"
#include "layout.h"
#include "notifications.h"
#include "scene.h"
#include "text_raster.h"

namespace llock {

struct FrameInfo {
  const Scene *scene = nullptr;
  const Palette *pal = nullptr;
  const LockConfig *cfg = nullptr;
  std::string clockText; // "HH\nMM" (stacked) or "HH:MM"
  std::string dateText;
  std::string statusText;
  std::string userText;
  std::string hintText;
  std::string subBadgeText;
  std::vector<NotifGroup> notifications; // redacted app groups, most recent first
  mutable DockLayout layout;             // dock geometry published for pointer hit tests
  int hour = 0, minute = 0, second = 0;
};

struct TextTex {
  std::string key;
  GLuint tex = 0;
  int w = 0, h = 0;
};

struct IconTex {
  std::string key;
  GLuint tex = 0;
  int w = 0, h = 0;
};

// Per-output GL resources (all live in the shared context).
struct OutputGL {
  static constexpr int kMaxLevels = 6;
  static constexpr int kMaxNotifs = 6;
  RenderTarget lvl[kMaxLevels];
  int levels = 0;
  int sizeW = 0, sizeH = 0;
  uint64_t blurGeneration = 0;
  TextTex clock, date, status, user, hint, subBadge, arrow;
  TextTex sleepIcon, rebootIcon, powerIcon, notifFallback;
  TextTex notifApp[kMaxNotifs], notifMeta[kMaxNotifs], notifMore, notifCount;
  IconTex notifIcon[kMaxNotifs];
  void destroy();
};

class Renderer {
public:
  ~Renderer();
  // Releases the EGL context/display. MUST run before the wl_display is disconnected
  // (eglTerminate touches the Wayland platform proxies). Idempotent.
  void shutdown();
  // Creates the EGL display/context. Returns false (with message) if EGL or
  // GLES 3.0 are unavailable so the caller can bail out *before* locking.
  bool init(wl_display *dpy, std::string &err);
  // Compiles shaders once a context is current. Safe to call repeatedly.
  bool ensureReady(std::string &err);
  bool surfacelessReady() const { return ready_; }

  EGLSurface createSurface(wl_egl_window *win);
  void destroySurface(EGLSurface s);
  bool makeCurrent(EGLSurface s);
  void swap(EGLSurface s);

  void setWallpaper(std::vector<uint8_t> &&rgba, int w, int h);
  bool hasWallpaper() const { return wallW_ > 0; }

  void render(OutputGL &out, int W, int H, float scale, const FrameInfo &fi);

private:
  struct Prog {
    GLuint id = 0;
  };
  void uploadWallpaper();
  void buildBlur(OutputGL &out, int W, int H, float scale);
  void drawQuad(GLuint prog, float x, float y, float w, float h, int W, int H, bool flip);
  void drawSolidTonal(int W, int H, float scale, float alpha, float cx, float cy,
                      float hw, float hh, float r, Rgba fill, Rgba shadow,
                      float sigma);
  void updateText(TextTex &t, const std::string &text, const FontSpec &fs);
  void updateIcon(IconTex &t, const std::string &spec, int px);
  void drawPill(OutputGL &out, const FrameInfo &fi, int W, int H, float scale);
  void drawNotifications(OutputGL &out, const FrameInfo &fi, int W, int H, float scale);

  EGLDisplay dpy_ = EGL_NO_DISPLAY;
  EGLConfig cfg_ = nullptr;
  EGLContext ctx_ = EGL_NO_CONTEXT;
  bool ready_ = false;

  GLuint pCopy_ = 0, pDown_ = 0, pUp_ = 0, pComp_ = 0, pText_ = 0, pRRect_ = 0, pShapes_ = 0,
         pDial_ = 0, pIcon_ = 0;
  GLuint vao_ = 0;

  GLuint wallTex_ = 0;
  int wallW_ = 0, wallH_ = 0;
  std::vector<uint8_t> pendingWall_;
  uint64_t wallGen_ = 0;
};

} // namespace llock
