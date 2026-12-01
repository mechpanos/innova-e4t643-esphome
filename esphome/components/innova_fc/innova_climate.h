// innova_climate.h - the Home Assistant climate entity for the fan coil.
//
// It READS from the Tracker (fancoil_decode.h): room temperature, setpoint, fan speed, symbols, unit on/off.
// It WRITES through the controller (fancoil_ctl.h), which presses keys with the transmitter (fancoil_tx.h) and releases
// each one as soon as the board reacts. The entity always shows what the BOARD says; while a command is being carried
// out it shows that command's target.
//
// Modes: off, heat, cool, heat_cool (= "automatic changeover", shown only; it cannot be set from here).
// Fan modes: auto, quiet (= night), low, high.
// Seen working on one unit (1 Dec 2026): target temperature, off, heat (switching on), the four fan modes.
// NOT tried: switching between heat and cool. See fancoil_ctl.h and docs/PROTOCOL.md section 15.
#pragma once
#include <cmath>
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include "esphome/components/climate/climate.h"
#include "fancoil_decode.h"
#include "fancoil_tx.h"
#include "fancoil_ctl.h"

namespace esphome {
namespace innova_fc {

class InnovaClimate : public climate::Climate, public Component {
 public:
  float get_setup_priority() const override { return setup_priority::LATE; }

  void setup() override {
    auto restore = this->restore_state_();
    if (restore.has_value()) {
      // Only the target and the mode are restored, as "last known"; whatever the board says replaces them.
      if (!std::isnan(restore->target_temperature)) this->target_temperature = restore->target_temperature;
      if (restore->mode == climate::CLIMATE_MODE_COOL || restore->mode == climate::CLIMATE_MODE_HEAT) this->last_on_mode_ = restore->mode;
    }
    this->mode = climate::CLIMATE_MODE_OFF;
    this->action = climate::CLIMATE_ACTION_OFF;
  }

  climate::ClimateTraits traits() override {
    climate::ClimateTraits t;
    t.add_feature_flags(climate::CLIMATE_SUPPORTS_CURRENT_TEMPERATURE | climate::CLIMATE_SUPPORTS_ACTION);
    t.add_supported_mode(climate::CLIMATE_MODE_OFF);
    t.add_supported_mode(climate::CLIMATE_MODE_HEAT);
    t.add_supported_mode(climate::CLIMATE_MODE_COOL);
    t.add_supported_mode(climate::CLIMATE_MODE_HEAT_COOL);
    t.add_supported_fan_mode(climate::CLIMATE_FAN_AUTO);
    t.add_supported_fan_mode(climate::CLIMATE_FAN_QUIET);
    t.add_supported_fan_mode(climate::CLIMATE_FAN_LOW);
    t.add_supported_fan_mode(climate::CLIMATE_FAN_HIGH);
    t.set_visual_min_temperature(16);
    t.set_visual_max_temperature(30);
    t.set_visual_target_temperature_step(1);
    t.set_visual_current_temperature_step(0.1);
    return t;
  }

  void control(const climate::ClimateCall &call) override {
    auto &c = fancoil_ctl::ctl();
    auto &t = fancoil::tracker();
    const uint32_t now = millis();
    auto m = call.get_mode();
    if (m.has_value()) {
      if (*m == climate::CLIMATE_MODE_OFF) {
        c.set_power(false, now);
      } else if (*m == climate::CLIMATE_MODE_HEAT || *m == climate::CLIMATE_MODE_COOL) {
        c.set_power(true, now);
        // A change between heat and cool only when we KNOW the board is in the other one (its symbol has been seen).
        const fancoil::Mode want = *m == climate::CLIMATE_MODE_HEAT ? fancoil::MODE_HEAT : fancoil::MODE_COOL;
        if ((t.mode == fancoil::MODE_HEAT || t.mode == fancoil::MODE_COOL) && t.mode != want) c.change_mode(now);
      } else {
        ESP_LOGW("climate", "automatic changeover cannot be set from here (it needs the mode key held for 10 s)");
      }
    }
    auto tt = call.get_target_temperature();
    if (tt.has_value() && !std::isnan(*tt)) {
      c.set_setpoint((int) lroundf(*tt), now);
      this->target_temperature = roundf(*tt);
    }
    auto f = call.get_fan_mode();
    if (f.has_value()) {
      int s = *f == climate::CLIMATE_FAN_AUTO ? fancoil::SPEED_AUTO : *f == climate::CLIMATE_FAN_QUIET ? fancoil::SPEED_NIGHT :
              *f == climate::CLIMATE_FAN_LOW ? fancoil::SPEED_LOW : *f == climate::CLIMATE_FAN_HIGH ? fancoil::SPEED_HIGH : -1;
      if (s >= 0) c.set_fan(s, now);
    }
    this->sync_(true);
  }

