#pragma once
#include <cstdint>
namespace esphome {
class Component { public: virtual ~Component() {} virtual void setup() {} virtual void loop() {} virtual void dump_config() {} virtual float get_setup_priority() const { return 0; } };
namespace setup_priority { const float DATA = 600; }
class GPIOPin { public: virtual void setup() {} virtual void digital_write(bool) {} };
}
