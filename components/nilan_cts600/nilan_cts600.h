#pragma once

#include <array>
#include <cmath>
#include <deque>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "esphome/components/uart/uart.h"
#ifdef USE_SENSOR
#include "esphome/components/sensor/sensor.h"
#endif

#include "protocol.h"

namespace esphome {
namespace nilan_cts600 {

// Bitmap of the six panel buttons, as sent in register 0x100.
enum Key : uint8_t {
  KEY_NONE = 0x00,
  KEY_ESC = 0x01,
  KEY_UP = 0x02,
  KEY_DOWN = 0x04,
  KEY_ENTER = 0x08,
  KEY_OFF = 0x10,
  KEY_ON = 0x20,
};

// T15 values outside this range are treated as sensor faults and ignored. The
// controller stops the unit (alarm 15, RUM LAV) below 10 C; real readings of
// 5-10 C are passed on so that protection keeps working.
static const float T15_MIN = 5.0f;
static const float T15_MAX = 40.0f;

class NilanCTS600;

// One step of a "macro" (a scripted walk through the CTS600 menu).
struct Step {
  enum Type : uint8_t { PRESS, SETTLE, FUNC } type;
  uint8_t key{0};
  // FUNC: runs between bus transactions; return false to abort the macro.
  std::function<bool()> fn{};
};

class NilanCTS600 : public Component, public uart::UARTDevice {
 public:
  // ---- configuration (from YAML) ----
  void set_address(uint8_t a) { this->unit_ = a; }
  void set_flow_control_pin(GPIOPin *p) { this->flow_control_pin_ = p; }
  void set_poll_interval(uint32_t ms) { this->poll_interval_ = ms; }
  void set_response_timeout(uint32_t ms) { this->response_timeout_ = ms; }
  void set_scan_interval(uint32_t ms) { this->scan_interval_ = ms; }
  void set_t15_interval(uint32_t ms) { this->t15_interval_ = ms; }
  // Experimental: read input registers 0x0000-0x000F (T1..T16, hundredths of a degree) this
  // often and log the raw words. 0 = off.
  void set_sensor_probe_interval(uint32_t ms) { this->sensor_probe_interval_ = ms; }
  // How often the sensor registers are read for the precise temperatures (default 10 s).
  void set_precise_interval(uint32_t ms) { this->precise_interval_ = ms; }
  // Called by the sensor platform for each precise temperature it publishes ("T2" etc.).
  void want_precise(const std::string &name);
  // Read probe `name` ("T2") from input register `reg` (1-16, T-numbering) instead of its own;
  // it stays anchored on `name`'s SHOW DATA value. For units where the probe sits on another input.
  void set_precise_register(const std::string &name, uint8_t reg);
  void set_force_english(bool b) { this->force_english_ = b; }
  void set_manual_timeout(uint32_t ms) { this->manual_timeout_ = ms; }
  // Listen only: never transmit; decode the original panel's traffic instead.
  // Can be changed at run time (e.g. from an HA switch). Turning it off makes
  // the device the bus master, so only do that once the original panel is gone.
  void set_listen_only(bool b);
  // Read only: as panel, poll and read menus but refuse every change
  // (flow, setpoint, mode, power, language, raw key presses).
  void set_read_only(bool b) { this->read_only_ = b; }
#ifdef USE_SENSOR
  void set_t15_sensor(sensor::Sensor *s) { this->t15_sensor_ = s; }
#endif

  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::DATA; }

  // ---- control API (call from YAML lambdas / HA) ----
  void press(uint8_t key);          // raw button press, puts the panel in manual mode
  void begin_manual();              // pause automation (local panel mode), refreshes the timeout
  void end_manual();                // leave manual mode and return to the top display
  void set_flow(int level);         // 1..4
  void set_thermostat(int celsius); // 5..30
  void set_mode(const std::string &mode);  // AUTO / COOL / HEAT
  // Next fan level, 1 -> 2 -> 3 -> 4 -> 1 (for a button on the device).
  void next_flow() {
    int f = this->flow();
    this->set_flow(f < 1 || f >= 4 ? 1 : f + 1);
  }
  void power_on();
  void power_off();
  void set_t15(float celsius);      // room temperature fed to the controller
  void request_scan() { this->scan_requested_ = true; }
  // Explicit request (HA button): allowed in read only too, as the menu language
  // changes no ventilation setting. The automatic force_english one is not.
  void request_english() {
    this->english_requested_ = true;
    this->english_explicit_ = true;
  }
  void request_setpoint() { this->setpoint_requested_ = true; }  // re-read the setpoint from its edit field

