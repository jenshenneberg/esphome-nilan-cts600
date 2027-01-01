# ESPHome component for the Nilan CTS600 panel

An [ESPHome](https://esphome.io) external component that takes the place of the wall panel of a **Nilan ventilation unit with a CTS600 controller** (the older panel with a 2×8 text display and six buttons). It talks RS-485 to the controller as the panel does, so Home Assistant can read the display, the temperatures and the fan levels, and set the fan level and the setpoint.

## Status

| What | State |
|---|---|
| Hardware | In daily use on one Nilan Comfort 300 (controller `6551720001`, software 1.31 / 0.92) since 29 Dec 2026, as its only panel, on an M5Stack ATOM Lite with the Atomic RS485 Base. It runs that unit's ventilation from Home Assistant |
| Reading | Display, mode, fan level, status and the SHOW DATA list (T-probes, fan levels), in Danish and English menus: work on that unit |
| Setting the fan level and mode | Work on that unit |
| Menu language | Switching to English works on that unit |
| Temperatures with decimals | Work on that unit, to 0.01 °C: T3, T4, T8, T15, and the supply air T2 read from register T7 (`register: 7`, see [Temperatures with decimals](#temperatures-with-decimals)) |
| Setpoint, on/off | Pass the PC simulator; not yet tried on hardware |
| Other CTS600 units | Not tried yet. A Comfort 300 EC is next. Reports and issues are welcome |

Use at your own risk. After the first flash the device only listens and never transmits (see [Safety switches](#safety-switches)).

## Hardware

[`example.yaml`](example.yaml) is for an M5Stack **ATOM Lite** (C008) with the **Atomic RS485 Base** (A131). The base takes 6–24 V and switches the RS-485 direction itself, so it runs on the panel cable alone. Any ESP32 with an RS-485 transceiver works: see [Other boards](#other-boards).

The panel cable has four wires. On the CTS600 controller board they go to connector CN6:

| CN6 | Signal | ATOM RS485 Base |
|---|---|---|
| 1 | +12 V | DC 12V |
| 2 | A | A |
| 3 | B | B |
| 4 | GND | GND |

Wire colours differ between installations. **Measure first**: about +12 V DC between 12 V and GND, and never 12 V on A or B. If the controller does not answer, swap A and B.

The panel's own plug (about 5 mm pitch) does not fit the base's 3.96 mm socket: move the wires, or make a short adapter. The original panel holds the room probe **T15**; once the panel is gone, the component sends a Home Assistant temperature sensor as T15 instead.

## Quick start (ATOM Lite + RS485 Base)

1. Copy [`example.yaml`](example.yaml) into your ESPHome folder. Set the names, the T15 sensor (`entity_id` of the `homeassistant` sensor) and the secrets, and drop the entities you don't want. Entity names set the Home Assistant entity IDs.
2. Flash it once over USB, then over the air.
3. Connect the base to the panel cable, with the original panel still connected and **Listen only** on: the *Display* sensor should follow the panel.
4. Remove the original panel and switch **Listen only** off. *Controller online* should come on, with **Read only** still on.
5. When everything reads correctly, switch **Read only** off to allow changes.

It is one self-contained file, as with ESPHome's built-in components: the component comes from this repository through `external_components`, and everything else (board, bus, entities, the ATOM's LED and button) is in your own config. Pin a release tag instead of `@main` for a device you don't want to change under you.

## Safety switches

Both are on after the first flash and keep their state across restarts.

- **Listen only**: never transmits. It decodes the original panel's traffic: display, fan level, temperature, LED, key presses. The original panel and this device are both bus masters, so keep this on while the original panel is connected.
- **Read only**: acting as the panel, it polls and reads but refuses every change (fan level, setpoint, mode, on/off, key presses). T15 is still sent. The one exception is the *Set menu language to English* button, which changes no ventilation setting.

## Menu language

The SHOW DATA scan reads the English (`SHOW DATA`) and Danish (`VIS DATA`) lists. The menu macros for fan level, setpoint and mode look for English screen names, so switch the controller to English once with the button, or set `force_english: true`. The change is reversible in the controller's own menu.

## Other boards

Use [`example.yaml`](example.yaml) and change the board and the UART pins; leave out the ATOM's LED and button. The minimum is the component, a UART at 19200 8N2, and the entities you want:

```yaml
external_components:
  - source: github://jenshenneberg/esphome-nilan-cts600@main
    components: [nilan_cts600]

uart:
  id: nilan_bus
  rx_pin: GPIO16
  tx_pin: GPIO17
  baud_rate: 19200
  stop_bits: 2

nilan_cts600:
  id: nilan
  uart_id: nilan_bus
  flow_control_pin: GPIO4   # only if your transceiver needs DE/RE switching
  t15_sensor: room_temp     # a sensor, e.g. platform homeassistant

switch:
  - platform: nilan_cts600
    listen_only: { name: "Listen only" }
    read_only: { name: "Read only" }
```

## Configuration reference

### Hub (`nilan_cts600:`)

| Option | Default | |
|---|---|---|
| `uart_id` | | 19200 baud, 8 data bits, no parity, 2 stop bits |
| `address` | 3 | Controller address |
| `flow_control_pin` | | DE/RE pin of the transceiver, if it has one |
| `t15_sensor` | | Sensor sent to the controller as the room temperature T15 (5–40 °C) |
| `t15_interval` | 60s | How often T15 is sent |
| `poll_interval` | 200ms | Panel poll rate |
| `response_timeout` | 200ms | |
| `scan_interval` | 60s | How often the SHOW DATA list is read (view only) |
| `precise_interval` | 10s | How often the sensor registers are read for the `tN_precise` sensors |
| `sensor_probe_interval` | 0s (off) | Log the 16 raw sensor registers at INFO level, to find which registers hold data (see `register` below). While any `tN_precise` sensor is used, every read is logged (every `precise_interval`) |
| `force_english` | true | Switch the menu language to English at start-up (refused in read only) |
| `manual_timeout` | 30s | Pause after a raw key press before the macros resume |
| `listen_only`, `read_only` | false | Start values when the switches below are not used |
| `status_led` | | An RGB light: blue = listen only, green = running the bus, red = controller not answering |

### Platforms

All take `platform: nilan_cts600`, and each key takes the usual entity options (`name`, `icon`, `disabled_by_default`, …).

| Platform | Keys |
|---|---|
| `switch` | `listen_only`, `read_only` (both `restore_mode: RESTORE_DEFAULT_ON`) |
| `select` | `mode`: `Auto`, `Cooling`, `Heating` (read from the top display; set through the mode menu) |
| `number` | `fan_level` (1–4), `setpoint` (5–30 °C, read once a minute) |
| `sensor` | `display_temperature`, `t1` … `t16` (probes from the SHOW DATA list; which ones exist depends on the unit), `t1_precise` … `t16_precise` (the same probes with two decimals; option `register: 1`–`16` reads another input register, see below), `supply_fan_level`, `extract_fan_level`, `panel_room_temperature` and `panel_key_presses` (listen only), `bus_frames`, `bus_crc_errors` |
| `text_sensor` | `display` (rows joined by ` / `; its history shows every screen), `mode` (the raw word, also `OFF`), `status` (what the unit is doing in plain words: `Heat recovery` = bypass closed, `Cooling (bypass open)`; the raw word stays in `data`), `data` (the whole SHOW DATA list as one text), `led`, `controller` |
| `binary_sensor` | `online`, `bypass_open` (from the panel LED: steady = bypass damper open) |
| `button` | `set_menu_english`, `scan_data` |

Action `nilan_cts600.next_fan_level` steps the fan level 1 → 4 → 1 (the ATOM button in `example.yaml`; refused while listen only or read only is on).

In lambdas the hub (`id(nilan)`) also offers `flow()`, `set_flow(level)`, `set_thermostat(celsius)`, `set_mode("AUTO")`, `power_on()`, `power_off()`, `press(key)` and `is_listen_only()`; see `components/nilan_cts600/nilan_cts600.h`.

### Temperatures with decimals

SHOW DATA gives whole degrees. The `tN_precise` sensors read the controller's input registers instead (function 0x04, registers 0–15 = T1–T16, hundredths of a degree), as found by [jasuomi/cts600](https://github.com/jasuomi/cts600). The controller sends only the low byte of each value, which fixes it only to one of a series 2.56 °C apart. The component picks the candidate within 0.6 °C of the whole-degree SHOW DATA value, then follows the nearest candidate to the previous reading, and anchors again if it drifts more than 1.5 °C from the menu value. So a `tN_precise` sensor needs its probe in SHOW DATA, and stays unknown until the first scan. Not every probe has a register: a register the controller doesn't fill reads 0x0000, and its sensor stays unknown until the register holds a non-zero word. Before that rule, such a register showed the multiple of 2.56 nearest the menu value (20.48 for a supply air of 21 °C).

#### When a probe sits on another register: `register`

On some units the SHOW DATA name and the register don't match. A `tN_precise` sensor then takes `register:` (1–16, in T-numbering), and is read from that register while it stays anchored on the SHOW DATA value of `tN`:

```yaml
sensor:
  - platform: nilan_cts600
    t2:
      name: "Supply air (T2)"
    t2_precise:
      name: "Supply air (T2) precise"
      register: 7   # this unit has its supply probe on T7
```

To find out which registers hold data, set `sensor_probe_interval` (e.g. `60s`): every register read is then logged as raw words at INFO level, like `T1=0000 T2=0000 T3=002E … T7=0017 …`. A register that follows a SHOW DATA value over a few hours is the one to use; remove the option again afterwards.

Why the numbers can differ: Nilan's installation manual for the Comfort EC with CTS600 says that once a heating coil is selected in the service menu, **T7 is the supply probe** (in the supply duct, ½–1 m after the unit) and T2 is dropped ("Efter tilvalg af en varmeflade er T7 indblæsningsføler", "T2 annulleres når elvarmefladen vælges i servicemenuen"). The CTS602 register list in [jascdk/Nilan_Homeassistant](https://github.com/jascdk/Nilan_Homeassistant) also calls T7 "Inlet".

#### Results on a Comfort 300 (controller `6551720001`, sw 1.31 / 0.92, no heating coil fitted), 1 Jan 2027

- Registers with data: T3, T4, T7, T8, T10 and T15. The high byte is always 0.
- **T2's register is empty** (always `0000`), although SHOW DATA lists "INLET T2". **T7 holds the supply air:** it rose from 20.71 to 20.76 °C while SHOW DATA showed T2 = 21. On this unit, use `t2_precise` with `register: 7`.
- T10 reads the same word on every read (24.00 °C); what it is, is not known.
- T3, T4 and T8 change in steps of 0.01 °C (most changes 0.01–0.03 °C between reads 15 s apart), so the registers carry real hundredths; the noise is a few hundredths. They follow the whole-degree values within ±0.6 °C, as expected next to rounded values, with no jumps over a full day.
- T15 is the value the component sends to the controller (`t15_sensor`), so it has the resolution of that source; it matched within 0.03 °C.

Other units (heat-pump models, other software versions) may use other registers: [jasuomi/cts600](https://github.com/jasuomi/cts600) has its supply probe on T14. Reports are welcome.

## Protocol in short

RS-485 19200 8N2. The panel is the bus master and the controller is on address 3. Frames are Modbus-RTU-like, with the CRC sent high byte first. Custom function codes 0x41/0x42 carry the key bitmap and return the display rows or the LED bits. There are no setting registers: every change is made by walking the menu as a person would. Details are in `components/nilan_cts600/protocol.h`.

## Simulator

A PC model of the controller (menus, keys, display, SHOW DATA) tests the hub without hardware:

```sh
cd tests/nilan_cts600
g++ -std=c++17 -I. -include cstring sim.cpp ../../components/nilan_cts600/nilan_cts600.cpp -o /tmp/nilan-sim && /tmp/nilan-sim
```

CI runs it, plus an ESPHome build of `example.yaml` (with every platform, `tests/build/ci.yaml`), on every push.

## Credits

The protocol was reverse engineered by [frodef/nilan-cts600-homeassistant](https://github.com/frodef/nilan-cts600-homeassistant) (Unlicense). This is an independent C++ implementation for ESPHome.

## Licence

MIT, see [`LICENSE`](LICENSE).
