#include "entities.h"

#include <cmath>

#include "esphome/core/log.h"

namespace esphome {
namespace nilan_cts600 {

static const char *const TAG = "nilan_cts600";

#ifdef USE_SENSOR
static bool same(float a, float b) { return (std::isnan(a) && std::isnan(b)) || a == b; }

void NilanSensors::update() {
  auto *n = this->parent_;
  for (auto &it : this->items_) {
    float v = NAN;
    switch (it.kind) {
      case SENSOR_DISPLAY_TEMPERATURE: {
        int t = n->display_temperature();
        v = t < 0 ? NAN : (float) t;
        break;
      }
      case SENSOR_PANEL_ROOM_TEMPERATURE:
        v = n->panel_t15();
        break;
      case SENSOR_PROBE:
        v = n->temperature(it.arg);
        break;
      case SENSOR_PRECISE_PROBE:
        v = n->precise_temperature(it.arg);
        break;
      case SENSOR_FLOW:
        v = n->flow_value(it.arg);
        break;
      case SENSOR_BUS_FRAMES:
        v = (float) n->frames_seen();
        break;
      case SENSOR_BUS_CRC_ERRORS:
        v = (float) n->crc_errors();
        break;
      case SENSOR_PANEL_KEY_PRESSES:
        v = (float) n->panel_key_presses();
        break;
    }
    if (!it.sensor->has_state() || !same(v, it.sensor->state))
      it.sensor->publish_state(v);
  }
}
#endif

#ifdef USE_TEXT_SENSOR
// The STATUS item of SHOW DATA (what the unit is doing, not the chosen mode) in plain words.
// HEATING/VARME means the bypass is closed and the heat exchanger recovers heat; it says
// nothing about a heating coil. Other words: first letter capital, the rest lower case.
static std::string friendly_status(const std::string &raw) {
  if (raw == "HEATING" || raw == "VARME")
    return "Heat recovery";
  if (raw == "COOLING" || raw == "K\xc3\x98LING"  /* KØLING */)
    return "Cooling (bypass open)";
  std::string s = raw;
  for (size_t i = 1; i < s.size(); i++)
    if (s[i] >= 'A' && s[i] <= 'Z')
      s[i] = (char) (s[i] - 'A' + 'a');
  return s;
}

void NilanTextSensors::update() {
  auto *n = this->parent_;
  for (auto &it : this->items_) {
    std::string v;
    switch (it.kind) {
      case TEXT_DISPLAY:
        v = n->display_text();
        break;
      case TEXT_MODE:
        v = n->mode();
        break;
      case TEXT_STATUS:
        v = friendly_status(n->status());
        break;
      case TEXT_DATA:
        v = n->show_data_summary();
        if (v.size() > 255)  // Home Assistant's state limit
          v.resize(255);
        break;
      case TEXT_LED:
        v = n->led();
        break;
      case TEXT_CONTROLLER:
        if (!n->product().empty())
          v = n->product() + " sw " + to_string(n->software_version());
        break;
    }
    if (!it.sensor->has_state() || it.sensor->state != v)
      it.sensor->publish_state(v);
  }
}
#endif

#ifdef USE_BINARY_SENSOR
void NilanBinarySensors::update() {
  if (this->online_ != nullptr)
    this->online_->publish_state(this->parent_->is_online());
  if (this->bypass_open_ != nullptr) {
    // LED steady = bypass open, blinking = alarm (manual p. 6); no LED state seen yet: no value.
    const std::string led = this->parent_->led();
    if (led == "on" || led == "off")
      this->bypass_open_->publish_state(led == "on");
  }
}
#endif

#ifdef USE_SWITCH
void NilanSwitch::setup() {
  optional<bool> initial = this->get_initial_state_with_restore_mode();
  this->write_state(initial.value_or(true));
}

void NilanSwitch::write_state(bool state) {
  if (this->kind_ == SWITCH_LISTEN_ONLY)
    this->parent_->set_listen_only(state);
  else
    this->parent_->set_read_only(state);
  this->publish_state(state);
}

void NilanSwitch::dump_config() { LOG_SWITCH("", "Nilan CTS600 switch", this); }
#endif

#ifdef USE_NUMBER
void NilanNumber::update() {
  int v = this->kind_ == NUMBER_FAN_LEVEL ? this->parent_->flow() : this->parent_->thermostat();
  float f = v < 0 ? NAN : (float) v;
  if (!this->has_state() || !((std::isnan(f) && std::isnan(this->state)) || f == this->state))
    this->publish_state(f);
}

void NilanNumber::control(float value) {
  // The hub refuses the change while listen only or read only is on, and logs why.
  if (this->kind_ == NUMBER_FAN_LEVEL)
    this->parent_->set_flow((int) lroundf(value));
  else
    this->parent_->set_thermostat((int) lroundf(value));
}
#endif

#ifdef USE_BUTTON
void NilanButton::press_action() {
  if (this->kind_ == BUTTON_SET_ENGLISH)
    this->parent_->request_english();
  else
    this->parent_->request_scan();
}
#endif

#ifdef USE_SELECT
static const char *const DISPLAY_MODES[] = {"AUTO", "COOL", "HEAT"};

void NilanModeSelect::update() {
  // The top display shows AUTO, COOL or HEAT (OFF when the unit is off: no option then).
  const std::string m = this->parent_->mode();
  for (size_t i = 0; i < 3; i++)
    if (m == DISPLAY_MODES[i]) {
      if (!this->has_state() || this->active_index() != i)
        this->publish_state(i);
      return;
    }
}

void NilanModeSelect::control(size_t index) {
  // The hub refuses the change while listen only or read only is on, and logs why.
  if (index < 3)
    this->parent_->set_mode(DISPLAY_MODES[index]);
}
#endif

#ifdef USE_LIGHT
void NilanStatusLed::update() {
  const int state = !this->parent_->is_online() ? 0 : this->parent_->is_listen_only() ? 1 : 2;
  if (state == this->last_)
    return;
  this->last_ = state;
  auto call = this->light_->turn_on();
  call.set_transition_length(0);
  call.set_brightness(0.3f);
  call.set_rgb(state == 0 ? 1.0f : 0.0f, state == 2 ? 1.0f : 0.0f, state == 1 ? 1.0f : 0.0f);
  call.perform();
}
#endif

}  // namespace nilan_cts600
}  // namespace esphome
