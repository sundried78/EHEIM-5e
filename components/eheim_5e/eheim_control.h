#pragma once
// What the pump should be doing, and the frames that get it there. Pure logic, no ESPHome
// dependencies, tested in tests/test_protocol.cpp. Frame layouts and sequences follow the 3e notes in
// github.com/apocalipse2701/eheim-3e-esphome-eclairage (MIT).

#include "eheim_protocol.h"

namespace eheim_protocol {

enum Mode : uint16_t { MODE_SEL_CONSTANT, MODE_SEL_BIO, MODE_SEL_PULSE, MODE_SEL_MANUAL };

// Order matters: settings are stored in flash by index.
enum Setting : uint8_t {
  SET_MODE,
  SET_CONSTANT_FLOW,
  SET_DAY_FLOW,
  SET_NIGHT_FLOW,
  SET_PULSE_HIGH_FLOW,
  SET_PULSE_LOW_FLOW,
  SET_MIN_FLOW,
  SET_MAX_FLOW,
  SET_PULSE_HIGH_TIME,  // s
  SET_PULSE_LOW_TIME,   // s
  SET_DAY_START,        // minutes after midnight
  SET_NIGHT_START,
  SETTING_COUNT
};

struct Settings {
  // Defaults: what the stock firmware on this filter was set to on 2026-12-16. Flows are steps.
  uint16_t v[SETTING_COUNT] = {MODE_SEL_BIO, 0, 5, 0, 10, 1, 0, MAX_STEP, 180, 60, 8 * 60, 18 * 60};

  static bool valid(Setting s, uint16_t value) {
    switch (s) {
      case SET_MODE:
        return value <= MODE_SEL_MANUAL;
      case SET_PULSE_HIGH_TIME:
      case SET_PULSE_LOW_TIME:
        return value >= 10 && value <= 300;  // range of the stock web app
      case SET_DAY_START:
      case SET_NIGHT_START:
        return value < 24 * 60;
      default:
        return s < SETTING_COUNT && value <= MAX_STEP;
    }
  }
  bool all_valid() const {
    for (uint8_t i = 0; i < SETTING_COUNT; i++) {
      if (!valid(static_cast<Setting>(i), this->v[i]))
        return false;
    }
    return this->v[SET_MIN_FLOW] <= this->v[SET_MAX_FLOW];
  }
  bool set(Setting s, uint16_t value) {
    if (!valid(s, value))
      return false;
    this->v[s] = value;
    // Moving one limit past the other takes the other along.
    if (s == SET_MIN_FLOW && this->v[SET_MAX_FLOW] < value)
      this->v[SET_MAX_FLOW] = value;
    if (s == SET_MAX_FLOW && this->v[SET_MIN_FLOW] > value)
      this->v[SET_MIN_FLOW] = value;
    return true;
  }
  uint8_t limited(Setting flow) const {
    const uint16_t step = this->v[flow];
    if (step < this->v[SET_MIN_FLOW])
      return this->v[SET_MIN_FLOW];
    return step > this->v[SET_MAX_FLOW] ? this->v[SET_MAX_FLOW] : step;
  }
};

struct Target {
  uint16_t mode_bits;  // 0 = constant flow
  uint8_t step;        // only for constant flow
  bool operator==(const Target &o) const { return mode_bits == o.mode_bits && step == o.step; }
};

inline bool is_day(uint16_t now, uint16_t day_start, uint16_t night_start) {
  if (day_start <= night_start)
    return now >= day_start && now < night_start;
  return now >= day_start || now < night_start;
}

// minute_of_day < 0: clock unknown. Bio then runs the day flow, the safer choice for the tank.
inline Target target_for(const Settings &s, int minute_of_day) {
  switch (s.v[SET_MODE]) {
    case MODE_SEL_PULSE:
      return {MODE_PULSE, 0};
    case MODE_SEL_MANUAL:
      return {MODE_MANUAL, 0};
    case MODE_SEL_BIO: {
      const bool day = minute_of_day < 0 || is_day(minute_of_day, s.v[SET_DAY_START], s.v[SET_NIGHT_START]);
      return {0, s.limited(day ? SET_DAY_FLOW : SET_NIGHT_FLOW)};
    }
    default:
      return {0, s.limited(SET_CONSTANT_FLOW)};
  }
}

inline bool reached(const PumpData &d, const Target &t) {
  const uint16_t mode = d.mode & (MODE_BIO | MODE_PULSE | MODE_MANUAL);
  return mode == t.mode_bits && (t.mode_bits != 0 || d.step == t.step);
}

struct Frame {
  uint8_t len{0};
  uint8_t data[MAX_REQUEST]{};
};

inline Frame make_frame(uint8_t command, const uint8_t *payload, uint8_t payload_len) {
  Frame f;
  f.len = HEADER_LEN + payload_len;
  f.data[0] = START;
  f.data[1] = ADDR_PUMP;
  f.data[2] = f.len;
  f.data[3] = command;
  memcpy(f.data + HEADER_LEN, payload, payload_len);
  return f;
}
inline Frame constant_flow_frame(uint8_t step) { return make_frame(CMD_SET_CONSTANT_FLOW, &step, 1); }
inline Frame key_frame(uint8_t key) { return make_frame(CMD_KEY, &key, 1); }
inline Frame mode_frame(uint16_t mode) {
  const uint8_t p[2] = {static_cast<uint8_t>(mode & 0xFF), static_cast<uint8_t>(mode >> 8)};
  return make_frame(CMD_SET_MODE, p, 2);
}
inline Frame pulse_frame(const Settings &s) {
  uint8_t p[10]{};
  p[0] = s.v[SET_PULSE_HIGH_TIME] & 0xFF;
  p[1] = s.v[SET_PULSE_HIGH_TIME] >> 8;
  p[4] = s.v[SET_PULSE_LOW_TIME] & 0xFF;
  p[5] = s.v[SET_PULSE_LOW_TIME] >> 8;
  p[8] = s.limited(SET_PULSE_HIGH_FLOW);
  p[9] = s.limited(SET_PULSE_LOW_FLOW);
  return make_frame(CMD_SET_PULSE, p, sizeof(p));
}

static constexpr size_t MAX_SEQUENCE = 3;

// Same sequences as EHEIM's ControlCenter. Returns the number of frames written to out.
inline size_t build_sequence(const Settings &s, const Target &t, uint16_t current_mode, Frame *out) {
  size_t n = 0;
  if (t.mode_bits == MODE_PULSE) {
    if (current_mode & (MODE_MANUAL | MODE_BIO))
      out[n++] = constant_flow_frame(s.limited(SET_PULSE_LOW_FLOW));
    out[n++] = mode_frame(MODE_PULSE);
    out[n++] = pulse_frame(s);
  } else if (t.mode_bits == MODE_MANUAL) {
    out[n++] = constant_flow_frame(0);
    out[n++] = mode_frame(MODE_MANUAL);
    out[n++] = mode_frame(MODE_MANUAL);
  } else {
    out[n++] = constant_flow_frame(t.step);
  }
  return n;
}

}  // namespace eheim_protocol
