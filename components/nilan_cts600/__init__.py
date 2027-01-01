"""Nilan CTS600 control panel emulator for ESPHome.

Talks to the CTS600 ventilation controller over RS-485 the same way the
original wall panel does (19200 8N2, panel is bus master, controller on
address 3). Protocol reverse engineered by frodef/nilan-cts600-homeassistant.
"""

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome import automation, pins
from esphome.components import light, sensor, uart
from esphome.const import CONF_ADDRESS, CONF_ID

CODEOWNERS = []
DEPENDENCIES = ["uart"]
MULTI_CONF = False

CONF_FLOW_CONTROL_PIN = "flow_control_pin"
CONF_POLL_INTERVAL = "poll_interval"
CONF_RESPONSE_TIMEOUT = "response_timeout"
CONF_SCAN_INTERVAL = "scan_interval"
CONF_T15_SENSOR = "t15_sensor"
CONF_T15_INTERVAL = "t15_interval"
CONF_SENSOR_PROBE_INTERVAL = "sensor_probe_interval"
CONF_PRECISE_INTERVAL = "precise_interval"
CONF_FORCE_ENGLISH = "force_english"
CONF_MANUAL_TIMEOUT = "manual_timeout"
CONF_LISTEN_ONLY = "listen_only"
CONF_NILAN_CTS600_ID = "nilan_cts600_id"
CONF_READ_ONLY = "read_only"
CONF_STATUS_LED = "status_led"
CONF_STATUS_LED_DRIVER_ID = "status_led_driver_id"

nilan_ns = cg.esphome_ns.namespace("nilan_cts600")
NilanCTS600 = nilan_ns.class_("NilanCTS600", cg.Component, uart.UARTDevice)
NilanStatusLed = nilan_ns.class_("NilanStatusLed", cg.PollingComponent)

# Platforms (sensor.py, switch.py, ...) refer to the hub with this key.
HUB_SCHEMA = cv.Schema({cv.GenerateID(CONF_NILAN_CTS600_ID): cv.use_id(NilanCTS600)})

CONFIG_SCHEMA = (
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(NilanCTS600),
            cv.Optional(CONF_ADDRESS, default=3): cv.int_range(min=1, max=247),
            cv.Optional(CONF_FLOW_CONTROL_PIN): pins.gpio_output_pin_schema,
            cv.Optional(
                CONF_POLL_INTERVAL, default="200ms"
            ): cv.positive_time_period_milliseconds,
            cv.Optional(
                CONF_RESPONSE_TIMEOUT, default="200ms"
            ): cv.positive_time_period_milliseconds,
            cv.Optional(
                CONF_SCAN_INTERVAL, default="60s"
            ): cv.positive_time_period_milliseconds,
            cv.Optional(CONF_T15_SENSOR): cv.use_id(sensor.Sensor),
            cv.Optional(
                CONF_T15_INTERVAL, default="60s"
            ): cv.positive_time_period_milliseconds,
            # Experimental: read the raw sensor registers (FC4 0x0000-0x000F) and log them.
            cv.Optional(
                CONF_SENSOR_PROBE_INTERVAL, default="0s"
            ): cv.positive_time_period_milliseconds,
            # How often the registers are read for the tN_precise sensors.
            cv.Optional(
                CONF_PRECISE_INTERVAL, default="10s"
            ): cv.positive_time_period_milliseconds,
            cv.Optional(CONF_FORCE_ENGLISH, default=True): cv.boolean,
            cv.Optional(
                CONF_MANUAL_TIMEOUT, default="30s"
            ): cv.positive_time_period_milliseconds,
            # Initial values. The listen_only / read_only switches replace them at boot.
            cv.Optional(CONF_LISTEN_ONLY, default=False): cv.boolean,
            cv.Optional(CONF_READ_ONLY, default=False): cv.boolean,
            # An RGB light (e.g. the LED on an ATOM): blue = listen only, green = running the
            # bus, red = controller not answering.
            cv.Optional(CONF_STATUS_LED): cv.use_id(light.LightState),
            cv.GenerateID(CONF_STATUS_LED_DRIVER_ID): cv.declare_id(NilanStatusLed),
        }
    )
    .extend(cv.COMPONENT_SCHEMA)
    .extend(uart.UART_DEVICE_SCHEMA)
)

FINAL_VALIDATE_SCHEMA = uart.final_validate_device_schema(
    "nilan_cts600",
    baud_rate=19200,
    require_tx=True,
    require_rx=True,
    data_bits=8,
    parity="NONE",
    stop_bits=2,
)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    await uart.register_uart_device(var, config)

    cg.add(var.set_address(config[CONF_ADDRESS]))
    if CONF_FLOW_CONTROL_PIN in config:
        pin = await cg.gpio_pin_expression(config[CONF_FLOW_CONTROL_PIN])
        cg.add(var.set_flow_control_pin(pin))
    cg.add(var.set_poll_interval(config[CONF_POLL_INTERVAL]))
    cg.add(var.set_response_timeout(config[CONF_RESPONSE_TIMEOUT]))
    cg.add(var.set_scan_interval(config[CONF_SCAN_INTERVAL]))
    cg.add(var.set_t15_interval(config[CONF_T15_INTERVAL]))
    cg.add(var.set_sensor_probe_interval(config[CONF_SENSOR_PROBE_INTERVAL]))
    cg.add(var.set_precise_interval(config[CONF_PRECISE_INTERVAL]))
    cg.add(var.set_force_english(config[CONF_FORCE_ENGLISH]))
    cg.add(var.set_manual_timeout(config[CONF_MANUAL_TIMEOUT]))
    cg.add(var.set_listen_only(config[CONF_LISTEN_ONLY]))
    cg.add(var.set_read_only(config[CONF_READ_ONLY]))
    if CONF_T15_SENSOR in config:
        t15 = await cg.get_variable(config[CONF_T15_SENSOR])
        cg.add(var.set_t15_sensor(t15))
    if CONF_STATUS_LED in config:
        led = cg.new_Pvariable(config[CONF_STATUS_LED_DRIVER_ID])
        await cg.register_component(led, {})
        await cg.register_parented(led, var)
        cg.add(led.set_light(await cg.get_variable(config[CONF_STATUS_LED])))
        cg.add(led.set_update_interval(1000))


# nilan_cts600.next_fan_level: fan level 1 -> 2 -> 3 -> 4 -> 1, e.g. from a button. Refused
# while listen only or read only is on.
automation.register_apply_action(
    "nilan_cts600.next_fan_level",
    automation.maybe_simple_id({cv.GenerateID(): cv.use_id(NilanCTS600)}),
    automation.ApplyCall("next_flow()"),
)
