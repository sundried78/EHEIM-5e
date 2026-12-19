#include "eheim_5e.h"

#include <cmath>

#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#ifdef USE_EHEIM_5E_DEBUG_SERIAL
#include "esphome/components/logger/logger.h"
#endif

namespace esphome::eheim_5e {

static const char *const TAG = "eheim_5e";
static constexpr uint32_t LINK_TIMEOUT_MS = 30000;
static constexpr uint32_t START_INTERVAL_MS = 10000;
static constexpr uint8_t MAX_TYPE_REQUESTS = 3;
static constexpr uint32_t HEALTH_PREF_KEY = 0x5E600703;

// The 5e 600T is sold as type 2178, but reports 78 over its websocket (like the 700 / 3e type 2078).
static bool is_supported(uint16_t type) { return type == 2078 || type == 2178; }

static const char *error_text(proto::PumpError error) {
  switch (error) {
    case proto::PumpError::NONE:
      return "OK";
    case proto::PumpError::ROTOR:
      return "Rotor";
    case proto::PumpError::AIR:
      return "Luft";
    case proto::PumpError::TEMPERATURE:
      return "Temperatur";
    default:
      return "Unbekannt";
  }
}

void Eheim5e::setup() {
#ifdef USE_EHEIM_5E_DEBUG_SERIAL
  logger::global_logger->add_log_callback(this, &Eheim5e::write_log);
#endif
  if (this->connected_binary_sensor_ != nullptr)
    this->connected_binary_sensor_->publish_initial_state(false);
  this->health_pref_ = global_preferences->make_preference<proto::HealthReference>(HEALTH_PREF_KEY, true);
  proto::HealthReference ref;
  if (this->health_pref_.load(&ref))
    this->health_.set_reference(ref);
  for (auto *b : {this->cleaning_needed_binary_sensor_, this->gas_suspected_binary_sensor_}) {
    if (b != nullptr)
      b->publish_initial_state(false);
  }
#ifdef USE_EHEIM_5E_CONTROLS
  this->setup_controls_();
#endif
}

void Eheim5e::dump_config() {
  ESP_LOGCONFIG(TAG, "EHEIM professionel 5e:");
#ifdef USE_EHEIM_5E_CONTROLS
  ESP_LOGCONFIG(TAG, "  Controls: enabled");
#else
  ESP_LOGCONFIG(TAG, "  Controls: not compiled in (read-only)");
#endif
  ESP_LOGCONFIG(TAG, "  Start pump: %s", YESNO(this->start_pump_));
  ESP_LOGCONFIG(TAG, "  Clean filter: %.1f Hz for 400 l/h%s", this->health_.clean_frequency(0),
                (this->health_.reference().learned & 1) ? " (learned)" : " (default)");
#ifdef USE_EHEIM_5E_DEBUG_SERIAL
  ESP_LOGW(TAG, "  Debug text goes out on the pump line: for a bench board only, never in the filter");
#endif
  LOG_UPDATE_INTERVAL(this);
}

#ifdef USE_EHEIM_5E_DEBUG_SERIAL
// Runs inside the logger, so it must not log itself.
void Eheim5e::write_log(void *self, uint8_t, const char *, const char *message, size_t len) {
  auto *uart = static_cast<Eheim5e *>(self);
  uart->write_array(reinterpret_cast<const uint8_t *>(message), len);
  uart->write_byte('\n');
}
#endif

void Eheim5e::send_(const uint8_t *request, size_t len) {
  this->parser_.reset();
  this->parser_.expect_echo(request, len);
  this->write_array(request, len);
  this->write_byte(0);
}

void Eheim5e::request_(uint8_t address, uint8_t command, uint8_t data) {
  uint8_t request[proto::REQUEST_LEN];
  proto::build_request(request, address, command, data);
  this->send_(request, request[2]);
}

void Eheim5e::update() {
  if (this->link_up_ && millis() - this->last_data_ > LINK_TIMEOUT_MS) {
    this->handle_link_lost_();
  }
#ifdef USE_EHEIM_5E_CONTROLS
  if (this->queue_len_ > 0)
    return;  // commands go first, polling resumes when the queue is empty
#endif
  // One request per cycle, in the order stock uses. Stock never asks for the type, so the pump may not answer that:
  // it's asked a few times between data polls and nothing waits for it.
  if (!this->firmware_asked_) {
    this->firmware_asked_ = true;  // informational, so once is enough
    this->request_(proto::ADDR_ANY, proto::CMD_GET_FIRMWARE);
  } else if (this->start_pending_ && this->start_pump_ &&
             (this->last_start_ == 0 || millis() - this->last_start_ >= START_INTERVAL_MS)) {
    this->start_pending_ = false;
    this->last_start_ = millis();
    ESP_LOGI(TAG, "Starting the pump");
    this->request_(proto::ADDR_PUMP, proto::CMD_PUMP_ON, 1);
  } else if (this->ask_type_ && this->link_up_ && this->type_ == 0 && this->type_requests_ < MAX_TYPE_REQUESTS) {
    this->ask_type_ = false;
    this->type_requests_++;
    this->request_(proto::ADDR_PUMP, proto::CMD_GET_TYPE);
  } else {
    this->ask_type_ = true;
    this->request_(proto::ADDR_PUMP, proto::CMD_GET_DATA);
  }
}

// Home Assistant must not keep showing the last good flow when the pump controller stops answering.
void Eheim5e::handle_link_lost_() {
  ESP_LOGW(TAG, "No data from the pump controller for %u s", (unsigned) (LINK_TIMEOUT_MS / 1000));
  this->link_up_ = false;
  this->low_flow_pending_ = false;
  this->health_.pause();
  for (auto *s : {this->flow_sensor_, this->flow_target_sensor_, this->frequency_sensor_,
                  this->frequency_target_sensor_, this->current_raw_sensor_, this->mode_raw_sensor_,
                  this->control_reserve_sensor_}) {
    if (s != nullptr)
      s->publish_state(NAN);
  }
  for (auto *b : {this->running_binary_sensor_, this->low_flow_binary_sensor_}) {
    if (b != nullptr)
      b->invalidate_state();
  }
  this->publish_error_("Keine Verbindung");
  if (this->connected_binary_sensor_ != nullptr)
    this->connected_binary_sensor_->publish_state(false);
}

void Eheim5e::publish_error_(const char *text) {
  if (this->error_text_sensor_ != nullptr && (!this->error_text_sensor_->has_state() || this->error_text_sensor_->state != text))
    this->error_text_sensor_->publish_state(text);
}

void Eheim5e::loop() {
#ifdef USE_EHEIM_5E_CONTROLS
  this->send_queued_();
#endif
  uint8_t byte;
  while (this->available() && this->read_byte(&byte)) {
    if (this->parser_.feed(byte))
      this->handle_frame_();
  }
}

void Eheim5e::handle_frame_() {
  const uint8_t *f = this->parser_.frame();
  const size_t len = this->parser_.size();
  ESP_LOGD(TAG, "Answer: cmd 0x%02X, %u bytes", f[3], (unsigned) len);

  proto::PumpData data;
  if (this->parser_.pump_data(&data)) {
    this->handle_data_(data);
  } else if (f[3] == proto::RSP_ACK && len >= 6 && f[4] == proto::CMD_GET_TYPE) {
    this->type_ = 2000 + f[5];
    ESP_LOGI(TAG, "Pump type %u", this->type_);
    if (!is_supported(this->type_))
      ESP_LOGW(TAG, "Not a 600T; the flow table doesn't fit this pump, so it won't be controlled");
    if (this->pump_type_text_sensor_ != nullptr)
      this->pump_type_text_sensor_->publish_state(to_string(this->type_));
#ifdef USE_EHEIM_5E_CONTROLS
  } else if (f[3] == proto::RSP_ACK && len >= 5 && f[4] == proto::CMD_SET_PULSE) {
    this->pulse_dirty_ = false;
#endif
  } else if (f[3] == proto::RSP_FIRMWARE && len >= 6) {
    if (this->pump_firmware_text_sensor_ != nullptr)
      this->pump_firmware_text_sensor_->publish_state(to_string(f[4]) + "." + to_string(f[5]));
  }
}

void Eheim5e::handle_data_(const proto::PumpData &d) {
  this->last_data_ = millis();
  if (!this->link_up_) {
    this->link_up_ = true;
    if (this->connected_binary_sensor_ != nullptr)
      this->connected_binary_sensor_->publish_state(true);
  }

  const auto publish = [](sensor::Sensor *s, float value) {
    if (s != nullptr)
      s->publish_state(value);
  };
  this->start_pending_ = d.pump_on == 0 && proto::error_from_mode(d.mode) == proto::PumpError::NONE;
  publish(this->flow_sensor_, proto::measured_flow(d));
  publish(this->flow_target_sensor_, proto::target_flow(d.step));
  publish(this->frequency_sensor_, d.frequency / 100.0f);
  publish(this->frequency_target_sensor_, d.frequency_target / 100.0f);
  publish(this->current_raw_sensor_, d.current);
  publish(this->mode_raw_sensor_, d.mode);
  publish(this->run_time_sensor_, d.run_time_min / 60.0f);
  publish(this->service_remaining_sensor_, d.service_hours_left);

  if (this->running_binary_sensor_ != nullptr)
    this->running_binary_sensor_->publish_state(d.pump_on != 0);
  const proto::PumpError error = proto::error_from_mode(d.mode);
  this->stalled_ = error != proto::PumpError::NONE || d.pump_on == 0 || d.flow_raw <= 0;
#ifdef USE_EHEIM_5E_CONTROLS
  this->run_controls_(d);
#endif
  this->publish_error_(error == proto::PumpError::NONE && this->rejected_ ? "Befehl nicht übernommen" : error_text(error));
  this->update_low_flow_(d);
  this->update_health_(d);
}

void Eheim5e::update_low_flow_(const proto::PumpData &d) {
  if (this->low_flow_binary_sensor_ == nullptr)
    return;
  const uint16_t target = proto::target_flow(d.step);
  const bool low = target > 0 && proto::measured_flow(d) < target * this->low_flow_ratio_;
  if (!low) {
    this->low_flow_pending_ = false;
    this->low_flow_binary_sensor_->publish_state(false);
    return;
  }
  if (!this->low_flow_pending_) {
    this->low_flow_pending_ = true;
    this->low_flow_since_ = millis();
  }
  if (millis() - this->low_flow_since_ >= this->low_flow_delay_)
    this->low_flow_binary_sensor_->publish_state(true);
}

// Only while the pump runs normally: on, no error, not in its start-up phase (mode 0x2001 / 0x6001).
void Eheim5e::update_health_(const proto::PumpData &d) {
  const float target = proto::target_flow(d.step);
  if (d.pump_on != 0 && (d.mode & 0xFF00) == 0 && d.frequency > 0 && d.flow_raw > 0 && target > 0) {
    if (this->health_.add(millis(), proto::measured_flow(d), d.frequency / 100.0f, d.step, target)) {
      this->health_pref_.save(&this->health_.reference());
      ESP_LOGI(TAG, "Clean filter: learned %.1f Hz for %.0f l/h", this->health_.clean_frequency(d.step), target);
    }
  } else {
    this->health_.pause();
  }
  this->publish_health_(d.step);
}

void Eheim5e::publish_health_(uint8_t step) {
  if (this->control_reserve_sensor_ != nullptr)
    this->control_reserve_sensor_->publish_state(this->health_.reserve(step));
  if (this->clean_frequency_sensor_ != nullptr) {
    const float clean = this->health_.clean_frequency(step);
    if (!this->clean_frequency_sensor_->has_state() || this->clean_frequency_sensor_->state != clean)
      this->clean_frequency_sensor_->publish_state(clean);
  }
  if (this->cleaning_needed_binary_sensor_ != nullptr)
    this->cleaning_needed_binary_sensor_->publish_state(this->health_.cleaning_needed());
  if (this->gas_suspected_binary_sensor_ != nullptr)
    this->gas_suspected_binary_sensor_->publish_state(this->health_.gas_suspected());
}

void Eheim5e::filter_cleaned() {
  ESP_LOGI(TAG, "Filter cleaned: relearning the clean frequencies (30 min to settle, then a full hour per step)");
  this->health_.cleaned(millis());
  this->health_pref_.save(&this->health_.reference());
  if (this->control_reserve_sensor_ != nullptr)
    this->control_reserve_sensor_->publish_state(NAN);
  for (auto *b : {this->cleaning_needed_binary_sensor_, this->gas_suspected_binary_sensor_}) {
    if (b != nullptr)
      b->publish_state(false);
  }
}

#ifdef USE_EHEIM_5E_CONTROLS
static constexpr uint32_t PREF_KEY = 0x5E600701;
static constexpr uint32_t COMMAND_SPACING_MS = 500;
static constexpr uint32_t RETRY_MS = 20000;
static constexpr uint32_t GIVE_UP_MS = 3600000;
static constexpr uint8_t MAX_ATTEMPTS = 3;

void Eheim5e::setup_controls_() {
  this->pref_ = global_preferences->make_preference<proto::Settings>(PREF_KEY, true);
  this->controls_ready_ = true;
  proto::Settings stored;
  if (this->pref_.load(&stored) && stored.all_valid())
    this->settings_ = stored;
  this->publish_settings_();
}

void Eheim5e::publish_settings_() {
  for (uint8_t i = 0; i < proto::SETTING_COUNT; i++) {
    const uint16_t value = this->settings_.v[i];
    if (this->selects_[i] != nullptr)
      this->selects_[i]->publish_state(static_cast<size_t>(value));
    if (this->numbers_[i] != nullptr)
      this->numbers_[i]->publish_state(value);
    if (this->times_[i] != nullptr)
      this->times_[i]->show(value);
  }
}

void Eheim5e::change_setting(proto::Setting setting, uint16_t value) {
  if (!this->settings_.set(setting, value)) {
    ESP_LOGW(TAG, "Setting %u: %u is out of range", setting, value);
    return;
  }
  this->pref_.save(&this->settings_);
  this->pulse_dirty_ = true;
  this->attempts_ = 0;
  this->publish_settings_();
}

void Eheim5e::reset_settings() {
  if (!this->controls_ready_) {
    ESP_LOGW(TAG, "No settings to restore: controls are off");
    return;
  }
  ESP_LOGI(TAG, "Restoring the default settings");
  this->settings_ = proto::Settings();
  this->pref_.save(&this->settings_);
  this->pulse_dirty_ = true;
  this->attempts_ = 0;
  this->publish_settings_();
}

void Eheim5e::press_key(uint8_t key) {
  if (!this->link_up_ || !(this->last_mode_ & proto::MODE_MANUAL)) {
    ESP_LOGW(TAG, "The +/- buttons only work in manual mode");
    return;
  }
  this->enqueue_(proto::key_frame(key));
}

// Commands are sent only when the pump isn't already doing what it should. Whether the pump stores them
// in EEPROM is unknown, so unanswered commands are retried a few times and then only once an hour.
void Eheim5e::run_controls_(const proto::PumpData &d) {
  this->last_mode_ = d.mode;
  // No answer after a few requests counts as a 600T, because this configuration is only for that filter.
  const bool type_ok = this->type_ == 0 ? this->type_requests_ >= MAX_TYPE_REQUESTS : is_supported(this->type_);
  if (!type_ok || this->queue_len_ > 0)
    return;
  if (proto::error_from_mode(d.mode) != proto::PumpError::NONE || (d.mode & 0xF000) != 0)
    return;  // fault or calibration: leave the pump alone

  int minute = -1;
  if (this->clock_ != nullptr) {
    const ESPTime now = this->clock_->now();
    if (now.is_valid())
      minute = now.hour * 60 + now.minute;
  }
  const proto::Target target = proto::target_for(this->settings_, minute);
  const bool pulse_pending = target.mode_bits == proto::MODE_PULSE && this->pulse_dirty_;
  if (proto::reached(d, target) && !pulse_pending) {
    this->attempts_ = 0;
    this->rejected_ = false;
    this->last_target_ = target;
    return;
  }
  if (!(target == this->last_target_)) {
    this->last_target_ = target;
    this->attempts_ = 0;
  }
  const uint32_t now = millis();
  if (this->attempts_ > 0 && now - this->last_attempt_ < RETRY_MS)
    return;
  if (this->attempts_ >= MAX_ATTEMPTS) {
    if (!this->rejected_)
      ESP_LOGW(TAG, "The pump doesn't follow the command, next try in an hour");
    this->rejected_ = true;
    if (now - this->last_attempt_ < GIVE_UP_MS)
      return;
    this->attempts_ = 0;
  }
  this->attempts_++;
  this->last_attempt_ = now;
  ESP_LOGI(TAG, "Commanding mode 0x%02X, step %u", target.mode_bits, target.step);
  proto::Frame frames[proto::MAX_SEQUENCE];
  const size_t count = proto::build_sequence(this->settings_, target, d.mode, frames);
  for (size_t i = 0; i < count; i++)
    this->enqueue_(frames[i]);
}

void Eheim5e::enqueue_(const proto::Frame &frame) {
  if (this->queue_len_ < sizeof(this->queue_) / sizeof(this->queue_[0]))
    this->queue_[this->queue_len_++] = frame;
}

void Eheim5e::send_queued_() {
  if (this->queue_len_ == 0 || millis() - this->last_send_ < COMMAND_SPACING_MS)
    return;
  this->last_send_ = millis();
  this->send_(this->queue_[0].data, this->queue_[0].len);
  this->queue_len_--;
  for (size_t i = 0; i < this->queue_len_; i++)
    this->queue_[i] = this->queue_[i + 1];
}
#endif

}  // namespace esphome::eheim_5e
