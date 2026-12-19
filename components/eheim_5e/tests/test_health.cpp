// g++ -std=c++17 -Wall -Wextra -o /tmp/h test_health.cpp && /tmp/h
#include "../eheim_health.h"
#include <cassert>
#include <cmath>
#include <cstdio>
using namespace eheim_protocol;

static constexpr uint32_t S = 5000, MIN = 60000, H = 3600000;
static constexpr uint8_t S400 = 0, S700 = 5, S1065 = 14;

// One sample every 5 s; returns true if the reference changed at any point.
static bool run(Health &h, uint32_t &now, uint32_t ms, float flow, float freq, uint8_t step, float target) {
  bool changed = false;
  for (uint32_t t = 0; t < ms; t += S, now += S)
    changed |= h.add(now, flow, freq, step, target);
  return changed;
}

int main() {
  // Default curve: 400 l/h at ~46.8 Hz, 700 at ~59.5, 1065 at ~74.8.
  {
    Health h;
    assert(std::fabs(h.clean_frequency(S400) - 46.84f) < 0.05f);
    assert(std::fabs(h.clean_frequency(S700) - 59.47f) < 0.05f);
    assert(h.clean_frequency(S1065) < 75);
  }
  // Today's state: 700 target, 203 l/h at 75 Hz -> 0 % reserve, no gas (it happened long ago).
  {
    Health h;
    uint32_t now = 1000;
    run(h, now, 2 * H, 203, 75, S700, 700);
    assert(h.reserve(S700) == 0);
    assert(!h.gas_suspected());
    std::printf("today: condition %.2f\n", h.condition());
  }
  // Clean filter holding 400 at the default frequency, then bio day 700 -> full reserve at both.
  {
    Health h;
    uint32_t now = 1000;
    run(h, now, 3 * H, 400, 46.8f, S400, 400);
    assert(h.reserve(S400) > 99);
    run(h, now, 3 * H, 700, 59.5f, S700, 700);
    assert(h.reserve(S700) > 99 && !h.gas_suspected() && !h.cleaning_needed());
  }
  // Slow clogging over 20 days at 400: the pump speeds up and holds, then falls short at 75 Hz.
  {
    Health h;
    uint32_t now = 1000;
    for (int day = 0; day < 20; day++)
      run(h, now, 24 * H, 400, 46.8f + 28.0f * day / 20, S400, 400);
    assert(!h.gas_suspected());
    assert(h.reserve(S400) < 10);
    run(h, now, 5 * H, 300, 75, S400, 400);
    assert(h.reserve(S400) == 0 && !h.cleaning_needed());
    run(h, now, 2 * H, 300, 75, S400, 400);
    assert(h.cleaning_needed() && !h.gas_suspected());
  }
  // Gas: within an hour the pump goes from holding 400 at 47 Hz to 204 l/h at 75 Hz -> gas.
  {
    Health h;
    uint32_t now = 1000;
    run(h, now, 3 * H, 400, 47, S400, 400);
    run(h, now, 60 * MIN, 204, 75, S400, 400);
    assert(h.gas_suspected() && !h.cleaning_needed());
    run(h, now, 60 * MIN, 400, 47, S400, 400);  // vented
    assert(!h.gas_suspected());
  }
  // Bio switch from 700 to 400 on a clean filter is not gas.
  {
    Health h;
    uint32_t now = 1000;
    run(h, now, 6 * H, 700, 59.5f, S700, 700);
    run(h, now, 3 * H, 400, 46.8f, S400, 400);
    assert(!h.gas_suspected());
  }
  // Cleaning done: 30 min of air ignored, then the first full hour at each step becomes its reference.
  {
    Health h;
    uint32_t now = 1000;
    run(h, now, 2 * H, 203, 75, S700, 700);
    h.cleaned(now);
    assert(!h.cleaning_needed() && !h.gas_suspected());
    bool changed = run(h, now, 30 * MIN, 380, 60, S400, 400);  // still settling
    assert(!changed);
    changed = run(h, now, H + 2 * S, 400, 50, S400, 400);  // worse than the default, but taken after cleaning
    assert(changed && std::fabs(h.clean_frequency(S400) - 50) < 0.01f);
    assert(h.reference().learned == 1);
    // 700 not seen yet: scaled from the learned 400 along the default curve.
    assert(std::fabs(h.clean_frequency(S700) - 50 * 59.47f / 46.84f) < 0.1f);
    changed = run(h, now, H + 2 * S, 700, 63, S700, 700);
    assert(changed && std::fabs(h.clean_frequency(S700) - 63) < 0.01f);
    // A later, better hour improves the reference; a worse one doesn't change it.
    assert(run(h, now, H + 2 * S, 400, 48, S400, 400));
    assert(!run(h, now, H + 2 * S, 400, 52, S400, 400));
    assert(std::fabs(h.clean_frequency(S400) - 48) < 0.01f);
    std::printf("learned: 400 l/h at %.1f Hz, 700 at %.1f Hz\n", h.clean_frequency(S400), h.clean_frequency(S700));
  }
  // Without "cleaning done", an hour worse than the default doesn't become the reference.
  {
    Health h;
    uint32_t now = 1000;
    assert(!run(h, now, 2 * H, 400, 70, S400, 400));
    assert(h.reference().learned == 0);
  }
  // Pulse mode (step changes every few minutes) never completes a learning hour.
  {
    Health h;
    uint32_t now = 1000;
    h.cleaned(now);
    run(h, now, 30 * MIN, 400, 47, S400, 400);
    for (int i = 0; i < 20; i++) {
      run(h, now, 3 * MIN, 905, 70, 10, 905);
      run(h, now, 1 * MIN, 470, 50, 1, 470);
    }
    assert(h.reference().learned == 0);
  }
  // Pause (link lost): the next sample starts a fresh average.
  {
    Health h;
    uint32_t now = 1000;
    run(h, now, 10 * MIN, 400, 46.84f, S400, 400);
    h.pause();
    assert(std::isnan(h.condition()));
    h.add(now, 203, 75, S700, 700);
    assert(std::fabs(h.condition() - 59.47f / (75 * 700 / 203.0f)) < 0.01f);
  }
  std::printf("ok\n");
}