  void loop() override {
    const uint32_t now = millis();
    auto &c = fancoil_ctl::ctl();
    fancoil_ctl::run(now);                       // the controller: once for every new frame
    // While a command is being carried out the loop runs without pausing, so that the key is released in the same frame.
    if (c.busy()) { if (!this->fast_) { this->fast_ = true; this->high_freq_.start(); } }
    else if (this->fast_) { this->fast_ = false; this->high_freq_.stop(); }
    if (now - this->last_sync_ >= 250) { this->last_sync_ = now; this->sync_(false); }
  }

 protected:
  HighFrequencyLoopRequester high_freq_;
  bool fast_{false};
  uint32_t last_sync_{0};
  climate::ClimateMode last_on_mode_{climate::CLIMATE_MODE_HEAT};
  bool first_{true};

  // Brings the entity to what the board says and publishes only if something changed.
  void sync_(bool force) {
    auto &t = fancoil::tracker();
    auto &c = fancoil_ctl::ctl();
    climate::ClimateMode mode = this->mode;
    climate::ClimateAction action = this->action;
    if (t.power_valid) {
      if (t.display_off) { mode = climate::CLIMATE_MODE_OFF; action = climate::CLIMATE_ACTION_OFF; }
      else {
        if (t.mode == fancoil::MODE_COOL) this->last_on_mode_ = climate::CLIMATE_MODE_COOL;
        else if (t.mode == fancoil::MODE_HEAT) this->last_on_mode_ = climate::CLIMATE_MODE_HEAT;
        mode = t.mode == fancoil::MODE_BOTH ? climate::CLIMATE_MODE_HEAT_COOL : this->last_on_mode_;
        action = t.heat.valid && t.heat.pub == fancoil::SYM_ON ? climate::CLIMATE_ACTION_HEATING :
                 t.cool.valid && t.cool.pub == fancoil::SYM_ON ? climate::CLIMATE_ACTION_COOLING : climate::CLIMATE_ACTION_IDLE;
      }
    }
    // while switching on or off is pending, show what was asked for
    if (c.want_power == 0) mode = climate::CLIMATE_MODE_OFF;
    else if (c.want_power == 1 && mode == climate::CLIMATE_MODE_OFF) mode = this->last_on_mode_;

    float target = this->target_temperature;
    if (c.want_sp >= 0) target = c.want_sp;                       // the target of the command being carried out
    else if (!std::isnan(t.setpoint)) target = t.setpoint;        // otherwise what the board last showed

    float current = t.room;
    optional<climate::ClimateFanMode> fan = this->fan_mode;
    if (c.want_fan >= 0) fan = to_fan_(c.want_fan);
    else if (t.speed_valid && t.speed != fancoil::SPEED_UNKNOWN) fan = to_fan_(t.speed);

    const bool same_cur = (std::isnan(current) && std::isnan(this->current_temperature)) || current == this->current_temperature;
    const bool same_tgt = (std::isnan(target) && std::isnan(this->target_temperature)) || target == this->target_temperature;
    if (!force && !this->first_ && mode == this->mode && action == this->action && same_cur && same_tgt && fan == this->fan_mode) return;
    this->first_ = false;
    this->mode = mode; this->action = action; this->current_temperature = current; this->target_temperature = target; this->fan_mode = fan;
    this->publish_state();
  }
  static climate::ClimateFanMode to_fan_(int s) {
    return s == fancoil::SPEED_NIGHT ? climate::CLIMATE_FAN_QUIET : s == fancoil::SPEED_LOW ? climate::CLIMATE_FAN_LOW :
           s == fancoil::SPEED_HIGH ? climate::CLIMATE_FAN_HIGH : climate::CLIMATE_FAN_AUTO;
  }
};

}  // namespace innova_fc
}  // namespace esphome
