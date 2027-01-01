#pragma once

// Home Assistant entities for the Nilan CTS600 hub (sensor, text_sensor,
// binary_sensor, switch, number, button platforms). Kept apart from the hub so
// the hub builds on its own in the PC simulator.

#include <string>
#include <vector>

#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "nilan_cts600.h"

#ifdef USE_SENSOR
#include "esphome/components/sensor/sensor.h"
#endif
#ifdef USE_TEXT_SENSOR
#include "esphome/components/text_sensor/text_sensor.h"
#endif
#ifdef USE_BINARY_SENSOR
#include "esphome/components/binary_sensor/binary_sensor.h"
#endif
#ifdef USE_SWITCH
#include "esphome/components/switch/switch.h"
#endif
#ifdef USE_NUMBER
#include "esphome/components/number/number.h"
#endif
#ifdef USE_BUTTON
#include "esphome/components/button/button.h"
#endif
#ifdef USE_SELECT
#include "esphome/components/select/select.h"
#endif
#ifdef USE_LIGHT
#include "esphome/components/light/light_state.h"
#endif

namespace esphome {
namespace nilan_cts600 {

#ifdef USE_SENSOR
enum SensorKind : uint8_t {
  SENSOR_DISPLAY_TEMPERATURE,
  SENSOR_PANEL_ROOM_TEMPERATURE,
  SENSOR_PROBE,  // a T-probe from the SHOW DATA list, by name ("T2")
  SENSOR_PRECISE_PROBE,  // the same probe with decimals, from the input registers
  SENSOR_FLOW,   // a fan level from the SHOW DATA list, by item name ("INLET")
  SENSOR_BUS_FRAMES,
  SENSOR_BUS_CRC_ERRORS,
  SENSOR_PANEL_KEY_PRESSES,
};

class NilanSensors : public PollingComponent, public Parented<NilanCTS600> {
 public:
  void add(SensorKind kind, const std::string &arg, sensor::Sensor *s) {
    this->items_.push_back({kind, arg, s});
    if (kind == SENSOR_PRECISE_PROBE)
      this->parent_->want_precise(arg);
  }
  void update() override;

 protected:
  struct Item {
    SensorKind kind;
    std::string arg;
    sensor::Sensor *sensor;
  };
  std::vector<Item> items_;
};
#endif

#ifdef USE_TEXT_SENSOR
enum TextKind : uint8_t { TEXT_DISPLAY, TEXT_MODE, TEXT_STATUS, TEXT_DATA, TEXT_LED, TEXT_CONTROLLER };

class NilanTextSensors : public PollingComponent, public Parented<NilanCTS600> {
 public:
  void add(TextKind kind, text_sensor::TextSensor *s) { this->items_.push_back({kind, s}); }
  void update() override;

 protected:
  struct Item {
    TextKind kind;
    text_sensor::TextSensor *sensor;
  };
  std::vector<Item> items_;
};
#endif

#ifdef USE_BINARY_SENSOR
class NilanBinarySensors : public PollingComponent, public Parented<NilanCTS600> {
 public:
  void set_online(binary_sensor::BinarySensor *s) { this->online_ = s; }
  void set_bypass_open(binary_sensor::BinarySensor *s) { this->bypass_open_ = s; }
  void update() override;

 protected:
  binary_sensor::BinarySensor *online_{nullptr};
  binary_sensor::BinarySensor *bypass_open_{nullptr};
};
#endif

#ifdef USE_SWITCH
enum SwitchKind : uint8_t { SWITCH_LISTEN_ONLY, SWITCH_READ_ONLY };

// Safety switches; restore their state at boot (default on, see switch.py).
class NilanSwitch : public switch_::Switch, public Component, public Parented<NilanCTS600> {
 public:
  explicit NilanSwitch(SwitchKind kind) : kind_(kind) {}
  void setup() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::DATA; }

 protected:
  void write_state(bool state) override;
  SwitchKind kind_;
};
#endif

#ifdef USE_NUMBER
enum NumberKind : uint8_t { NUMBER_FAN_LEVEL, NUMBER_SETPOINT };

class NilanNumber : public number::Number, public PollingComponent, public Parented<NilanCTS600> {
 public:
  explicit NilanNumber(NumberKind kind) : kind_(kind) {}
  void update() override;

 protected:
  void control(float value) override;
  NumberKind kind_;
};
#endif

#ifdef USE_BUTTON
enum ButtonKind : uint8_t { BUTTON_SET_ENGLISH, BUTTON_SCAN_DATA };

class NilanButton : public button::Button, public Parented<NilanCTS600> {
 public:
  explicit NilanButton(ButtonKind kind) : kind_(kind) {}

 protected:
  void press_action() override;
  ButtonKind kind_;
};
#endif

#ifdef USE_SELECT
// Mode select: options Auto, Cooling, Heating, in the controller's menu order.
class NilanModeSelect : public select::Select, public PollingComponent, public Parented<NilanCTS600> {
 public:
  void update() override;

 protected:
  void control(size_t index) override;
};
#endif

#ifdef USE_LIGHT
// Status LED: blue = listen only, green = running the bus, red = controller not answering.
class NilanStatusLed : public PollingComponent, public Parented<NilanCTS600> {
 public:
  void set_light(light::LightState *light) { this->light_ = light; }
  void update() override;

 protected:
  light::LightState *light_{nullptr};
  int last_{-1};
};
#endif

}  // namespace nilan_cts600
}  // namespace esphome
