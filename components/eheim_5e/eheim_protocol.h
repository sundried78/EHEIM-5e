#pragma once
// EHEIM pump head protocol (professionel 3e, carried over to the 5e's pump PIC).
//
// Frame: 0x55 | address | total length | command | data...   115200 8N1, no checksum.
// Protocol notes: github.com/apocalipse2701/eheim-3e-esphome (MIT), tested there on a 3e 2076.
// On the 5e only the field list, flow table and flow formula are confirmed so far, not the wire
// format. No ESPHome dependencies, so tests/test_protocol.cpp runs on a PC.

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace eheim_protocol {

static constexpr uint8_t START = 0x55;
static constexpr uint8_t ADDR_PUMP = 0x60;
static constexpr uint8_t ADDR_ANY = 0xFF;

static constexpr uint8_t CMD_GET_FIRMWARE = 0x01;
static constexpr uint8_t CMD_GET_DATA = 0x13;
static constexpr uint8_t CMD_GET_TYPE = 0x16;
static constexpr uint8_t CMD_PUMP_ON = 0x20;  // 5e only. Meaning inferred: stock sends it whenever the pump is off
static constexpr uint8_t CMD_KEY = 0x22;
static constexpr uint8_t CMD_SET_MODE = 0x24;
static constexpr uint8_t CMD_SET_PULSE = 0x25;
static constexpr uint8_t CMD_SET_CONSTANT_FLOW = 0x28;

static constexpr uint8_t KEY_UP = 0x02;
static constexpr uint8_t KEY_DOWN = 0x04;

static constexpr uint16_t MODE_BIO = 0x0004;
static constexpr uint16_t MODE_PULSE = 0x0008;
static constexpr uint16_t MODE_MANUAL = 0x0010;

static constexpr uint8_t RSP_DATA = 0x10;
static constexpr uint8_t RSP_ACK = 0x90;
static constexpr uint8_t RSP_FIRMWARE = 0xFF;

static constexpr size_t REQUEST_LEN = 5;  // stock follows every frame with one extra 00, see Eheim5e::send_
static constexpr size_t MAX_REQUEST = 16;
static constexpr size_t HEADER_LEN = 4;
static constexpr size_t MAX_FRAME = 64;
static constexpr uint8_t MAX_STEP = 14;

enum class PumpError : uint8_t { NONE, ROTOR, AIR, TEMPERATURE, UNKNOWN };

#pragma pack(push, 1)
struct PumpData {
  int16_t frequency, frequency_target, current, peak_current, calc_current, flow_factor, flow_raw;
  uint8_t speed, direction, pulse_width, pump_on, key_state, sensor;
  int16_t led;
  uint16_t mode;
  uint8_t menu_mode, status, step, flow_diff;
  int16_t reg_flow_target, reg_freq_calc, reg_freq_set, flow_hour, flow_day, angle;
  int32_t run_time_min, since_service_min;
  int16_t service_hours_left;
  uint8_t service_months;
};
#pragma pack(pop)
static_assert(sizeof(PumpData) == 51, "PumpData must match the 51-byte block on the wire");

// l/h per step 0..14, pump type 2078 (600T and 700). The 5e 600T shows the same values.
static constexpr uint16_t FLOW_2078[MAX_STEP + 1] = {400, 470, 540, 600, 650,  700,  745, 785,
                                                     825, 865, 905, 945, 985, 1025, 1065};

inline uint16_t target_flow(uint8_t step) { return step <= MAX_STEP ? FLOW_2078[step] : 0; }
inline float measured_flow(const PumpData &d) { return d.flow_raw * 0.6f; }

// Error values as the 5e's own web app reads them (mode & 0x0F00).
inline PumpError error_from_mode(uint16_t mode) {
  switch (mode & 0x0F00) {
    case 0x0000:
      return PumpError::NONE;
    case 0x0200:
      return PumpError::ROTOR;
    case 0x0300:
      return PumpError::AIR;
    case 0x0500:
      return PumpError::TEMPERATURE;
    default:
      return PumpError::UNKNOWN;
  }
}

inline void build_request(uint8_t *out, uint8_t address, uint8_t command, uint8_t data = 0) {
  out[0] = START;
  out[1] = address;
  out[2] = command == CMD_GET_FIRMWARE ? 4 : REQUEST_LEN;  // as stock 1.0.32 sends it
  out[3] = command;
  out[4] = data;
}

// Byte-wise frame parser. Resynchronises on garbage and drops the echo of our own request.
class FrameParser {
 public:
  void expect_echo(const uint8_t *request, size_t len = REQUEST_LEN) {
    if (len > MAX_REQUEST)
      return;
    memcpy(this->echo_, request, len);
    this->echo_len_ = len;
  }
  void reset() { this->len_ = 0; }

  // Returns true when a complete frame that isn't our echo is available in frame()/size().
  bool feed(uint8_t byte) {
    if (this->complete_) {
      this->len_ = 0;
      this->complete_ = false;
    }
    this->buf_[this->len_++] = byte;
    while (this->len_ > 0 && !this->valid_prefix_())
      memmove(this->buf_, this->buf_ + 1, --this->len_);
    if (this->len_ < 3 || this->len_ < this->buf_[2])
      return false;
    this->complete_ = true;
    if (this->echo_len_ > 0 && this->len_ == this->echo_len_ && memcmp(this->buf_, this->echo_, this->len_) == 0) {
      this->echo_len_ = 0;
      return false;
    }
    return true;
  }

  const uint8_t *frame() const { return this->buf_; }
  size_t size() const { return this->len_; }
  uint8_t command() const { return this->buf_[3]; }

  bool pump_data(PumpData *out) const {
    if (this->command() != RSP_DATA || this->len_ < HEADER_LEN + sizeof(PumpData))
      return false;
    memcpy(out, this->buf_ + HEADER_LEN, sizeof(PumpData));
    return true;
  }

 protected:
  bool valid_prefix_() const {
    if (this->buf_[0] != START)
      return false;
    if (this->len_ > 1 && this->buf_[1] != ADDR_PUMP && this->buf_[1] != ADDR_ANY)
      return false;
    return this->len_ <= 2 || (this->buf_[2] > HEADER_LEN - 1 && this->buf_[2] <= MAX_FRAME);
  }

  uint8_t buf_[MAX_FRAME]{};
  uint8_t echo_[MAX_REQUEST]{};
  size_t echo_len_{0};
  size_t len_{0};
  bool complete_{false};
};

}  // namespace eheim_protocol
