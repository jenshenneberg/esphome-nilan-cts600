#include "nilan_cts600.h"

#include <cinttypes>
#include <cmath>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <memory>

#include "esphome/core/log.h"

namespace esphome {
namespace nilan_cts600 {

static const char *const TAG = "nilan_cts600";

using namespace proto;

// ---------------------------------------------------------------------------
// setup / config
// ---------------------------------------------------------------------------

void NilanCTS600::setup() {
  if (this->flow_control_pin_ != nullptr) {
    this->flow_control_pin_->setup();
    this->flow_control_pin_->digital_write(false);
  }
#ifdef USE_SENSOR
  if (this->t15_sensor_ != nullptr) {
    this->t15_sensor_->add_on_state_callback([this](float v) { this->set_t15(v); });
    if (this->t15_sensor_->has_state())
      this->set_t15(this->t15_sensor_->state);
  }
#endif
}

void NilanCTS600::dump_config() {
  ESP_LOGCONFIG(TAG, "Nilan CTS600 panel emulator:");
  ESP_LOGCONFIG(TAG, "  Controller address: %u", this->unit_);
  ESP_LOGCONFIG(TAG, "  Poll interval: %" PRIu32 "ms, response timeout: %" PRIu32 "ms", this->poll_interval_,
                this->response_timeout_);
  ESP_LOGCONFIG(TAG, "  SHOW DATA scan interval: %" PRIu32 "ms", this->scan_interval_);
  ESP_LOGCONFIG(TAG, "  Force English menu language: %s", YESNO(this->force_english_));
  ESP_LOGCONFIG(TAG, "  Listen only: %s, read only: %s", YESNO(this->listen_only_), YESNO(this->read_only_));
  LOG_PIN("  Flow control pin: ", this->flow_control_pin_);
#ifdef USE_SENSOR
  LOG_SENSOR("  ", "T15 source", this->t15_sensor_);
#endif
}

// ---------------------------------------------------------------------------
// main loop: one bus transaction at a time, never blocking
// ---------------------------------------------------------------------------

void NilanCTS600::loop() {
  const uint32_t now = millis();

  if (this->listen_only_) {
    this->listen_loop_(now);
    return;
  }

  // 1. Waiting for a response?
  if (this->waiting_) {
    uint8_t b;
    while (this->available() && this->read_byte(&b))
      this->rx_.push_back(b);

    // Echo detection: some transceivers keep the receiver enabled while
    // sending, so we read our own frame back. Detected once on the Report
    // Slave ID request (its 4-byte request cannot look like its answer),
    // then stripped from every exchange.
    if (!this->echo_stripped_ && (this->echo_mode_ || this->last_tx_[1] == FC_REPORT_SLAVE_ID)) {
      if (this->rx_.size() < this->last_tx_.size()) {
        if (now - this->tx_time_ > this->response_timeout_)
          this->on_timeout_();
        return;
      }
      this->echo_stripped_ = true;
      if (std::equal(this->last_tx_.begin(), this->last_tx_.end(), this->rx_.begin())) {
        if (!this->echo_mode_)
          ESP_LOGI(TAG, "Transceiver echoes our transmissions; stripping echo");
        this->echo_mode_ = true;
        this->rx_.erase(this->rx_.begin(), this->rx_.begin() + this->last_tx_.size());
      }
    }

    while (!this->rx_.empty()) {
      int len = expected_length(this->rx_, this->unit_);
      if (len < 0) {  // not a frame start: resync
        this->rx_.erase(this->rx_.begin());
        continue;
      }
      if (len == 0 || (int) this->rx_.size() < len)
        break;  // need more bytes
      std::vector<uint8_t> f(this->rx_.begin(), this->rx_.begin() + len);
      if (!crc_ok(f.data(), f.size())) {
        this->crc_errors_++;
        this->rx_.erase(this->rx_.begin());
        continue;
      }
      this->rx_.erase(this->rx_.begin(), this->rx_.begin() + len);
      this->waiting_ = false;
      this->last_rx_ = now;
      this->consecutive_timeouts_ = 0;
      if (!this->online_)
        ESP_LOGI(TAG, "Controller is answering");
      this->online_ = true;
      this->handle_frame_(f);
      return;
    }
    if (now - this->tx_time_ > this->response_timeout_)
      this->on_timeout_();
    return;
  }

  // Leave a short silent gap between frames (Modbus: >= 3.5 characters).
  if (now - this->last_rx_ < 4)
    return;

  // 2. Initialisation handshake.
  if (!this->initialized_) {
    if (!this->req_.empty()) {
      this->send_(this->req_.front());
      this->req_.pop_front();
    } else if (now >= this->init_retry_at_) {
      this->queue_init_();
    }
    return;
  }

  // 3. Queued low-level requests.
  if (!this->req_.empty()) {
    this->send_(this->req_.front());
    this->req_.pop_front();
    return;
  }

  // 4. Waiting for the display to settle after a key press: every display
  //    byte must have been refreshed by the controller since the key was
  //    released, and the last poll must not have changed anything.
  if (this->settling_) {
    auto snap = this->snapshot_();
    bool changed = snap != this->settle_snap_;
    this->settle_snap_ = snap;
    bool all_fresh = (this->fresh_ & this->display_mask_()) == this->display_mask_();
    if ((all_fresh && !changed && this->settle_polls_ >= 1) || this->settle_polls_ >= 20) {
      if (!all_fresh) {
        ESP_LOGV(TAG, "Display did not fully refresh after key press");
      }
      this->settling_ = false;
    } else {
      this->queue_key_(KEY_NONE);
      this->settle_polls_++;
      this->last_poll_ = now;
      return;
    }
  }

  // 5. Buttons pressed by a human (local knob or HA).
  if (!this->manual_keys_.empty()) {
    uint8_t k = this->manual_keys_.front();
    this->manual_keys_.pop_front();
    this->queue_key_(k);
    this->last_poll_ = now;
    return;
  }
  if (this->manual_active_ && (int32_t) (now - this->manual_until_) > 0) {
    ESP_LOGD(TAG, "Manual mode timed out");
    this->manual_active_ = false;
    this->setpoint_requested_ = true;  // may have been changed by hand
    this->append_(this->reset_menu_());
  }

  // 6. Room temperature (T15) to the controller.
  if (this->t15_ad_ != 0 && (this->t15_dirty_ || now - this->last_t15_ >= this->t15_interval_)) {
    this->req_.push_back(Request{FC_WI_RO_REGS, REG_T15, {this->t15_ad_}});
    this->t15_dirty_ = false;
    this->last_t15_ = now;
    return;
  }

  // 6b. Experimental: raw sensor registers (FC4, T1..T16), only logged for now.
  const uint32_t sensor_interval = this->precise_wanted_ != 0 ? this->precise_interval_ : this->sensor_probe_interval_;
  if (sensor_interval != 0 && now - this->last_sensor_probe_ >= sensor_interval) {
    this->req_.push_back(Request{FC_READ_INPUT, 0x0000, {16}});
    this->last_sensor_probe_ = now;
    return;
  }

  // 7. Running macro.
  if (!this->steps_.empty()) {
    this->run_step_();
    return;
  }

  // 8. Start the next pending high-level action.
  if (!this->manual_active_) {
    this->start_pending_();
    if (!this->steps_.empty())
      return;
  }

  // 9. Idle poll keeps display, LED and values fresh (the real panel does this
  //    several times a second).
  if (now - this->last_poll_ >= this->poll_interval_) {
    this->queue_key_(KEY_NONE);
    this->last_poll_ = now;
  }
}

// ---------------------------------------------------------------------------
// bus layer
// ---------------------------------------------------------------------------

void NilanCTS600::send_(const Request &r) {
  if (this->listen_only_)
    return;  // never drive the bus in listen-only mode
  auto frame = build_request(this->unit_, r.fc, r.addr, r.values);
  uint8_t junk;
  while (this->available() && this->read_byte(&junk)) {
  }
  this->rx_.clear();
  if (this->flow_control_pin_ != nullptr)
    this->flow_control_pin_->digital_write(true);
  this->write_array(frame.data(), frame.size());
  this->flush();
  if (this->flow_control_pin_ != nullptr)
    this->flow_control_pin_->digital_write(false);
  this->last_tx_ = std::move(frame);
  this->waiting_ = true;
  this->echo_stripped_ = false;
  this->tx_time_ = millis();
}

void NilanCTS600::queue_key_(uint8_t key) {
  // Same pattern as the original panel / Python driver: key, key, release.
  this->req_.push_back(Request{FC_WI_RO_REGS, REG_KEYS, {key}});
  if (key != KEY_NONE) {
    this->req_.push_back(Request{FC_WI_RO_REGS, REG_KEYS, {key}});
    this->req_.push_back(Request{FC_WI_RO_REGS, REG_KEYS, {KEY_NONE}});
  }
}

void NilanCTS600::queue_init_() {
  ESP_LOGD(TAG, "Sending start-up handshake");
  this->req_.clear();
  this->req_.push_back(Request{FC_REPORT_SLAVE_ID, 0, {}});
  this->req_.push_back(Request{FC_READ_HOLDING, 0x102, {1}});
  this->req_.push_back(Request{FC_PRESET_SINGLE, 0x104, {REMOTE_VERSION}});
  this->init_retry_at_ = millis() + 3000;  // retry if the handshake doesn't finish
}

void NilanCTS600::on_timeout_() {
  this->waiting_ = false;
  this->rx_.clear();
  this->consecutive_timeouts_++;
  this->last_rx_ = millis();
  if (!this->initialized_) {
    this->req_.clear();
    this->init_retry_at_ = millis() + 2000;
  }
  if (this->consecutive_timeouts_ == 10) {
    ESP_LOGW(TAG, "Controller not answering (check A/B wiring, power, address)");
    this->online_ = false;
    this->precise_valid_ = 0;  // anchor again once it answers
    this->initialized_ = false;
    this->req_.clear();
    this->steps_.clear();
    this->settling_ = false;
    this->target_flow_ = this->target_thermostat_ = -1;
    this->init_retry_at_ = millis() + 5000;
  }
}

void NilanCTS600::handle_frame_(const std::vector<uint8_t> &f) {
  const uint8_t fc = f[1];
  if (fc & 0x80) {
    ESP_LOGW(TAG, "Exception response to function 0x%02X: code %u", fc & 0x7F, f[2]);
    return;
  }
  switch (fc) {
    case FC_REPORT_SLAVE_ID: {
      const uint8_t n = f[2];
      const uint8_t *d = &f[3];
      if (n >= 5)
        this->protocol_version_ = d[4];
      if (n >= 7)
        this->sw_version_ = (d[5] << 8) | d[6];
      if (n >= 21) {
        this->product_.clear();
        for (int i = 11; i < 21; i++)
          if (d[i] != 0)
            this->product_ += (char) map_char(d[i]);
      }
      if (n >= 41) {
        uint16_t rows = (d[37] << 8) | d[38];
        uint16_t cols = (d[39] << 8) | d[40];
        if (rows >= 1 && rows <= 4 && cols >= 4 && cols <= 40 && 0x200 + rows * (cols + cols / 4) <= 0x300) {
          this->rows_ = rows;
          this->cols_ = cols;
        }
      }
      ESP_LOGI(TAG, "Controller: product '%s', software %u, protocol %u, display %ux%u", this->product_.c_str(),
               this->sw_version_, this->protocol_version_, this->rows_, this->cols_);
      break;
    }
    case FC_READ_INPUT:
      this->handle_sensor_registers_(&f[3], f[2]);
      if (this->sensor_probe_interval_ != 0) {
        // Raw words, register n = T(n+1). Hundredths of a degree; some controllers send
        // only the low byte (high byte 0), see jasuomi/cts600.
        const uint8_t n = f[2];
        std::string s;
        char buf[24];
        for (uint8_t i = 0; i + 1 < n; i += 2) {
          uint16_t w = (f[3 + i] << 8) | f[4 + i];
          snprintf(buf, sizeof(buf), "%sT%u=%04X", i ? " " : "", i / 2 + 1, w);
          s += buf;
        }
        ESP_LOGI(TAG, "Sensor registers (%u bytes): %s", n, s.c_str());
        break;
      }
      ESP_LOGV(TAG, "Read response, %u bytes", f[2]);
      break;
    case FC_READ_HOLDING:
      ESP_LOGV(TAG, "Read response, %u bytes", f[2]);
      break;
    case FC_PRESET_SINGLE: {
      uint16_t addr = (f[2] << 8) | f[3];
      if (addr == 0x104 && !this->initialized_) {
        ESP_LOGI(TAG, "Handshake complete, panel emulation running");
        this->initialized_ = true;
        if (this->force_english_ && !this->english_done_)
          this->english_requested_ = true;
        this->scan_requested_ = true;
        this->setpoint_requested_ = true;
      }
      break;
    }
    case FC_WI_RO_REGS:
    case FC_WI_RO_BITS: {
      uint16_t addr = (f[2] << 8) | f[3];
      uint16_t n = (f[6] << 8) | f[7];
      auto &mem = (fc == FC_WI_RO_REGS) ? this->regs_ : this->bits_;
      for (uint16_t i = 0; i < n; i++) {
        uint32_t a = addr + i;
        if (a < mem.size())
          mem[a] = f[8 + i];
        if (fc == FC_WI_RO_REGS && a >= REG_DISPLAY && a < REG_DISPLAY + 64u)
          this->fresh_ |= 1ULL << (a - REG_DISPLAY);
      }
      if (fc == FC_WI_RO_BITS && addr <= BIT_LED && BIT_LED < addr + n)
        this->led_seen_ = true;
      if (fc == FC_WI_RO_REGS)
        this->parse_top_display_();
      break;
    }
    default:
      break;
  }
}

// ---------------------------------------------------------------------------
// display decoding
// ---------------------------------------------------------------------------

std::string NilanCTS600::row_latin1_(uint8_t row, bool markers) const {
  std::string out;
  const int bpr = this->cols_ + this->cols_ / 4;
  const int base = REG_DISPLAY + row * bpr;
  uint8_t mode = 0;
  for (int i = 0; i < this->cols_; i++) {
    uint8_t c = this->regs_[base + i];
    if (markers) {
      int bit = i * 2;
      uint8_t m = (this->regs_[base + this->cols_ + bit / 8] >> (bit & 7)) & 0x03;
      if (m != mode) {
        if (m == 0)
          out += '}';
        else if (m == 2)
          out += '{';
        mode = m;
      }
    }
    if (c != 0)
      out += (char) map_char(c);
  }
  if (markers && mode != 0)
    out += '}';
  return out;
}

std::string NilanCTS600::joined_latin1_() const {
  std::string s;
  for (uint8_t r = 0; r < this->rows_; r++) {
    if (r)
      s += '/';
    s += trim(this->row_latin1_(r));
  }
  return s;
}

std::string NilanCTS600::blink_text_() const {
  std::string s;
  for (uint8_t r = 0; r < this->rows_; r++)
    s += this->row_latin1_(r, true) + "/";
  size_t a = s.find('{');
  size_t b = s.find('}', a == std::string::npos ? 0 : a);
  if (a == std::string::npos || b == std::string::npos)
    return "";
  return trim(s.substr(a + 1, b - a - 1));
}

uint64_t NilanCTS600::display_mask_() const {
  int n = this->rows_ * (this->cols_ + this->cols_ / 4);
  return n >= 64 ? ~0ULL : ((1ULL << n) - 1);
}

std::array<uint8_t, 64> NilanCTS600::snapshot_() const {
  std::array<uint8_t, 64> s;
  std::copy(this->regs_.begin() + REG_DISPLAY, this->regs_.begin() + REG_DISPLAY + 64, s.begin());
  return s;
}

std::string NilanCTS600::display_row(uint8_t row, bool blink_off) const {
  if (row >= this->rows_)
    return "";
  std::string out;
  const int bpr = this->cols_ + this->cols_ / 4;
  const int base = REG_DISPLAY + row * bpr;
  for (int i = 0; i < this->cols_; i++) {
    uint8_t c = this->regs_[base + i];
    int bit = i * 2;
    uint8_t m = (this->regs_[base + this->cols_ + bit / 8] >> (bit & 7)) & 0x03;
    if (c == 0 || (blink_off && m == 2))
      c = ' ';
    out += (char) map_char(c);
  }
  return latin1_to_utf8(out);
}

std::string NilanCTS600::display_text(const std::string &sep) const {
  std::string s;
  for (uint8_t r = 0; r < this->rows_; r++) {
    if (r)
      s += sep;
    s += latin1_to_utf8(trim(this->row_latin1_(r)));
  }
  return s;
}

bool NilanCTS600::at_top_display_() const {
  const std::string d = this->joined_latin1_();
  int t;
  return parse_flow(d) >= 0 && parse_celsius(d, t);
}

// True with the setpoint field open: the temperature blinks, not mode or flow.
bool NilanCTS600::read_blinking_setpoint_(int &out) const {
  if (!this->at_top_display_())
    return false;
  const std::string blink = this->blink_text_();
  std::string num;
  for (char c : blink) {
    if (c == '>' || c == '<')
      return false;
    if (is_digit(c))
      num += c;
  }
  if (num.empty() || num.size() > 2)
    return false;
  out = std::atoi(num.c_str());
  return true;
}

// The language entry shows its title in the current language above the language
// name ("SPROG/DANISH"). Its position varies: units with a heating coil have an
// extra menu entry before it.
bool NilanCTS600::at_language_menu_() const {
  static const char *const titles[] = {"LANGUAGE", "SPROG", "SPR\xC5K", "SPRACHE", "LANGUE", "KIELI"};
  static const char *const names[] = {"ENGLISH", "GERMAN", "FRENCH", "SWEDISH", "DANISH", "NORWEG", "SUOMI"};
  const std::string r0 = trim(this->row_latin1_(0));
  const std::string r1 = this->rows_ > 1 ? trim(this->row_latin1_(1)) : "";
  for (auto *t : titles)
    if (r0 == t)
      return true;
  for (auto *n : names)
    if (r1.rfind(n, 0) == 0)
      return true;
  return false;
}

void NilanCTS600::parse_top_display_() {
  // The top display looks like "AUTO    />2< 21°C": flow level between >< and a
  // temperature. Only that screen has both, so use it as signature. The
  // temperature is not always the setpoint, see display_temperature().
  std::string d = this->joined_latin1_();
  // Rows refresh one at a time: right after a key press row 1 can already show the
  // next screen ("SHOW") while row 2 still shows the top display. Only trust a
  // screen that stayed the same for two reads in a row.
  const bool stable = d == this->last_top_candidate_;
  this->last_top_candidate_ = d;
  int fl = parse_flow(d);
  int t;
  if (!stable || fl < 0 || !parse_celsius(d, t))
    return;
  this->flow_ = fl;
  this->display_temp_ = t;
  std::string r0 = trim(this->row_latin1_(0));
  size_t sp = r0.find(' ');
  this->mode_ = sp == std::string::npos ? r0 : r0.substr(0, sp);
}

void NilanCTS600::parse_show_data_item_() {
  std::string r0 = trim(this->row_latin1_(0));
  std::string r1 = this->rows_ > 1 ? trim(this->row_latin1_(1)) : "";
  auto it = this->items_.find(r0);
  if (it == this->items_.end() || it->second != r1) {
    if (this->items_.size() < 40 || it != this->items_.end()) {
      ESP_LOGI(TAG, "Data item '%s': '%s'", latin1_to_utf8(r0).c_str(), latin1_to_utf8(r1).c_str());
      this->items_[r0] = r1;
    }
  }
  if (r0 == "STATUS") {
    this->status_ = r1;
    return;
  }
  int v;
  if (r1.size() >= 2 && r1[0] == 'T' && is_digit(r1[1]) && parse_celsius(r1, v)) {
    size_t sp = r1.find(' ');
    this->temps_[r1.substr(0, sp)] = v;
    this->seen_.insert("T:" + r1.substr(0, sp));
    return;
  }
  if (r1.rfind("FLOW", 0) == 0) {
    std::string num;
    for (char c : r1.substr(4))
      if (is_digit(c))
        num += c;
    if (!num.empty()) {
      this->flows_[r0] = std::atoi(num.c_str());
      this->seen_.insert("F:" + r0);
      return;
    }
  }
  if (!r0.empty() && this->info_.size() < 40) {
    this->info_[r0] = r1;
    this->seen_.insert("I:" + r0);
  }
}

std::string NilanCTS600::led() const {
  if (!this->led_seen_)
    return "unknown";
  static const char *const names[] = {"off", "on", "unknown", "blink"};
  return names[this->bits_[BIT_LED] & 0x03];
}

float NilanCTS600::temperature(const std::string &name) const {
  auto it = this->temps_.find(name);
  return it == this->temps_.end() ? NAN : (float) it->second;
}

// ---------------------------------------------------------------------------
// precise temperatures (input registers 0x0000-0x000F = T1..T16)
// ---------------------------------------------------------------------------
//
// The registers hold hundredths of a degree, but this controller sends only the low byte
// (the high byte is 0; seen on sw 131 and, by jasuomi/cts600, on fw 1.22). A low byte fixes
// the value only to one of a series 2.56 degrees apart. The right one is picked by anchoring
// on the whole-degree SHOW DATA value, then by following the previous reading. If the
// high byte is ever non-zero, the word is taken as a full signed value.

static const int32_t WRAP = 256;
static const int32_t ANCHOR_TOLERANCE = 60;   // first anchoring: within 0.6 degrees
static const int32_t RECHECK_TOLERANCE = 150; // later: re-anchor if 1.5 degrees off the menu

static int32_t nearest_candidate(uint8_t low, int32_t reference) {
  int32_t k = (int32_t) std::lround((double) (reference - low) / WRAP);
  return low + k * WRAP;
}

void NilanCTS600::set_precise_register(const std::string &name, uint8_t reg) {
  int n = name.size() >= 2 && name[0] == 'T' ? std::atoi(name.c_str() + 1) : 0;
  if (n >= 1 && n <= 16 && reg >= 1 && reg <= 16)
    this->precise_reg_[n - 1] = reg;
}

void NilanCTS600::want_precise(const std::string &name) {
  if (name.size() < 2 || name[0] != 'T')
    return;
  int n = std::atoi(name.c_str() + 1);
  if (n >= 1 && n <= 16)
    this->precise_wanted_ |= 1u << (n - 1);
}

float NilanCTS600::precise_temperature(const std::string &name) const {
  int n = name.size() >= 2 && name[0] == 'T' ? std::atoi(name.c_str() + 1) : 0;
  if (n < 1 || n > 16 || !this->online_ || !(this->precise_valid_ & (1u << (n - 1))))
    return NAN;
  return this->precise_[n - 1] / 100.0f;
}

void NilanCTS600::handle_sensor_registers_(const uint8_t *data, uint8_t bytes) {
  for (int i = 0; i < 16; i++) {
    const uint16_t bit = 1u << i;
    if (!(this->precise_wanted_ & bit))
      continue;
    // Probe T(i+1) is read from its own register, or from the one set with `register:`.
    const int src = this->precise_reg_[i] ? this->precise_reg_[i] - 1 : i;
    if (2 * src + 1 >= bytes)
      continue;
    const uint8_t hi = data[2 * src], lo = data[2 * src + 1];
    // A register the controller does not fill reads 0x0000. Its low byte alone would "anchor" to
    // the multiple of 2.56 nearest the menu value (e.g. 20.48), so wait for a non-zero word first.
    if (!(this->precise_live_ & bit)) {
      if (hi == 0 && lo == 0)
        continue;
      this->precise_live_ |= bit;
    }
    const float menu = this->temperature("T" + std::to_string(i + 1));
    const bool have_menu = !std::isnan(menu);
    const int32_t anchor = have_menu ? (int32_t) std::lround(menu * 100) : 0;
    int32_t v;
    if (hi != 0) {
      v = (int16_t) ((hi << 8) | lo);  // a full value
    } else if (this->precise_valid_ & bit) {
      v = nearest_candidate(lo, this->precise_[i]);
      if (have_menu && std::abs(v - anchor) > RECHECK_TOLERANCE) {
        ESP_LOGW(TAG, "T%d: %.2f is %.1f degrees off the menu value %d, anchoring again", i + 1, v / 100.0f,
                 std::abs(v - anchor) / 100.0f, (int) (anchor / 100));
        v = nearest_candidate(lo, anchor);
      }
    } else {
      if (!have_menu)
        continue;  // wait for the SHOW DATA scan
      v = nearest_candidate(lo, anchor);
      if (std::abs(v - anchor) > ANCHOR_TOLERANCE) {
        ESP_LOGW(TAG, "T%d: low byte %u fits no value near the menu value %d", i + 1, lo, (int) (anchor / 100));
        continue;
      }
      ESP_LOGI(TAG, "T%d anchored: %.2f (menu %d)", i + 1, v / 100.0f, (int) (anchor / 100));
    }
    this->precise_[i] = v;
    this->precise_valid_ |= bit;
  }
}

float NilanCTS600::flow_value(const std::string &name) const {
  auto it = this->flows_.find(name);
  return it == this->flows_.end() ? NAN : (float) it->second;
}

void NilanCTS600::prune_unseen_() {
  auto prune = [this](auto &m, const char *prefix) {
    for (auto it = m.begin(); it != m.end();)
      it = this->seen_.count(prefix + it->first) ? std::next(it) : m.erase(it);
  };
  prune(this->temps_, "T:");
  prune(this->flows_, "F:");
  prune(this->info_, "I:");
}

std::string NilanCTS600::show_data_summary() const {
  std::string s;
  if (!this->status_.empty())
    s += "STATUS=" + this->status_ + " ";
  for (auto &kv : this->temps_)
    s += kv.first + "=" + std::to_string(kv.second) + "\xB0" "C ";
  for (auto &kv : this->flows_)
    s += kv.first + " flow=" + std::to_string(kv.second) + " ";
  for (auto &kv : this->info_)
    s += kv.first + "=" + kv.second + " ";
  return latin1_to_utf8(trim(s));
}

bool NilanCTS600::is_manual() const { return this->manual_active_; }

// ---------------------------------------------------------------------------
// public control API
// ---------------------------------------------------------------------------

bool NilanCTS600::refuse_(const char *what) const {
  if (!this->read_only_ && !this->listen_only_)
    return false;
  ESP_LOGW(TAG, "%s refused: %s", what, this->listen_only_ ? "listen only" : "read only");
  return true;
}

void NilanCTS600::press(uint8_t key) {
  if (this->refuse_("Key press"))
    return;
  this->begin_manual();
  if (this->manual_keys_.size() < 8)
    this->manual_keys_.push_back(key);
}

void NilanCTS600::begin_manual() {
  if (!this->steps_.empty() || this->settling_) {
    ESP_LOGD(TAG, "Manual mode aborts running macro");
    this->steps_.clear();
    this->settling_ = false;
    this->target_flow_ = this->target_thermostat_ = -1;
  }
  this->manual_active_ = true;
  this->manual_until_ = millis() + this->manual_timeout_;
}

void NilanCTS600::end_manual() {
  if (!this->manual_active_)
    return;
  this->manual_active_ = false;
  this->manual_keys_.clear();
  this->setpoint_requested_ = true;  // may have been changed by hand
  if (this->steps_.empty())
    this->append_(this->reset_menu_());
}

void NilanCTS600::set_flow(int level) {
  if (level < 1 || level > 4) {
    ESP_LOGW(TAG, "Illegal flow level %d", level);
    return;
  }
  this->pending_flow_ = level;
  this->target_flow_ = level;
}

void NilanCTS600::set_thermostat(int celsius) {
  if (celsius < 5 || celsius > 30) {
    ESP_LOGW(TAG, "Illegal thermostat value %d", celsius);
    return;
  }
  this->pending_thermostat_ = celsius;
  this->target_thermostat_ = celsius;
}

void NilanCTS600::set_mode(const std::string &mode) {
  // Order of the modes in the CTS600 menu, top to bottom.
  static const char *const modes[] = {"AUTO", "COOL", "HEAT"};
  for (int i = 0; i < 3; i++)
    if (mode == modes[i]) {
      this->pending_mode_ = i;
      return;
    }
  ESP_LOGW(TAG, "Illegal mode '%s'", mode.c_str());
}

void NilanCTS600::power_on() { this->pending_power_ = 1; }
void NilanCTS600::power_off() { this->pending_power_ = 0; }

void NilanCTS600::set_t15(float celsius) {
  if (std::isnan(celsius))
    return;
  if (celsius < T15_MIN || celsius > T15_MAX) {
    if (!this->t15_rejected_)
      ESP_LOGW(TAG, "Ignoring implausible T15 value %.1f, keeping the last good one", celsius);
    this->t15_rejected_ = true;
    return;
  }
  this->t15_rejected_ = false;
  this->t15_ = celsius;
  uint16_t ad = celsius_to_ad(celsius);
  if (ad != this->t15_ad_) {
    this->t15_ad_ = ad;
    this->t15_dirty_ = true;
  }
}

// ---------------------------------------------------------------------------
// macro engine
// ---------------------------------------------------------------------------

void NilanCTS600::run_step_() {
  Step s = std::move(this->steps_.front());
  this->steps_.pop_front();
  switch (s.type) {
    case Step::PRESS:
      this->queue_key_(s.key);
      this->last_poll_ = millis();
      break;
    case Step::SETTLE:
      this->settling_ = true;
      this->settle_polls_ = 0;
      this->fresh_ = 0;
      this->settle_snap_ = this->snapshot_();
      break;
    case Step::FUNC:
      if (!s.fn())
        this->abort_macro_("step failed");
      break;
  }
}

void NilanCTS600::push_front_(std::vector<Step> steps) {
  this->steps_.insert(this->steps_.begin(), std::make_move_iterator(steps.begin()),
                      std::make_move_iterator(steps.end()));
}

void NilanCTS600::append_(std::vector<Step> steps) {
  for (auto &s : steps)
    this->steps_.push_back(std::move(s));
}

std::vector<Step> NilanCTS600::press_(uint8_t key, int times) {
  std::vector<Step> v;
  for (int i = 0; i < times; i++) {
    v.push_back(Step{Step::PRESS, key, {}});
    v.push_back(Step{Step::SETTLE, 0, {}});
  }
  return v;
}

// Press ESC until the display stops changing: we are then at the top display.
std::vector<Step> NilanCTS600::reset_menu_(int tries) {
  std::vector<Step> v;
  v.push_back(this->func_([this, tries]() {
    auto before = std::make_shared<std::array<uint8_t, 64>>(this->snapshot_());
    std::vector<Step> nx = this->press_(KEY_ESC);
    nx.push_back(this->func_([this, before, tries]() {
      if (this->snapshot_() != *before && tries > 1)
        this->push_front_(this->reset_menu_(tries - 1));
      return true;
    }));
    this->push_front_(std::move(nx));
    return true;
  }));
  return v;
}

void NilanCTS600::abort_macro_(const char *why) {
  ESP_LOGW(TAG, "Menu macro aborted: %s (display '%s')", why, this->display_text().c_str());
  this->steps_.clear();
  this->settling_ = false;
  this->target_flow_ = this->target_thermostat_ = -1;
  this->append_(this->reset_menu_());
}

void NilanCTS600::start_pending_() {
  const uint32_t now = millis();
  if (this->read_only_ &&
      (this->pending_power_ >= 0 || (this->english_requested_ && !this->english_explicit_) || this->pending_mode_ >= 0 ||
       this->pending_thermostat_ >= 0 || this->pending_flow_ >= 0)) {
    ESP_LOGW(TAG, "Read only: dropping requested change (flow/setpoint/mode/power/language)");
    this->pending_power_ = this->pending_mode_ = this->pending_thermostat_ = this->pending_flow_ = -1;
    if (!this->english_explicit_)
      this->english_requested_ = false;
    this->target_flow_ = this->target_thermostat_ = -1;
  }
  if (this->pending_power_ >= 0) {
    this->macro_power_(this->pending_power_ == 1);
    this->pending_power_ = -1;
  } else if (this->english_requested_) {
    this->english_requested_ = false;
    this->english_explicit_ = false;
    this->macro_english_();
  } else if (this->pending_mode_ >= 0) {
    this->macro_mode_(this->pending_mode_);
    this->pending_mode_ = -1;
  } else if (this->pending_thermostat_ >= 0) {
    int t = this->pending_thermostat_;
    this->pending_thermostat_ = -1;
    this->macro_thermostat_(t);
  } else if (this->pending_flow_ >= 0) {
    int fl = this->pending_flow_;
    this->pending_flow_ = -1;
    if (fl == this->flow_)
      this->target_flow_ = -1;
    else
      this->macro_flow_(fl);
  } else if (this->setpoint_requested_) {
    this->setpoint_requested_ = false;
    this->macro_read_setpoint_();
  } else if (this->scan_requested_ || (this->scan_interval_ > 0 && now - this->last_scan_ >= this->scan_interval_)) {
    this->scan_requested_ = false;
    this->last_scan_ = now;
    if (this->thermostat_ < 0)
      this->setpoint_requested_ = true;
    this->macro_scan_();
  }
}

static std::string digits_only(const std::string &s) {
  std::string o;
  for (char c : s)
    if (is_digit(c))
      o += c;
  return o;
}

void NilanCTS600::macro_flow_(int target) {
  ESP_LOGD(TAG, "Setting flow level %d", target);
  this->target_flow_ = target;
  auto v = this->reset_menu_();
  v.push_back(this->func_([this, target]() {
    const int cur = this->flow_;
    if (cur < 0)
      return false;
    // Top display: ENTER = thermostat, ENTER = mode, ENTER = flow.
    auto nx = this->press_(KEY_ENTER, 3);
    nx.push_back(this->func_([this, cur, target]() {
      std::string blink = this->blink_text_();
      if (digits_only(blink) != std::to_string(cur)) {
        ESP_LOGW(TAG, "Flow input not entered (blinking '%s')", blink.c_str());
        return false;
      }
      const int d = target - cur;
      auto adj = this->press_(d > 0 ? KEY_UP : KEY_DOWN, std::abs(d));
      auto commit = this->press_(KEY_ENTER);
      adj.insert(adj.end(), std::make_move_iterator(commit.begin()), std::make_move_iterator(commit.end()));
      adj.push_back(this->func_([this]() {
        this->target_flow_ = -1;
        return true;
      }));
      this->push_front_(std::move(adj));
      return true;
    }));
    this->push_front_(std::move(nx));
    return true;
  }));
  this->append_(std::move(v));
}

void NilanCTS600::macro_thermostat_(int target) {
  ESP_LOGD(TAG, "Setting thermostat %d", target);
  this->target_thermostat_ = target;
  auto v = this->reset_menu_();
  v.push_back(this->func_([this, target]() {
    if (!this->at_top_display_())
      return false;
    auto nx = this->press_(KEY_ENTER);
    nx.push_back(this->func_([this, target]() {
      // Start from the blinking value: without a heating coil the top display
      // shows the room temperature, not the setpoint.
      int cur;
      if (!this->read_blinking_setpoint_(cur)) {
        ESP_LOGW(TAG, "Thermostat input not entered (blinking '%s')", latin1_to_utf8(this->blink_text_()).c_str());
        return false;
      }
      this->thermostat_ = cur;
      const int d = target - cur;
      auto adj = this->press_(d > 0 ? KEY_UP : KEY_DOWN, std::abs(d));
      adj.push_back(this->func_([this, target]() {
        int now_at;
        if (!this->read_blinking_setpoint_(now_at) || now_at != target) {
          ESP_LOGW(TAG, "Setpoint did not reach %d, not saving", target);
          return false;
        }
        auto commit = this->press_(KEY_ENTER);
        commit.push_back(this->func_([this, target]() {
          this->thermostat_ = target;
          this->target_thermostat_ = -1;
          this->push_front_(this->reset_menu_());
          return true;
        }));
        this->push_front_(std::move(commit));
        return true;
      }));
      this->push_front_(std::move(adj));
      return true;
    }));
    this->push_front_(std::move(nx));
    return true;
  }));
  this->append_(std::move(v));
}

// Open the setpoint field, read the blinking value and leave again with ESC.
void NilanCTS600::macro_read_setpoint_() {
  ESP_LOGD(TAG, "Reading setpoint");
  auto v = this->reset_menu_();
  v.push_back(this->func_([this]() {
    if (!this->at_top_display_())
      return true;  // e.g. switched off; retried at the next scan while unknown
    auto nx = this->press_(KEY_ENTER);
    nx.push_back(this->func_([this]() {
      int cur;
      if (this->read_blinking_setpoint_(cur))
        this->thermostat_ = cur;
      this->push_front_(this->reset_menu_());
      return true;
    }));
    this->push_front_(std::move(nx));
    return true;
  }));
  this->append_(std::move(v));
}

void NilanCTS600::macro_mode_(int index) {
  ESP_LOGD(TAG, "Setting mode index %d", index);
  // Position based, so it works whatever the menu language is.
  auto v = this->reset_menu_();
  auto add = [&v](std::vector<Step> s) {
    v.insert(v.end(), std::make_move_iterator(s.begin()), std::make_move_iterator(s.end()));
  };
  add(this->press_(KEY_ENTER));  // thermostat
  add(this->press_(KEY_ENTER));  // mode
  add(this->press_(KEY_UP, 3));  // to the top (AUTO)
  add(this->press_(KEY_DOWN, index));
  add(this->press_(KEY_ENTER));  // commit
  this->append_(std::move(v));
}

void NilanCTS600::macro_power_(bool on) {
  ESP_LOGD(TAG, "Power %s", on ? "ON" : "OFF");
  auto v = this->reset_menu_();
  auto p = this->press_(on ? KEY_ON : KEY_OFF);
  v.insert(v.end(), std::make_move_iterator(p.begin()), std::make_move_iterator(p.end()));
  this->append_(std::move(v));
}

void NilanCTS600::macro_scan_() {
  ESP_LOGV(TAG, "Scanning SHOW DATA menu");
  auto v = this->reset_menu_();
  auto up = this->press_(KEY_UP);
  v.insert(v.end(), std::make_move_iterator(up.begin()), std::make_move_iterator(up.end()));
  v.push_back(this->func_([this]() {
    // English "SHOW DATA" or Danish "VIS DATA"; both are view-only lists.
    const std::string title = this->joined_latin1_();
    if (title.rfind("SHOW/DATA", 0) != 0 && title.rfind("VIS/DATA", 0) != 0) {
      ESP_LOGD(TAG, "SHOW DATA menu not found (unknown menu language?): '%s'", this->display_text().c_str());
      this->push_front_(this->reset_menu_());
      return true;
    }
    auto nx = this->press_(KEY_ENTER);
    auto items = this->scan_item_(0);
    nx.insert(nx.end(), std::make_move_iterator(items.begin()), std::make_move_iterator(items.end()));
    this->push_front_(std::move(nx));
    return true;
  }));
  this->append_(std::move(v));
}

std::vector<Step> NilanCTS600::scan_item_(int n) {
  std::vector<Step> v;
  v.push_back(this->func_([this, n]() {
    if (n == 0)
      this->seen_.clear();
    this->parse_show_data_item_();
    auto before = std::make_shared<std::array<uint8_t, 64>>(this->snapshot_());
    auto nx = this->press_(KEY_DOWN);
    nx.push_back(this->func_([this, before, n]() {
      if (this->snapshot_() == *before || n >= 40) {
        this->prune_unseen_();  // a full scan: drop items the list no longer shows
        this->push_front_(this->reset_menu_());  // end of list
      }
      else
        this->push_front_(this->scan_item_(n + 1));
      return true;
    }));
    this->push_front_(std::move(nx));
    return true;
  }));
  return v;
}

std::vector<Step> NilanCTS600::cycle_find_(uint8_t key, const std::string &match, int tries,
                                           std::function<void()> on_fail) {
  std::vector<Step> v;
  v.push_back(this->func_([this, key, match, tries, on_fail]() {
    std::string blink = this->blink_text_();
    if (blink.find(match) != std::string::npos) {
      auto nx = this->press_(KEY_ENTER);
      nx.push_back(this->func_([]() {
        ESP_LOGI(TAG, "Menu language set to English");
        return true;
      }));
      this->push_front_(std::move(nx));
      return true;
    }
    if (tries <= 0) {
      on_fail();
      return true;
    }
    auto nx = this->press_(key);
    nx.push_back(this->func_([this, key, match, tries, on_fail, blink]() {
      if (this->blink_text_() == blink)
        on_fail();  // reached the end of the list
      else
        this->push_front_(this->cycle_find_(key, match, tries - 1, on_fail));
      return true;
    }));
    this->push_front_(std::move(nx));
    return true;
  }));
  return v;
}

// Step DOWN from the top display until the language entry shows up.
std::vector<Step> NilanCTS600::find_language_menu_(int tries) {
  std::vector<Step> v;
  v.push_back(this->func_([this, tries]() {
    auto before = std::make_shared<std::array<uint8_t, 64>>(this->snapshot_());
    auto nx = this->press_(KEY_DOWN);
    nx.push_back(this->func_([this, before, tries]() {
      if (this->at_language_menu_()) {
        if (this->joined_latin1_().find("ENGLISH") != std::string::npos) {
          this->push_front_(this->reset_menu_());  // already English
          return true;
        }
        auto found = this->press_(KEY_ENTER);
        auto search_down = [this]() {
          this->push_front_(this->cycle_find_(KEY_DOWN, "ENGLISH", 10, [this]() {
            ESP_LOGW(TAG, "Could not find ENGLISH in the language menu");
            this->push_front_(this->press_(KEY_ESC));
          }));
        };
        auto up = this->cycle_find_(KEY_UP, "ENGLISH", 10, search_down);
        auto back = this->reset_menu_();
        found.insert(found.end(), std::make_move_iterator(up.begin()), std::make_move_iterator(up.end()));
        found.insert(found.end(), std::make_move_iterator(back.begin()), std::make_move_iterator(back.end()));
        this->push_front_(std::move(found));
      } else if (tries <= 1 || this->snapshot_() == *before) {
        ESP_LOGW(TAG, "Language menu not found, menu language unchanged");
        this->push_front_(this->reset_menu_());
      } else {
        this->push_front_(this->find_language_menu_(tries - 1));
      }
      return true;
    }));
    this->push_front_(std::move(nx));
    return true;
  }));
  return v;
}

void NilanCTS600::macro_english_() {
  ESP_LOGD(TAG, "Selecting English menu language");
  this->english_done_ = true;
  this->append_(this->reset_menu_());
  this->append_(this->find_language_menu_(15));
}

// ---------------------------------------------------------------------------
// listen-only mode: decode the original panel <-> controller traffic
// ---------------------------------------------------------------------------

void NilanCTS600::set_listen_only(bool b) {
  if (b == this->listen_only_)
    return;
  this->listen_only_ = b;
  this->rx_.clear();
  this->req_.clear();
  this->steps_.clear();
  this->settling_ = false;
  this->waiting_ = false;
  this->online_ = false;
  // As panel, start with a fresh handshake.
  this->initialized_ = false;
  this->init_in_flight_ = false;
  this->init_retry_at_ = 0;
  ESP_LOGI(TAG, "%s", b ? "Listen only: not transmitting" : "Panel mode: this device is now the bus master");
}

void NilanCTS600::listen_loop_(uint32_t now) {
  uint8_t b;
  while (this->available() && this->read_byte(&b)) {
    this->rx_.push_back(b);
    this->last_rx_ = now;
  }
  if (this->online_ && now - this->last_rx_ > 5000) {
    ESP_LOGW(TAG, "Bus silent for 5 s");
    this->online_ = false;
  }
  while (!this->rx_.empty()) {
    // A frame is either the panel's request or the controller's response.
    // Try both lengths; the CRC decides.
    int lr = request_length(this->rx_, this->unit_);
    int la = expected_length(this->rx_, this->unit_);
    if (lr < 0 && la < 0) {
      this->rx_.erase(this->rx_.begin());
      this->dropped_bytes_++;
      continue;
    }
    int len = 0;
    bool need_more = false;
    for (int cand : {lr, la}) {
      if (cand == 0) {
        need_more = true;
        continue;
      }
      if (cand < 0)
        continue;
      if ((int) this->rx_.size() < cand) {
        need_more = true;
        continue;
      }
      if (crc_ok(this->rx_.data(), cand)) {
        len = cand;
        break;
      }
    }
    if (len == 0) {
      // Wait for more bytes unless the line went quiet or the buffer grew too long.
      if (need_more && this->rx_.size() < 600 && now - this->last_rx_ < 20)
        break;
      this->crc_errors_++;
      this->rx_.erase(this->rx_.begin());
      this->dropped_bytes_++;
      continue;
    }
    std::vector<uint8_t> f(this->rx_.begin(), this->rx_.begin() + len);
    this->rx_.erase(this->rx_.begin(), this->rx_.begin() + len);
    this->frames_seen_++;
    this->handle_sniffed_(f);
  }
}

void NilanCTS600::handle_sniffed_(const std::vector<uint8_t> &f) {
  const uint8_t fc = f[1];
  const bool wiro = (fc == FC_WI_RO_REGS || fc == FC_WI_RO_BITS);
  bool request;
  if (wiro)
    request = is_wiro_request(f.data());
  else if (fc == FC_REPORT_SLAVE_ID)
    request = f.size() == 4;
  else if (fc == FC_READ_HOLDING || fc == FC_READ_INPUT)
    request = f.size() == 8;
  else
    request = false;  // 0x06 echoes the request; treat it as the answer

  if (request) {
    if (wiro) {
      uint16_t addr = (f[2] << 8) | f[3];
      uint16_t v = (f[8] << 8) | f[9];
      if (addr == REG_KEYS) {
        if (v != 0 && this->last_panel_key_ == 0)
          this->panel_key_presses_++;
        if (v != this->last_panel_key_) {
          ESP_LOGD(TAG, "Panel key bitmap 0x%02X", v);
        }
        this->last_panel_key_ = v;
      } else if (addr == REG_T15) {
        this->panel_t15_ = ad_to_celsius(v);
      }
    } else {
      ESP_LOGI(TAG, "Panel request: function 0x%02X", fc);
    }
    return;
  }
  if (!this->online_)
    ESP_LOGI(TAG, "Listen only: controller is answering the panel");
  this->online_ = true;
  this->handle_frame_(f);
}

}  // namespace nilan_cts600
}  // namespace esphome
