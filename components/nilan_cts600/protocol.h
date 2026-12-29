// Nilan CTS600 panel <-> controller protocol helpers.
// Pure C++ (no ESPHome dependencies) so it can be unit tested on a PC.
//
// Protocol summary (reverse engineered by frodef/nilan-cts600-homeassistant):
//   RS-485, 19200 baud, 8N2. The panel is the bus master, the controller
//   answers on unit address 3. Frames are Modbus-RTU shaped with the Modbus
//   CRC-16, but sent HIGH byte first (the working Python driver appends the
//   byte-swapped value pymodbus returns), and the controller is driven through two
//   custom function codes:
//     0x42 (66) "write input / read output registers": panel writes the key
//          bitmap to register 0x100 (or the T15 room temperature to 0x2A) and
//          the controller answers with a chunk of its output buffer, typically
//          display text (0x200..) .
//     0x41 (65) same, but the answer is a chunk of output bits (LED at 0x100).
//   Start-up: 0x11 Report Slave ID, 0x03 read 0x102, 0x06 write 0x5C to 0x104.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace esphome {
namespace nilan_cts600 {
namespace proto {

static const uint8_t FC_READ_HOLDING = 3;
static const uint8_t FC_READ_INPUT = 4;
static const uint8_t FC_PRESET_SINGLE = 6;
static const uint8_t FC_REPORT_SLAVE_ID = 17;
static const uint8_t FC_WI_RO_BITS = 65;
static const uint8_t FC_WI_RO_REGS = 66;

static const uint16_t REG_KEYS = 0x100;
static const uint16_t REG_T15 = 0x2A;
static const uint16_t REG_DISPLAY = 0x200;
static const uint16_t BIT_LED = 0x100;
static const uint16_t REMOTE_VERSION = 0x5C;

inline uint16_t crc16(const uint8_t *data, size_t len) {
  uint16_t crc = 0xFFFF;
  for (size_t i = 0; i < len; i++) {
    crc ^= data[i];
    for (int b = 0; b < 8; b++) crc = (crc & 1) ? (crc >> 1) ^ 0xA001 : crc >> 1;
  }
  return crc;
}

inline void push16(std::vector<uint8_t> &f, uint16_t v) {
  f.push_back(v >> 8);
  f.push_back(v & 0xFF);
}

// CRC byte order on the wire: high byte first, as in the proven Python driver.
inline void append_crc(std::vector<uint8_t> &f) {
  uint16_t c = crc16(f.data(), f.size());
  f.push_back(c >> 8);
  f.push_back(c & 0xFF);
}

// Build a request frame (CRC included).
inline std::vector<uint8_t> build_request(uint8_t unit, uint8_t fc, uint16_t addr,
                                          const std::vector<uint16_t> &values) {
  std::vector<uint8_t> f{unit, fc};
  switch (fc) {
    case FC_REPORT_SLAVE_ID:
      break;
    case FC_READ_HOLDING:
    case FC_READ_INPUT:
      push16(f, addr);
      push16(f, values.empty() ? 1 : values[0]);  // count
      break;
    case FC_PRESET_SINGLE:
      push16(f, addr);
      push16(f, values.empty() ? 0 : values[0]);
      break;
    case FC_WI_RO_REGS:
    case FC_WI_RO_BITS:
      push16(f, addr);
      push16(f, values.size());
      push16(f, values.size() * 2);
      for (auto v : values) push16(f, v);
      break;
  }
  append_crc(f);
  return f;
}

// Total length of the response frame in buf, 0 if more bytes are needed,
// -1 if the bytes cannot be the start of a valid response.
inline int expected_length(const std::vector<uint8_t> &buf, uint8_t unit) {
  if (buf.empty()) return 0;
  if (buf[0] != unit) return -1;
  if (buf.size() < 2) return 0;
  uint8_t fc = buf[1];
  if (fc & 0x80) return 5;  // exception response
  switch (fc) {
    case FC_REPORT_SLAVE_ID:
    case FC_READ_HOLDING:
    case FC_READ_INPUT:
      if (buf.size() < 3) return 0;
      return 3 + buf[2] + 2;
    case FC_PRESET_SINGLE:
      return 8;
    case FC_WI_RO_REGS:
    case FC_WI_RO_BITS: {
      if (buf.size() < 8) return 0;
      int n = (buf[6] << 8) | buf[7];
      if (n > 512) return -1;
      return 8 + n + 2;
    }
    default:
      return -1;
  }
}

// Length of the panel's request frame in buf (the other direction): 0 if more
// bytes are needed, -1 if it cannot be a request.
inline int request_length(const std::vector<uint8_t> &buf, uint8_t unit) {
  if (buf.empty()) return 0;
  if (buf[0] != unit) return -1;
  if (buf.size() < 2) return 0;
  switch (buf[1]) {
    case FC_REPORT_SLAVE_ID:
      return 4;
    case FC_READ_HOLDING:
    case FC_READ_INPUT:
    case FC_PRESET_SINGLE:
      return 8;
    case FC_WI_RO_REGS:
    case FC_WI_RO_BITS: {
      if (buf.size() < 8) return 0;
      int n = (buf[6] << 8) | buf[7];
      if (n > 512) return -1;
      return 8 + n + 2;
    }
    default:
      return -1;
  }
}

// For 0x41/0x42 frames, which have the same shape both ways: a request carries
// count 16-bit values (byte count = 2 x count), a response count bytes.
inline bool is_wiro_request(const uint8_t *f) {
  int count = (f[4] << 8) | f[5];
  int bytes = (f[6] << 8) | f[7];
  return count > 0 && bytes == 2 * count;
}

// Accepts either byte order, so a standard-Modbus controller also works.
inline bool crc_ok(const uint8_t *frame, size_t len) {
  if (len < 4) return false;
  uint16_t c = crc16(frame, len - 2);
  uint8_t a = frame[len - 2], b = frame[len - 1];
  return (a == (c >> 8) && b == (c & 0xFF)) || (a == (c & 0xFF) && b == (c >> 8));
}

// Nilan display code page -> Latin-1 (from the reverse-engineered integration).
inline uint8_t map_char(uint8_t b) {
  switch (b) {
    case 8: return 198;    // Æ
    case 9: return 216;    // Ø
    case 10: return 197;   // Å
    case 11: return 196;   // Ä
    case 12: return 214;   // Ö
    case 13: return 218;
    case 223: return 176;  // °
    default: return b;
  }
}

inline std::string latin1_to_utf8(const std::string &in) {
  std::string out;
  for (unsigned char c : in) {
    if (c < 0x80) {
      out += (char) c;
    } else {
      out += (char) (0xC0 | (c >> 6));
      out += (char) (0x80 | (c & 0x3F));
    }
  }
  return out;
}

inline std::string trim(const std::string &s) {
  size_t a = s.find_first_not_of(' ');
  if (a == std::string::npos) return "";
  size_t b = s.find_last_not_of(' ');
  return s.substr(a, b - a + 1);
}

inline bool is_digit(char c) { return c >= '0' && c <= '9'; }

// Top display contains the flow level as ">n<". Returns -1 if not found.
inline int parse_flow(const std::string &d) {
  for (size_t i = 0; i + 2 < d.size(); i++) {
    if (d[i] == '>' && is_digit(d[i + 1])) {
      size_t j = i + 1;
      int v = 0;
      while (j < d.size() && is_digit(d[j])) v = v * 10 + (d[j++] - '0');
      if (j < d.size() && d[j] == '<') return v;
    }
  }
  return -1;
}

// Integer directly before "°C" (Latin-1 0xB0 'C'). Returns false if absent.
inline bool parse_celsius(const std::string &d, int &out) {
  size_t p = d.find("\xB0" "C");
  if (p == std::string::npos || p == 0) return false;
  size_t s = p;
  while (s > 0 && is_digit(d[s - 1])) s--;
  if (s == p) return false;
  bool neg = s > 0 && d[s - 1] == '-';
  int v = std::stoi(d.substr(s, p - s));
  out = neg ? -v : v;
  return true;
}

// Map a Celsius value to the CTS600's internal T15 A/D representation.
inline uint16_t celsius_to_ad(float c) {
  float v = (56.25f - c) / ((34.0f - 12.0f) / (328.0f - 168.0f));
  if (v < 0) v = 0;
  if (v > 65535) v = 65535;
  return (uint16_t) (v + 0.5f);
}

inline float ad_to_celsius(uint16_t ad) { return 56.25f - ad * ((34.0f - 12.0f) / (328.0f - 168.0f)); }

}  // namespace proto
}  // namespace nilan_cts600
}  // namespace esphome
