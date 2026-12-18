// g++ -std=c++17 -Wall -Wextra -o /tmp/t test_protocol.cpp && /tmp/t
#include "../eheim_control.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <vector>
using namespace eheim_protocol;

static std::vector<uint8_t> data_frame(const PumpData &d) {
  std::vector<uint8_t> f = {START, ADDR_PUMP, HEADER_LEN + sizeof(PumpData), RSP_DATA};
  auto *p = reinterpret_cast<const uint8_t *>(&d);
  f.insert(f.end(), p, p + sizeof(d));
  return f;
}
static int feed(FrameParser &p, const std::vector<uint8_t> &v) {
  int n = 0;
  for (uint8_t b : v)
    n += p.feed(b);
  return n;
}

int main() {
  // Values read from the real filter over its websocket on 2026-12-16 03:06.
  PumpData d{};
  d.frequency = 7500;
  d.frequency_target = 7500;
  d.flow_factor = 454;
  d.flow_raw = 339;
  d.mode = 4;
  d.run_time_min = 3482523;
  d.service_hours_left = 4320;
  auto f = data_frame(d);
  assert(f.size() == 0x37);  // the length byte the 3e notes give for this reply

  FrameParser p;
  PumpData out{};
  assert(feed(p, f) == 1 && p.pump_data(&out));
  assert(out.run_time_min == 3482523 && out.service_hours_left == 4320 && out.mode == 4);
  assert(std::fabs(measured_flow(out) - 203.4f) < 0.01f);
  assert(7500 * 454 * 60 / 1000000 == 204);  // the 5e web app's formula agrees within rounding

  // Our own request is echoed on a half-duplex bus, then the reply follows.
  uint8_t req[REQUEST_LEN];
  build_request(req, ADDR_PUMP, CMD_GET_DATA);
  p.expect_echo(req);
  std::vector<uint8_t> mixed(req, req + REQUEST_LEN);
  mixed.insert(mixed.end(), f.begin(), f.end());
  assert(feed(p, mixed) == 1 && p.command() == RSP_DATA);

  // Byte for byte what stock 1.0.32 sent on the bench board (its extra 00 is added by Eheim5e::send_).
  const uint8_t fw_bytes[] = {0x55, 0xFF, 0x04, 0x01}, on_bytes[] = {0x55, 0x60, 0x05, 0x20, 0x01};
  uint8_t r[REQUEST_LEN];
  build_request(r, ADDR_ANY, CMD_GET_FIRMWARE);
  assert(r[2] == 4 && memcmp(r, fw_bytes, 4) == 0);
  build_request(r, ADDR_PUMP, CMD_PUMP_ON, 1);
  assert(memcmp(r, on_bytes, 5) == 0);

  // Noise, a false start and an impossible length must not block the next frame.
  std::vector<uint8_t> noisy = {0x00, 0x55, 0x55, 0x60, 0xF0, 0x12, 0x55, 0x60, 0x02};
  noisy.insert(noisy.end(), f.begin(), f.end());
  assert(feed(p, noisy) == 1 && p.pump_data(&out) && out.flow_raw == 339);

  // A short reply must not be decoded as pump data.
  assert(feed(p, {0x55, 0x60, 0x06, RSP_DATA, 1, 2}) == 1 && !p.pump_data(&out));

  assert(target_flow(0) == 400 && target_flow(1) == 470 && target_flow(5) == 700 && target_flow(10) == 905);
  assert(target_flow(15) == 0);
  assert(error_from_mode(0x0304) == PumpError::AIR && error_from_mode(4) == PumpError::NONE);

  // Schedule, including one that runs over midnight.
  assert(is_day(480, 480, 1080) && !is_day(1080, 480, 1080) && !is_day(100, 480, 1080));
  assert(is_day(1380, 1320, 360) && is_day(100, 1320, 360) && !is_day(720, 1320, 360));

  Settings s;
  assert(s.all_valid());
  assert((target_for(s, 600) == Target{0, 5}) && (target_for(s, 1200) == Target{0, 0}));
  assert((target_for(s, -1) == Target{0, 5}));  // no clock: day flow

  // Limits apply to every flow, and can't cross.
  s.set(SET_MIN_FLOW, 2);
  s.set(SET_MAX_FLOW, 4);
  assert((target_for(s, 600) == Target{0, 4}) && (target_for(s, 1200) == Target{0, 2}));
  s.set(SET_MAX_FLOW, 1);
  assert(s.v[SET_MIN_FLOW] == 1 && s.all_valid());
  assert(!s.set(SET_CONSTANT_FLOW, 15) && !s.set(SET_PULSE_LOW_TIME, 5) && !s.set(SET_DAY_START, 1440));

  // Pulse from bio, byte for byte as documented for the 3e.
  Settings q;
  q.set(SET_MODE, MODE_SEL_PULSE);
  Frame fr[MAX_SEQUENCE];
  assert(build_sequence(q, target_for(q, 0), MODE_BIO, fr) == 3);
  const uint8_t mode_bytes[] = {0x55, 0x60, 0x06, 0x24, 0x08, 0x00};
  const uint8_t pulse_bytes[] = {0x55, 0x60, 0x0E, 0x25, 180, 0, 0, 0, 60, 0, 0, 0, 10, 1};
  assert(fr[1].len == 6 && memcmp(fr[1].data, mode_bytes, 6) == 0);
  assert(fr[2].len == 14 && memcmp(fr[2].data, pulse_bytes, 14) == 0);
  assert(build_sequence(q, target_for(q, 0), 1, fr) == 2);

  // The filter's current native bio mode (4) doesn't count as constant flow.
  assert(!reached(d, Target{0, 0}));
  d.mode = 1;
  assert(reached(d, Target{0, 0}) && !reached(d, Target{0, 5}) && !reached(d, Target{MODE_PULSE, 0}));

  // Echo of a long command is dropped too.
  FrameParser p2;
  p2.expect_echo(pulse_bytes, sizeof(pulse_bytes));
  assert(feed(p2, std::vector<uint8_t>(pulse_bytes, pulse_bytes + 14)) == 0);
  puts("ok");
}