  // ---- state ----
  bool is_online() const { return this->online_; }
  bool is_listen_only() const { return this->listen_only_; }
  bool is_read_only() const { return this->read_only_; }
  // Listen-only statistics.
  uint32_t frames_seen() const { return this->frames_seen_; }
  uint32_t crc_errors() const { return this->crc_errors_; }
  uint32_t unparsed_bytes() const { return this->dropped_bytes_; }
  // Room temperature (T15) the original panel sends, in C; NAN until seen.
  float panel_t15() const { return this->panel_t15_; }
  // Last key bitmap the original panel sent (0 = none); counts presses.
  uint8_t last_panel_key() const { return this->last_panel_key_; }
  uint32_t panel_key_presses() const { return this->panel_key_presses_; }
  bool is_busy() const { return !this->steps_.empty(); }
  bool is_manual() const;
  int flow() const { return this->flow_; }
  // Setpoint, read from the blinking edit field; -1 until it has been read.
  int thermostat() const { return this->thermostat_; }
  // Temperature on the top display: the setpoint on units with a heating coil,
  // the actual room temperature on units without one. -1 if unknown.
  int display_temperature() const { return this->display_temp_; }
  int flow_target() const { return this->target_flow_; }
  int thermostat_target() const { return this->target_thermostat_; }
  std::string mode() const { return proto::latin1_to_utf8(this->mode_); }
  std::string status() const { return proto::latin1_to_utf8(this->status_); }
  std::string led() const;
  float t15() const { return this->t15_; }
  uint8_t rows() const { return this->rows_; }
  uint8_t columns() const { return this->cols_; }
  // Display row as UTF-8. With blink_off=true blinking characters are blanked
  // (call with an alternating flag to emulate the panel's blinking).
  std::string display_row(uint8_t row, bool blink_off = false) const;
  std::string display_text(const std::string &sep = " / ") const;
  // Values collected from the SHOW DATA (Danish: VIS DATA) menu.
  float temperature(const std::string &name) const;  // e.g. "T5"; NAN if unknown
  // Same probe with two decimals, from the input registers; NAN until anchored.
  float precise_temperature(const std::string &name) const;
  float flow_value(const std::string &name) const;   // e.g. "INLET"; NAN if unknown
  std::string show_data_summary() const;
  std::string product() const { return proto::latin1_to_utf8(this->product_); }
  uint16_t software_version() const { return this->sw_version_; }
  uint8_t protocol_version() const { return this->protocol_version_; }

 protected:
  struct Request {
    uint8_t fc;
    uint16_t addr;
    std::vector<uint16_t> values;
  };

  // bus layer
  void send_(const Request &r);
  void handle_frame_(const std::vector<uint8_t> &f);
  void on_timeout_();
  void queue_key_(uint8_t key);
  void queue_init_();
  void listen_loop_(uint32_t now);
  void handle_sniffed_(const std::vector<uint8_t> &f);
  bool refuse_(const char *what) const;

  // display helpers (Latin-1)
  std::string row_latin1_(uint8_t row, bool with_blink_markers = false) const;
  std::string joined_latin1_() const;  // rows trimmed, joined by '/'
  std::string blink_text_() const;
  std::array<uint8_t, 64> snapshot_() const;
  uint64_t display_mask_() const;
  bool at_top_display_() const;
  bool at_language_menu_() const;
  bool read_blinking_setpoint_(int &out) const;
  void parse_top_display_();
  void parse_show_data_item_();

