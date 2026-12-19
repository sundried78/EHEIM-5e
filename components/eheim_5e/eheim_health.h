#pragma once
// Filter condition from the pump's own data, instead of its service-hours field (which doesn't count down).
//
// The 5e has no flow sensor: the pump controller estimates flow from the motor. In the regulated modes it raises the
// motor frequency until the estimate matches the target. A clogging filter, or gas in the pump head, lowers the flow
// per revolution, so the pump needs more speed for the same flow. So for each flow step the frequency a clean filter
// needs is the reference:
//   - needed frequency: what the pump runs at to hold the target (extrapolated when it can't reach it)
//   - condition = clean frequency / needed frequency (1 = clean), smoothed; independent of the target
//   - control reserve: how far the needed frequency is from full speed, relative to the clean filter
//     (100 % = clean, 0 % = the target needs full speed or more)
//   - cleaning needed: no reserve left for hours
//   - gas suspected: the condition fell by a third or more within a few hours (dirt builds up over weeks)
// The clean frequency is learned per step: after "cleaning done" the first full hour at each step (after 30 min to
// settle) becomes its reference, and any later hour that holds the target at a lower frequency improves it. Steps not
// seen yet are scaled from the nearest learned one along a default curve.
// No ESPHome dependencies, so tests/test_health.cpp runs it on a PC.

#include <cmath>
#include <cstdint>
#include <initializer_list>

namespace eheim_protocol {

static constexpr int HEALTH_STEPS = 15;

struct HealthConfig {
  float max_frequency = 75.0f;   // Hz the 5e's pump runs at when it can't reach its target
  float default_offset = 30.0f;  // default clean curve: f = offset + flow / slope (5e 600T: 400 l/h at ~47 Hz,
  float default_slope = 23.75f;  //   1065 l/h at 75 Hz from EHEIM's flow table)
  float held = 0.97f;            // flow at least this share of the target = target held
  uint32_t settle_ms = 1800000;  // after "cleaning done": wait for air to leave and the pump to settle
  uint32_t cleaning_delay_ms = 21600000;  // no reserve for this long = cleaning needed
  uint32_t cleaning_clear_ms = 3600000;   // reserve back above 50 % for this long clears it
  float gas_drop = 1.0f / 3.0f;           // share of the condition lost within the last hours that counts as gas
  uint32_t smoothing_ms = 900000;         // time constant of the smoothed condition
};

// What is saved across restarts.
struct HealthReference {
  float clean[HEALTH_STEPS];
  uint16_t learned;  // bit per step
  uint16_t relearn;  // bit per step: take the next full hour as is (set by "cleaning done")
};

class Health {
 public:
  static constexpr int HOURS = 6;
  static constexpr uint32_t HOUR_MS = 3600000;

  explicit Health(const HealthConfig &cfg = HealthConfig()) : cfg_(cfg) {}

  const HealthReference &reference() const { return this->ref_; }
  void set_reference(const HealthReference &ref) {
    for (float f : ref.clean) {
      if (!std::isfinite(f) || f < 0 || f > 200)
        return;
    }
    this->ref_ = ref;
  }

  bool cleaning_needed() const { return this->cleaning_needed_; }
  bool gas_suspected() const { return this->gas_; }
  bool settling(uint32_t now) const { return this->settling_ && now - this->cleaned_at_ < this->cfg_.settle_ms; }
  // Smoothed condition, 1 = clean. NAN until there is data.
  float condition() const { return this->have_avg_ ? this->avg_ : NAN; }

  // Frequency a clean filter needs for this flow step.
  float clean_frequency(uint8_t step) const {
    if (step >= HEALTH_STEPS)
      return NAN;
    if (this->ref_.learned & (1u << step))
      return this->ref_.clean[step];
    // Nearest learned step, scaled along the default curve.
    for (int d = 1; d < HEALTH_STEPS; d++) {
      for (int s : {step - d, step + d}) {
        if (s >= 0 && s < HEALTH_STEPS && (this->ref_.learned & (1u << s)))
          return this->ref_.clean[s] * this->default_(step) / this->default_(s);
      }
    }
    return this->default_(step);
  }

  // Percent, NAN when unknown or when even a clean filter can't reach the target.
  float reserve(uint8_t step) const {
    const float clean = this->clean_frequency(step);
    if (!this->have_avg_ || this->avg_ <= 0 || !(clean < this->cfg_.max_frequency))
      return NAN;
    const float needed = clean / this->avg_;
    const float r = (this->cfg_.max_frequency - needed) / (this->cfg_.max_frequency - clean) * 100.0f;
    return r < 0 ? 0 : (r > 100 ? 100 : r);
  }

  // The filter was cleaned: forget the warnings and history, relearn every step.
  void cleaned(uint32_t now) {
    this->ref_.relearn = (1u << HEALTH_STEPS) - 1;
    this->settling_ = true;
    this->cleaned_at_ = now;
    this->cleaning_needed_ = this->gas_ = false;
    this->hours_n_ = 0;
    this->have_avg_ = false;
    this->hour_n_ = this->step_n_ = 0;
    this->low_ = this->ok_ = false;
  }

