# ESPHome component for the Nilan CTS600 panel

> **Untested on real hardware.** The protocol code matches frodef's Python driver byte for byte and passes a PC simulator of the controller, but it has not yet talked to a real Nilan unit. Use it at your own risk. The default config only listens and never transmits.

An [ESPHome](https://esphome.io) external component that emulates the wall panel of a **Nilan Comfort ventilation unit with a CTS600 controller** (the older model with a 2×8 text display and 6 buttons) over RS-485, so Home Assistant can read and set flow level, setpoint, mode and on/off, and read the temperatures.

## Status

| What | State |
|---|---|
| Frame format, CRC, display code page | Matches frodef's driver byte for byte |
| Menu macros (flow, setpoint, mode, SHOW DATA) | Pass the simulator; English menu names are guesses |
| Real hardware | **Not tested.** First unit flashed in listen-only mode, not yet on a bus |

Issues and reports from owners of a CTS600 are welcome.

## Hardware

- M5Stack **ATOM Lite** (C008, ESP32-PICO-D4) + **Atomic RS485 Base** (A131), on the old panel cable. RX GPIO22, TX GPIO19; the base switches direction itself and can take the cable's 12 V.
- Panel cable: 12 V, GND, A, B. **Measure first**; never put 12 V on A/B.
- The original panel and this device are both bus masters: while the panel is connected, keep **Listen only** on.

## Use

In the ESPHome Device Builder, a device flashed with `nilan-bus.yaml` shows up under *Discovered* and **Take control** creates the config. Or write it yourself:

```yaml
substitutions:
  name: nilan
  friendly_name: Nilan
  room_temp_entity: sensor.my_room_temperature   # sent as T15 once the original panel is gone

packages:
  nilan:
    url: https://github.com/jenshenneberg/esphome-nilan-cts600
    ref: main
    files: [nilan-bus.yaml]
    refresh: always

wifi:
  ssid: !secret wifi_ssid
  password: !secret wifi_password
```

Safety switches (both on after the first flash, kept across restarts):

- **Listen only**: never transmits; decodes the original panel's traffic (display, flow, temperature, LED, key presses). Every screen lands in the history of the *Display* sensor.
- **Read only**: acting as the panel, polls and reads but refuses every change. T15 is still sent.

## Protocol in short

RS-485 19200 8N2, panel is master, controller on address 3. Modbus-RTU-like frames with the CRC sent high byte first; custom function codes 0x41/0x42 carry the key bitmap and return display rows or LED bits. There are no setting registers: all control is done by walking the menu. Details in `components/nilan_cts600/protocol.h`.

## Simulator

```sh
cd tests/nilan_cts600
g++ -std=c++17 -I. -include cstring sim.cpp ../../components/nilan_cts600/nilan_cts600.cpp -o /tmp/nilan-sim && /tmp/nilan-sim
```

## Credits

Protocol reverse engineered by [frodef/nilan-cts600-homeassistant](https://github.com/frodef/nilan-cts600-homeassistant) (Unlicense). This is an independent C++ implementation for ESPHome.

## Licence

MIT, see `LICENSE`.