  // macro engine
  void run_step_();
  void push_front_(std::vector<Step> steps);
  void append_(std::vector<Step> steps);
  std::vector<Step> press_(uint8_t key, int times = 1);
  Step func_(std::function<bool()> fn) { return Step{Step::FUNC, 0, std::move(fn)}; }
  std::vector<Step> reset_menu_(int tries = 12);
  void abort_macro_(const char *why);
  void start_pending_();
  void macro_flow_(int target);
  void macro_thermostat_(int target);
  void macro_read_setpoint_();
  void macro_mode_(int index);
  void macro_power_(bool on);
  void macro_scan_();
  void macro_english_();
  std::vector<Step> find_language_menu_(int tries);
  std::vector<Step> scan_item_(int n);
  std::vector<Step> cycle_find_(uint8_t key, const std::string &match, int tries, std::function<void()> on_fail);

  // config
  uint8_t unit_{3};
  GPIOPin *flow_control_pin_{nullptr};
  uint32_t poll_interval_{200};
  uint32_t response_timeout_{150};
  uint32_t scan_interval_{60000};
  uint32_t t15_interval_{60000};
  uint32_t sensor_probe_interval_{0};
  uint32_t last_sensor_probe_{0};
  uint32_t precise_interval_{10000};
  uint16_t precise_wanted_{0};  // bit n = T(n+1)
  uint16_t precise_valid_{0};
  uint16_t precise_live_{0};  // registers that have held a non-zero word: an empty one is never published
  std::array<int32_t, 16> precise_{};  // hundredths of a degree
  std::array<uint8_t, 16> precise_reg_{};  // source register per probe, 1-16; 0 = its own
  void handle_sensor_registers_(const uint8_t *data, uint8_t bytes);
  uint32_t manual_timeout_{30000};
  bool force_english_{true};
  bool english_explicit_{false};
  bool listen_only_{false};
  bool read_only_{false};
#ifdef USE_SENSOR
  sensor::Sensor *t15_sensor_{nullptr};
#endif

  // bus state
  std::deque<Request> req_;
  std::vector<uint8_t> rx_;
  std::vector<uint8_t> last_tx_;
  bool waiting_{false};
  bool echo_stripped_{false};
  bool echo_mode_{false};
  uint32_t tx_time_{0};
  uint32_t last_rx_{0};
  uint32_t last_poll_{0};
  uint32_t consecutive_timeouts_{0};
  uint32_t crc_errors_{0};
  uint32_t frames_seen_{0};
  uint32_t dropped_bytes_{0};
  float panel_t15_{NAN};
  uint8_t last_panel_key_{0};
  uint32_t panel_key_presses_{0};
  bool online_{false};
  bool initialized_{false};
  bool init_in_flight_{false};
  uint32_t init_retry_at_{0};

  // controller memory images
  std::array<uint8_t, 0x300> regs_{};
  std::array<uint8_t, 0x300> bits_{};
  bool led_seen_{false};
  uint8_t rows_{2};
  uint8_t cols_{8};

  // macro / settle state
  std::deque<Step> steps_;
  bool settling_{false};
  int settle_polls_{0};
  uint64_t fresh_{0};  // display bytes refreshed since the settle started
  std::array<uint8_t, 64> settle_snap_{};
  std::deque<uint8_t> manual_keys_;
  uint32_t manual_until_{0};
  bool manual_active_{false};

  // pending high-level requests (latest wins)
  int pending_flow_{-1};
  int pending_thermostat_{-1};
  int pending_mode_{-1};
  int pending_power_{-1};
  bool scan_requested_{true};
  bool english_requested_{false};
  bool setpoint_requested_{false};
  bool english_done_{false};
  uint32_t last_scan_{0};
  int target_flow_{-1};
  int target_thermostat_{-1};

  // parsed values
  int flow_{-1};
  int thermostat_{-1};
  int display_temp_{-1};
  std::string mode_;
  std::string status_;
  std::map<std::string, int> temps_;
  std::map<std::string, int> flows_;
  std::map<std::string, std::string> info_;
  std::map<std::string, std::string> items_;  // every item seen, raw, to log changes
  std::set<std::string> seen_;  // items seen in the running scan
  std::string last_top_candidate_;  // previous display read, see parse_top_display_()
  void prune_unseen_();
  float t15_{NAN};
  uint16_t t15_ad_{0};
  bool t15_dirty_{false};
  bool t15_rejected_{false};
  uint32_t last_t15_{0};

  // slave id
  std::string product_;
  uint16_t sw_version_{0};
  uint8_t protocol_version_{0};
};

}  // namespace nilan_cts600
}  // namespace esphome