  // Link lost or pump not in normal operation: the next data starts a fresh average.
  void pause() {
    this->have_avg_ = false;
    this->step_n_ = 0;
  }

  // One data block while the pump runs normally (on, no error, not starting up).
  // Returns true when the reference changed and should be saved.
  bool add(uint32_t now, float flow, float frequency, uint8_t step, float target) {
    if (flow <= 0 || frequency <= 0 || target <= 0 || step >= HEALTH_STEPS)
      return false;
    const bool held = flow >= target * this->cfg_.held;
    const float needed = frequency * target / flow;
    const float c = this->clean_frequency(step) / needed;
    if (!this->have_avg_) {
      this->avg_ = c;
      this->have_avg_ = true;
    } else {
      const float dt = static_cast<float>(now - this->last_);
      this->avg_ += (c - this->avg_) * dt / (this->cfg_.smoothing_ms + dt);
    }
    this->last_ = now;

    bool changed = this->learn_(now, frequency, step, held);
    this->hourly_(now, c);
    this->check_cleaning_(now, step);
    return changed;
  }

 protected:
  float default_(int step) const {
    static constexpr uint16_t FLOW[HEALTH_STEPS] = {400, 470, 540, 600, 650, 700, 745, 785,
                                                    825, 865, 905, 945, 985, 1025, 1065};
    return this->cfg_.default_offset + FLOW[step] / this->cfg_.default_slope;
  }

  // A full hour holding the same step gives that step's frequency.
  bool learn_(uint32_t now, float frequency, uint8_t step, bool held) {
    if (this->settling(now)) {
      this->step_n_ = 0;
      return false;
    }
    this->settling_ = false;
    if (!held || (this->step_n_ > 0 && step != this->step_)) {
      this->step_n_ = 0;
      if (!held)
        return false;
    }
    if (this->step_n_ == 0) {
      this->step_ = step;
      this->step_start_ = now;
      this->step_sum_ = 0;
    }
    this->step_sum_ += frequency;
    this->step_n_++;
    if (now - this->step_start_ < HOUR_MS)
      return false;
    const float hour = this->step_sum_ / this->step_n_;
    this->step_n_ = 0;
    const uint16_t bit = 1u << step;
    if ((this->ref_.relearn & bit) || hour < this->clean_frequency(step) * 0.98f) {
      this->ref_.clean[step] = hour;
      this->ref_.learned |= bit;
      this->ref_.relearn &= ~bit;
      return true;
    }
    return false;
  }

  void hourly_(uint32_t now, float c) {
    if (this->hour_n_ == 0) {
      this->hour_start_ = now;
      this->hour_sum_ = 0;
    }
    this->hour_sum_ += c;
    this->hour_n_++;
    if (now - this->hour_start_ >= HOUR_MS) {
      this->hours_[this->hours_next_] = this->hour_sum_ / this->hour_n_;
      this->hours_next_ = (this->hours_next_ + 1) % HOURS;
      if (this->hours_n_ < HOURS)
        this->hours_n_++;
      this->hour_n_ = 0;
    }
    if (this->hours_n_ == 0)
      return;
    float best = 0;
    for (int i = 0; i < this->hours_n_; i++)
      best = this->hours_[i] > best ? this->hours_[i] : best;
    if (!this->gas_ && this->avg_ < best * (1.0f - this->cfg_.gas_drop)) {
      this->gas_ = true;
      this->gas_ref_ = best;
    } else if (this->gas_ && this->avg_ >= this->gas_ref_ * 0.85f) {
      this->gas_ = false;
    }
  }

  void check_cleaning_(uint32_t now, uint8_t step) {
    const float r = this->reserve(step);
    const bool low = !std::isnan(r) && r <= 0.5f;
    const bool ok = !std::isnan(r) && r >= 50.0f;
    if (low != this->low_) {
      this->low_ = low;
      this->low_since_ = now;
    }
    if (ok != this->ok_) {
      this->ok_ = ok;
      this->ok_since_ = now;
    }
    if (this->low_ && now - this->low_since_ >= this->cfg_.cleaning_delay_ms)
      this->cleaning_needed_ = true;
    if (this->ok_ && now - this->ok_since_ >= this->cfg_.cleaning_clear_ms)
      this->cleaning_needed_ = false;
  }

  HealthConfig cfg_;
  HealthReference ref_{{}, 0, 0};
  float avg_{0};
  uint32_t last_{0};
  bool have_avg_{false};
  bool settling_{false};
  uint32_t cleaned_at_{0};
  uint8_t step_{0};
  uint32_t step_start_{0}, step_n_{0};
  float step_sum_{0};
  float hour_sum_{0};
  uint32_t hour_n_{0}, hour_start_{0};
  float hours_[HOURS]{};
  int hours_n_{0}, hours_next_{0};
  bool gas_{false};
  float gas_ref_{0};
  bool low_{false}, ok_{false};
  uint32_t low_since_{0}, ok_since_{0};
  bool cleaning_needed_{false};
};

}  // namespace eheim_protocol
