#include "screencopy.h"

#include <poll.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <memory>

#include "wlr-screencopy-unstable-v1-client-protocol.h"

namespace llock {

namespace {

double monoSeconds() {
  timespec ts{};
  if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
    return 0.0;
  return double(ts.tv_sec) + double(ts.tv_nsec) * 1e-9;
}

struct CaptureJob {
  wl_shm *shm = nullptr;
  uint32_t outputName = 0;
  zwlr_screencopy_frame_v1 *frame = nullptr;
  wl_buffer *buffer = nullptr;
  void *map = nullptr;
  size_t mapSize = 0;
  uint32_t format = 0, width = 0, height = 0, stride = 0;
  bool yInvert = false;
  bool copySent = false;
  bool ready = false;
  bool failed = false;
};

bool captureFormatSupported(uint32_t format) {
  switch (format) {
  case WL_SHM_FORMAT_ARGB8888:
  case WL_SHM_FORMAT_XRGB8888:
  case WL_SHM_FORMAT_ABGR8888:
  case WL_SHM_FORMAT_XBGR8888:
  case WL_SHM_FORMAT_RGBA8888:
  case WL_SHM_FORMAT_RGBX8888:
  case WL_SHM_FORMAT_BGRA8888:
  case WL_SHM_FORMAT_BGRX8888:
    return true;
  default:
    return false;
  }
}

bool convertCaptureToRgba(const CaptureJob &job, std::vector<uint8_t> &out) {
  if (!job.map || job.mapSize == 0 || job.width == 0 || job.height == 0 ||
      uint64_t(job.stride) < uint64_t(job.width) * 4 ||
      job.mapSize < size_t(job.stride) * size_t(job.height))
    return false;
  int rIdx = 0, gIdx = 1, bIdx = 2;
  switch (job.format) {
  case WL_SHM_FORMAT_ARGB8888:
  case WL_SHM_FORMAT_XRGB8888:
    rIdx = 2;
    gIdx = 1;
    bIdx = 0;
    break;
  case WL_SHM_FORMAT_ABGR8888:
  case WL_SHM_FORMAT_XBGR8888:
    rIdx = 0;
    gIdx = 1;
    bIdx = 2;
    break;
  case WL_SHM_FORMAT_RGBA8888:
  case WL_SHM_FORMAT_RGBX8888:
    rIdx = 3;
    gIdx = 2;
    bIdx = 1;
    break;
  case WL_SHM_FORMAT_BGRA8888:
  case WL_SHM_FORMAT_BGRX8888:
    rIdx = 1;
    gIdx = 2;
    bIdx = 3;
    break;
  default:
    return false;
  }
  out.resize(size_t(job.width) * size_t(job.height) * 4);
  const uint8_t *base = static_cast<const uint8_t *>(job.map);
  for (uint32_t y = 0; y < job.height; ++y) {
    uint32_t sy = job.yInvert ? (job.height - 1 - y) : y;
    const uint8_t *src = base + size_t(sy) * job.stride;
    uint8_t *dst = out.data() + size_t(y) * job.width * 4;
    for (uint32_t x = 0; x < job.width; ++x) {
      const uint8_t *p = src + size_t(x) * 4;
      dst[size_t(x) * 4 + 0] = p[rIdx];
      dst[size_t(x) * 4 + 1] = p[gIdx];
      dst[size_t(x) * 4 + 2] = p[bIdx];
      dst[size_t(x) * 4 + 3] = 255;
    }
  }
  return true;
}

void freeCaptureJob(CaptureJob &job) {
  if (job.frame) {
    zwlr_screencopy_frame_v1_destroy(job.frame);
    job.frame = nullptr;
  }
  if (job.buffer) {
    wl_buffer_destroy(job.buffer);
    job.buffer = nullptr;
  }
  if (job.map) {
    munmap(job.map, job.mapSize);
    job.map = nullptr;
    job.mapSize = 0;
  }
}

void screencopyBuffer(void *d, zwlr_screencopy_frame_v1 *frame, uint32_t format, uint32_t width,
                      uint32_t height, uint32_t stride) {
  auto *job = static_cast<CaptureJob *>(d);
  if (!job || job->copySent || job->ready || job->failed)
    return;
  const uint64_t size64 = uint64_t(stride) * uint64_t(height);
  if (width == 0 || height == 0 || width > 16384 || height > 16384 ||
      uint64_t(stride) < uint64_t(width) * 4 || size64 == 0 || size64 > 0x7fffffffULL ||
      !captureFormatSupported(format) || !job->shm) {
    job->failed = true;
    return;
  }
  const size_t size = size_t(size64);
  int fd = memfd_create("logical-lock-capture", MFD_CLOEXEC);
  if (fd < 0 || ftruncate(fd, off_t(size)) != 0) {
    if (fd >= 0)
      close(fd);
    job->failed = true;
    return;
  }
  void *map = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  if (map == MAP_FAILED) {
    close(fd);
    job->failed = true;
    return;
  }
  wl_shm_pool *pool = wl_shm_create_pool(job->shm, fd, int32_t(size));
  if (!pool) {
    munmap(map, size);
    close(fd);
    job->failed = true;
    return;
  }
  wl_buffer *buffer =
      wl_shm_pool_create_buffer(pool, 0, int32_t(width), int32_t(height), int32_t(stride), format);
  wl_shm_pool_destroy(pool);
  close(fd);
  if (!buffer) {
    munmap(map, size);
    job->failed = true;
    return;
  }
  job->buffer = buffer;
  job->map = map;
  job->mapSize = size;
  job->format = format;
  job->width = width;
  job->height = height;
  job->stride = stride;
  job->copySent = true;
  zwlr_screencopy_frame_v1_copy(frame, buffer);
}

void screencopyFlags(void *d, zwlr_screencopy_frame_v1 *, uint32_t flags) {
  auto *job = static_cast<CaptureJob *>(d);
  if (job)
    job->yInvert = (flags & ZWLR_SCREENCOPY_FRAME_V1_FLAGS_Y_INVERT) != 0;
}

void screencopyReady(void *d, zwlr_screencopy_frame_v1 *, uint32_t, uint32_t, uint32_t) {
  auto *job = static_cast<CaptureJob *>(d);
  if (job && !job->failed)
    job->ready = true;
}

void screencopyFailed(void *d, zwlr_screencopy_frame_v1 *) {
  auto *job = static_cast<CaptureJob *>(d);
  if (job)
    job->failed = true;
}

void screencopyDamage(void *, zwlr_screencopy_frame_v1 *, uint32_t, uint32_t, uint32_t, uint32_t) {
}
void screencopyLinuxDmabuf(void *, zwlr_screencopy_frame_v1 *, uint32_t, uint32_t, uint32_t) {}
void screencopyBufferDone(void *, zwlr_screencopy_frame_v1 *) {}

const zwlr_screencopy_frame_v1_listener screencopyFrameL{
    screencopyBuffer,  screencopyFlags,       screencopyReady,
    screencopyFailed,  screencopyDamage,      screencopyLinuxDmabuf,
    screencopyBufferDone};

} // namespace

std::vector<CapturedFrame> captureDesktopOutputs(
    wl_display *dpy, wl_shm *shm, zwlr_screencopy_manager_v1 *screencopyMgr,
    const std::vector<std::pair<uint32_t, wl_output *>> &outputs) {
  std::vector<CapturedFrame> result;
  if (!screencopyMgr || !shm || !dpy) {
    std::fprintf(stderr, "logical-lock: screencopy unavailable (%s); using wallpaper fallback\n",
                 !screencopyMgr ? "zwlr_screencopy_manager_v1 not advertised" : "wl_shm missing");
    return result;
  }

  std::vector<std::unique_ptr<CaptureJob>> jobs;
  for (const auto &[outName, wlOut] : outputs) {
    if (!wlOut)
      continue;
    auto job = std::make_unique<CaptureJob>();
    job->shm = shm;
    job->outputName = outName;
    job->frame = zwlr_screencopy_manager_v1_capture_output(screencopyMgr, 0, wlOut);
    if (!job->frame) {
      std::fprintf(stderr, "logical-lock: screencopy: capture_output failed for output %u\n",
                   outName);
      continue;
    }
    zwlr_screencopy_frame_v1_add_listener(job->frame, &screencopyFrameL, job.get());
    jobs.push_back(std::move(job));
  }
  if (jobs.empty()) {
    std::fprintf(stderr, "logical-lock: screencopy: no outputs captured; using wallpaper fallback\n");
    return result;
  }

  auto allDone = [&]() {
    for (const auto &j : jobs)
      if (!j->ready && !j->failed)
        return false;
    return true;
  };
  const double deadline = monoSeconds() + 0.5;
  wl_display_flush(dpy);
  while (!allDone()) {
    double rem = deadline - monoSeconds();
    if (rem <= 0.0) {
      std::fprintf(stderr, "logical-lock: screencopy: timed out waiting for frame copy\n");
      break;
    }
    bool prepared = false;
    for (;;) {
      if (wl_display_prepare_read(dpy) == 0) {
        prepared = true;
        break;
      }
      if (wl_display_dispatch_pending(dpy) < 0)
        break;
      if (allDone())
        break;
    }
    if (allDone())
      break;
    if (!prepared) {
      std::fprintf(stderr, "logical-lock: screencopy: failed to prepare display read\n");
      break;
    }
    if (wl_display_flush(dpy) < 0 && errno != EAGAIN) {
      wl_display_cancel_read(dpy);
      std::fprintf(stderr, "logical-lock: screencopy: wl_display_flush failed\n");
      break;
    }
    pollfd p{wl_display_get_fd(dpy), POLLIN, 0};
    int timeoutMs = std::max(1, int(std::ceil(rem * 1000.0)));
    int rc = 0;
    do {
      rc = poll(&p, 1, timeoutMs);
    } while (rc < 0 && errno == EINTR);
    if (rc > 0 && (p.revents & POLLIN)) {
      if (wl_display_read_events(dpy) < 0) {
        std::fprintf(stderr, "logical-lock: screencopy: wl_display_read_events failed\n");
        break;
      }
      if (wl_display_dispatch_pending(dpy) < 0)
        break;
    } else {
      wl_display_cancel_read(dpy);
      std::fprintf(stderr, "logical-lock: screencopy: %s\n",
                   rc == 0 ? "timed out waiting for frame copy"
                           : "Wayland socket error while capturing");
      break;
    }
  }

  for (auto &jw : jobs) {
    CaptureJob &job = *jw;
    if (job.ready && !job.failed) {
      CapturedFrame cf;
      cf.outputName = job.outputName;
      cf.width = int(job.width);
      cf.height = int(job.height);
      if (convertCaptureToRgba(job, cf.rgba)) {
        std::fprintf(stderr, "logical-lock: screencopy: captured output %u (%ux%u fmt=0x%x%s)\n",
                     job.outputName, job.width, job.height, job.format,
                     job.yInvert ? ", y_invert" : "");
        result.push_back(std::move(cf));
      } else {
        std::fprintf(stderr, "logical-lock: screencopy: frame conversion failed for output %u\n",
                     job.outputName);
      }
    } else {
      std::fprintf(stderr, "logical-lock: screencopy: capture failed for output %u\n",
                   job.outputName);
    }
    freeCaptureJob(job);
  }
  std::fprintf(stderr, "logical-lock: screencopy: %zu/%zu output frame(s) ready\n",
               result.size(), jobs.size());
  return result;
}

} // namespace llock
