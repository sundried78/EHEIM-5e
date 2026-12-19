#pragma once

#include "eheim_health.h"
#include "eheim_protocol.h"
#include "esphome/core/component.h"
#include "esphome/core/defines.h"
#include "esphome/core/preferences.h"
#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/button/button.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/text_sensor/text_sensor.h"
#include "esphome/components/uart/uart.h"

#ifdef USE_EHEIM_5E_CONTROLS
#include "eheim_control.h"
#include "esphome/components/datetime/time_entity.h"
#include "esphome/components/number/number.h"
#include "esphome/components/select/select.h"
#include "esphome/components/time/real_time_clock.h"
#endif

namespace esphome::eheim_5e {

namespace proto = ::eheim_protocol;

#ifdef USE_EHEIM_5E_CONTROLS
class SettingTime;
#endif

class Eheim5e : public PollingComponent, public uart::UARTDevice {
 public:
  void setup() override;
  void loop() override;
  void update() override;
  void dump_config() override;

  void set_low_flow_ratio(float ratio) { this->low_flow_ratio_ = ratio; }
  void set_low_flow_delay(uint32_t ms) { this->low_flow_delay_ = ms; }

  void set_start_pump(bool start) { this->start_pump_ = start; }
  // The filter was cleaned: learn a new clean reference (see eheim_health.h).
  void filter_cleaned();
#ifdef USE_EHEIM_5E_DEBUG_SERIAL
  static void write_log(void *self, uint8_t level, const char *tag, const char *message, size_t len);
#endif

  bool is_connected() const { return this->link_up_; }
  // True only when the pump itself reports that no water is moving, not when the link is down.
  bool is_stalled() const { return this->link_up_ && this->stalled_; }

  SUB_SENSOR(flow)
  SUB_SENSOR(flow_target)
  SUB_SENSOR(frequency)
  SUB_SENSOR(frequency_target)
  SUB_SENSOR(current_raw)
  SUB_SENSOR(mode_raw)
  SUB_SENSOR(run_time)
  SUB_SENSOR(service_remaining)
  SUB_SENSOR(control_reserve)
  SUB_SENSOR(clean_frequency)
  SUB_BINARY_SENSOR(connected)
  SUB_BINARY_SENSOR(running)
  SUB_BINARY_SENSOR(low_flow)
  SUB_BINARY_SENSOR(cleaning_needed)
  SUB_BINARY_SENSOR(gas_suspected)
  SUB_TEXT_SENSOR(error)
  SUB_TEXT_SENSOR(pump_type)
  SUB_TEXT_SENSOR(pump_firmware)

#ifdef USE_EHEIM_5E_CONTROLS
 public:
  void set_time(time::RealTimeClock *clock) { this->clock_ = clock; }
  void register_select(proto::Setting s, select::Select *e) { this->selects_[s] = e; }
  void register_number(proto::Setting s, number::Number *e) { this->numbers_[s] = e; }
  void register_time(proto::Setting s, SettingTime *e) { this->times_[s] = e; }
  void change_setting(proto::Setting s, uint16_t value);
  // Back to the defaults in proto::Settings (EHEIM's settings on this filter). Used by the touch key's long press.
  void reset_settings();
  void press_key(uint8_t key);

 protected:
  void setup_controls_();
  void publish_settings_();
  void run_controls_(const proto::PumpData &d);
  void enqueue_(const proto::Frame &frame);
  void send_queued_();

  proto::Settings settings_{};
  ESPPreferenceObject pref_;
  time::RealTimeClock *clock_{nullptr};
  select::Select *selects_[proto::SETTING_COUNT]{};
  number::Number *numbers_[proto::SETTING_COUNT]{};
  SettingTime *times_[proto::SETTING_COUNT]{};
  proto::Frame queue_[proto::MAX_SEQUENCE + 1]{};
  size_t queue_len_{0};
  proto::Target last_target_{0xFFFF, 0};
  uint32_t last_send_{0};
  uint32_t last_attempt_{0};
  uint16_t last_mode_{0};
  uint8_t attempts_{0};
  bool pulse_dirty_{true};
  bool controls_ready_{false};
#endif

 protected:
  void send_(const uint8_t *request, size_t len);
  void request_(uint8_t address, uint8_t command, uint8_t data = 0);
  void handle_frame_();
  void handle_data_(const proto::PumpData &d);
  void handle_link_lost_();
  void update_low_flow_(const proto::PumpData &d);
  void update_health_(const proto::PumpData &d);
  void publish_health_(uint8_t step);
  void publish_error_(const char *text);

  proto::FrameParser parser_;
  proto::Health health_;
  ESPPreferenceObject health_pref_;
  uint32_t last_data_{0};
  uint32_t low_flow_since_{0};
  uint32_t low_flow_delay_{600000};
  float low_flow_ratio_{0.7f};
  uint32_t last_start_{0};
  uint16_t type_{0};
  uint8_t type_requests_{0};
  bool firmware_asked_{false};
  bool start_pump_{true};
  bool start_pending_{true};
  bool ask_type_{true};
  bool link_up_{false};
  bool stalled_{false};
  bool low_flow_pending_{false};
  bool rejected_{false};
};

#ifdef USE_EHEIM_5E_CONTROLS
class SettingSelect : public select::Select, public Parented<Eheim5e> {
 public:
  explicit SettingSelect(proto::Setting setting) : setting_(setting) {}

 protected:
  void control(size_t index) override { this->parent_->change_setting(this->setting_, index); }
  proto::Setting setting_;
};

class SettingNumber : public number::Number, public Parented<Eheim5e> {
 public:
  explicit SettingNumber(proto::Setting setting) : setting_(setting) {}

 protected:
  void control(float value) override { this->parent_->change_setting(this->setting_, static_cast<uint16_t>(value)); }
  proto::Setting setting_;
};

class SettingTime : public datetime::TimeEntity, public Parented<Eheim5e> {
 public:
  explicit SettingTime(proto::Setting setting) : setting_(setting) {}
  void show(uint16_t minutes) {
    this->hour_ = minutes / 60;
    this->minute_ = minutes % 60;
    this->second_ = 0;
    this->publish_state();
  }

 protected:
  void control(const datetime::TimeCall &call) override {
    this->parent_->change_setting(this->setting_,
                                  call.get_hour().value_or(this->hour_) * 60 + call.get_minute().value_or(this->minute_));
  }
  proto::Setting setting_;
};

#endif

class CleanedButton : public button::Button, public Parented<Eheim5e> {
 protected:
  void press_action() override { this->parent_->filter_cleaned(); }
};

#ifdef USE_EHEIM_5E_CONTROLS
class KeyButton : public button::Button, public Parented<Eheim5e> {
 public:
  explicit KeyButton(uint8_t key) : key_(key) {}

 protected:
  void press_action() override { this->parent_->press_key(this->key_); }
  uint8_t key_;
};
#endif

}  // namespace esphome::eheim_5e
