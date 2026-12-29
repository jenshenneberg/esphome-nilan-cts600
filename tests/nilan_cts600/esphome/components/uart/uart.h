#pragma once
#include <cstdint>
#include <cstddef>
namespace esphome { namespace uart {
enum UARTParityOptions { UART_CONFIG_PARITY_NONE };
struct Bus { virtual bool available() = 0; virtual bool read_byte(uint8_t *b) = 0; virtual void write(const uint8_t *d, size_t n) = 0; };
class UARTDevice { public:
  Bus *bus_{nullptr};
  bool available() { return bus_->available(); }
  bool read_byte(uint8_t *b) { return bus_->read_byte(b); }
  void write_array(const uint8_t *d, size_t n) { bus_->write(d, n); }
  void flush() {}
  void check_uart_settings(uint32_t, uint8_t = 1, UARTParityOptions = UART_CONFIG_PARITY_NONE, uint8_t = 8) {}
}; } }
