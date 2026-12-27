#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>

#include "config.h"
#include "json.h"
#include "scene.h"
#include "shapes.h"
#include "spring.h"

using namespace llock;

static int failures = 0;
#define CHECK(c)                                                                                   \
  do {                                                                                             \
    if (!(c)) {                                                                                    \
      std::fprintf(stderr, "FAIL %s:%d  %s\n", __FILE__, __LINE__, #c);                            \
      ++failures;                                                                                  \
    }                                                                                              \
  } while (0)

static void runFor(Scene &s, double &t, double sec) {
  double end = t + sec;
  while (t < end) {
    t += 1.0 / 60.0;
    s.advance(t);
  }
}

int main() {
  // JSON + dotted path
  Json j;
  CHECK(parseJson(R"({"clock":{"style":"tall","size":1.5,"x":[1,2]},"a":true})", j));
  CHECK(j.str("clock.style", "") == "tall");
  CHECK(std::fabs(j.num("clock.size", 0) - 1.5) < 1e-9);
  CHECK(j.boolean("a", false));
  CHECK(!parseJson("{\"a\":", j));

  Rgba c;
  CHECK(parseHexColor("#ff8000", c) && std::fabs(c.r - 1.f) < 1e-3 && std::fabs(c.g - 0.5f) < 0.01f);

  // Spring convergence, critically damped never overshoots.
  Spring sp;
  MotionProfile mp;
  sp.configure(motion::effectsDefault, false, mp);
  sp.target = 1.f;
  float peak = 0;
  for (int i = 0; i < 480; ++i) {
    sp.step(kStep);
    peak = std::max(peak, sp.x);
  }
  CHECK(sp.settled() && peak < 1.001f);
  // Spatial expressive spring overshoots.
  Spring sp2;
  sp2.configure(motion::spatialFast, true, mp);
  sp2.target = 1.f;
  peak = 0;
  for (int i = 0; i < 480; ++i) {
    sp2.step(kStep);
    peak = std::max(peak, sp2.x);
  }
  CHECK(peak > 1.02f && sp2.settled());

  // Shape radii are positive and bounded.
  for (int s = 0; s < ShapeCount; ++s)
    for (int i = 0; i < 360; ++i) {
      float r = shapeRadius(s, float(i) * 0.0174533f);
      CHECK(r > 0.2f && r < 1.2f);
    }

  // Scene lifecycle.
  LockConfig cfg;
  Scene sc(cfg);
  double t = 100;
  sc.start(t);
  CHECK(sc.active());
  runFor(sc, t, 3.0);
  CHECK(!sc.active()); // idle: fully settled, no frames requested
  CHECK(sc.blurAmount() > 0.99f && sc.clockAlpha() > 0.99f);

  sc.wake(t);
  sc.typed(t);
  sc.typed(t);
  sc.typed(t);
  CHECK(sc.liveCount() == 3);
  runFor(sc, t, 1.0);
  CHECK(sc.pillOpen() > 0.95f);
  sc.backspace(t);
  runFor(sc, t, 1.0);
  CHECK(sc.slots().size() == 2);

  sc.submit(t);
  CHECK(sc.verifying() && sc.active());
  sc.authResult(false, t);
  runFor(sc, t, 0.2);
  CHECK(std::fabs(sc.shakeX()) > 0.5f || sc.errorFlash() > 0.1f);
  runFor(sc, t, 3.0);
  CHECK(sc.slots().empty() && sc.pillOpen() < 0.05f && !sc.active());

  sc.typed(t);
  sc.submit(t);
  sc.authResult(true, t);
  runFor(sc, t, 1.5);
  CHECK(sc.unlockFinished());
  CHECK(sc.clockAlpha() < 0.01f && sc.zoom() > 1.035f);

  // Idle timeout collapses the field.
  Scene s2(cfg);
  double t2 = 10;
  s2.start(t2);
  runFor(s2, t2, 2);
  s2.wake(t2);
  s2.typed(t2);
  runFor(s2, t2, cfg.idleTimeoutSec + 2);
  CHECK(s2.consumeCollapsed() && s2.pillOpen() < 0.05f);

  if (failures == 0)
    std::puts("all tests passed");
  return failures ? 1 : 0;
}
