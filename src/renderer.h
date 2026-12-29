// EGL / GLES 3.0 renderer translating ii/ lockscreen 1:1 with Dual-Kawase blur,
// crisp 2D SDF shapes/cookies/ripples/shadows, and cached Cairo/Pango text & symbols.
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

  // Clock strings
  std::string clockHourText;
  std::string clockMinText;
  std::string clockTimeText;
  std::string clockAmPmText;
  std::string dateLongText;
  std::string dateWeekdayText;
  std::string dateShortText;
  std::string dayNumText;
  std::string monthNumText;
  std::string rectDayText;
  std::string borderDateText;

  // Toolbar strings & state
  std::string userText;
  std::string layoutCodeText;
  bool capsLock = false;
  bool batteryAvailable = false;
  bool batteryCharging = false;
  bool batteryLow = false;
  int batteryPercent = 0;
  bool fingerprintsConfigured = false;
  bool passwordEmpty = true;

  std::vector<NotifGroup> notifications;
  mutable LockLayout layout;
  int hour = 0, minute = 0, second = 0;
};

struct TextTex {
  std::string key;
  GLuint tex = 0;
  int w = 0, h = 0;
  int inkW = 0, inkH = 0, pad = 0;
};

struct IconTex {
  std::string key;
  GLuint tex = 0;
  int w = 0, h = 0;
};

// Pre-rendered progressive blur chain: level 0 is the sharp source texture,
// levels 1..N are FBOs with progressively stronger Dual-Kawase blur. The
// composite shader samples adjacent levels and linearly interpolates them so
// animation never steps discrete pass counts.
struct BlurChain {
  static constexpr int kMaxLevels = 5;
  RenderTarget lvl[kMaxLevels]; // lvl[k-1] stores blur level k (1..N)
  int levels = 0;
  int outW = 0, outH = 0;
  float radius = -1.f;
  uint64_t generation = 0;
  void destroy();
};

struct OutputGL {
  static constexpr int kMaxNotifs = 6;
  static constexpr int kMaxBorderChars = 16;

  BlurChain wallBlur;
  // One-shot captured live desktop for this output (enter/exit background).
  GLuint deskTex = 0;
  int deskW = 0, deskH = 0;
  uint64_t deskGen = 0;
  std::vector<uint8_t> pendingDesk;
  int pendingDeskW = 0, pendingDeskH = 0;
  BlurChain deskBlur;

  // Clock & status textures
  TextTex clockTime, clockHour, clockMin, clockAmPm, dateLong, dateWeekday, dateShort;
  TextTex dayBubble, monthBubble, rectDate;
  TextTex bigNum[4];
  TextTex borderChar[kMaxBorderChars];
  TextTex quoteIcon, quoteText;

  // Toolbar textures
  TextTex userIcon, userText;
  TextTex kbIcon, kbText, capsBadge;
  TextTex fpIcon, placeholderText, confirmIcon;
  TextTex batIcon, batText;
  TextTex sleepIcon, powerIcon, rebootIcon;

  // Optional notification textures
  TextTex notifFallback, notifMore;
  TextTex notifApp[kMaxNotifs], notifMeta[kMaxNotifs], notifMono[kMaxNotifs],
      notifCount[kMaxNotifs];
  IconTex notifIcon[kMaxNotifs];

  void destroy();
};

class Renderer {
public:
  ~Renderer();
  void shutdown();
  bool init(wl_display *dpy, std::string &err);
  bool ensureReady(std::string &err);
  bool surfacelessReady() const { return ready_; }

  EGLSurface createSurface(wl_egl_window *win);
  void destroySurface(EGLSurface s);
  bool makeCurrent(EGLSurface s);
  void swap(EGLSurface s);

  void setWallpaper(std::vector<uint8_t> &&rgba, int w, int h);
  bool hasWallpaper() const { return wallW_ > 0; }
  // Supplies a captured live-desktop frame for an output. The GL texture and
  // blur pyramid are uploaded lazily while that output's context is current.
  void setDesktopCapture(OutputGL &out, std::vector<uint8_t> &&rgba, int w, int h);
  // Uploads the pending wallpaper texture and builds the blur pyramid for this
  // output. Call before starting the enter timer/first frame so no fallback flashes.
  void prepareBackground(OutputGL &out, int W, int H, float scale, bool blurEnable);

  void render(OutputGL &out, int W, int H, float scale, const FrameInfo &fi);

private:
  void destroyGLObjects();
  void uploadWallpaper();
  void uploadDesktop(OutputGL &out);
  bool buildBlurChain(BlurChain &chain, GLuint srcTex, int srcW, int srcH, int W, int H,
                      float scale, uint64_t generation);
  void drawQuad(GLuint prog, float x, float y, float w, float h, int W, int H, bool flip,
                float rotRad = 0.f);
  void drawRRect(int W, int H, float cx, float cy, float hw, float hh, float r, Rgba fill,
                 Rgba shadowCol, float shadowOffsetY, float shadowSigma, float shadowSpread,
                 Rgba borderCol, float borderW, float alpha, const RippleState *ripple = nullptr,
                 Rgba rippleCol = {0, 0, 0, 0});
  void updateText(TextTex &t, const std::string &text, const FontSpec &fs);
  void updateSymbol(TextTex &t, const std::string &ligature, double px, bool filled);
  void updateIcon(IconTex &t, const std::string &spec, int px);

  void drawClock(OutputGL &out, const FrameInfo &fi, const AppearanceColors &ac, int W, int H,
                 float scale, float u, const LockLayout &L);
  void drawCookieClock(OutputGL &out, const FrameInfo &fi, const AppearanceColors &ac, int W, int H,
                       float scale, float u, const Box &box, float alpha);
  void drawDigitalClock(OutputGL &out, const FrameInfo &fi, const AppearanceColors &ac, int W,
                        int H, float scale, float u, const Box &box, float alpha);
  void drawToolbars(OutputGL &out, const FrameInfo &fi, const AppearanceColors &ac, int W, int H,
                    float scale, float u, LockLayout &L);
  void drawPasswordChars(OutputGL &out, const FrameInfo &fi, const AppearanceColors &ac, int W,
                         int H, float scale, float uBar, const Box &passBox, float tbAlpha,
                         float tbScale, float pivotX, float pivotY, float offsetY);
  void drawNotifications(OutputGL &out, const FrameInfo &fi, const AppearanceColors &ac, int W,
                         int H, float scale, float u);

  EGLDisplay dpy_ = EGL_NO_DISPLAY;
  EGLConfig cfg_ = nullptr;
  EGLContext ctx_ = EGL_NO_CONTEXT;
  bool ready_ = false;

  GLuint pCopy_ = 0, pDown_ = 0, pUp_ = 0, pComp_ = 0, pText_ = 0, pRRect_ = 0, pShapes_ = 0,
         pCookie_ = 0, pIcon_ = 0;
  GLuint vao_ = 0;

  GLuint wallTex_ = 0;
  int wallW_ = 0, wallH_ = 0;
  std::vector<uint8_t> pendingWall_;
  uint64_t wallGen_ = 0;
};

} // namespace llock
