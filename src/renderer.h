// EGL / GLES 3.0 renderer: GPU dual-Kawase blur, SDF pill + shapes, Cairo text textures.
#pragma once
#include <wayland-egl.h>

#include <cstdint>
#include <string>
#include <vector>

#include "config.h"
#include "gl_util.h"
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
};

struct TextTex {
  std::string key;
  GLuint tex = 0;
  int w = 0, h = 0;
};

// Per-output GL resources (all live in the shared context).
struct OutputGL {
  static constexpr int kMaxLevels = 6;
  RenderTarget lvl[kMaxLevels];
  int levels = 0;
  int sizeW = 0, sizeH = 0;
  uint64_t blurGeneration = 0;
  TextTex clock, date, status;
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
  void updateText(TextTex &t, const std::string &text, const FontSpec &fs);
  void drawPill(const FrameInfo &fi, int W, int H, float scale);

  EGLDisplay dpy_ = EGL_NO_DISPLAY;
  EGLConfig cfg_ = nullptr;
  EGLContext ctx_ = EGL_NO_CONTEXT;
  bool ready_ = false;

  GLuint pCopy_ = 0, pDown_ = 0, pUp_ = 0, pComp_ = 0, pText_ = 0, pRRect_ = 0, pShapes_ = 0;
  GLuint vao_ = 0;

  GLuint wallTex_ = 0;
  int wallW_ = 0, wallH_ = 0;
  std::vector<uint8_t> pendingWall_;
  uint64_t wallGen_ = 0;
};

} // namespace llock
