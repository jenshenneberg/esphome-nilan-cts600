import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import sensor
from esphome.const import (
    CONF_ID,
    DEVICE_CLASS_TEMPERATURE,
    ENTITY_CATEGORY_DIAGNOSTIC,
    STATE_CLASS_MEASUREMENT,
    STATE_CLASS_TOTAL_INCREASING,
    UNIT_CELSIUS,
)

from . import CONF_NILAN_CTS600_ID, HUB_SCHEMA, nilan_ns

DEPENDENCIES = ["nilan_cts600"]

NilanSensors = nilan_ns.class_("NilanSensors", cg.PollingComponent)
SensorKind = nilan_ns.enum("SensorKind")

# Temperature probes as named in the SHOW DATA list. Which ones exist depends on the unit.
PROBES = [f"t{i}" for i in range(1, 17)]

_temp = sensor.sensor_schema(
    unit_of_measurement=UNIT_CELSIUS,
    accuracy_decimals=0,
    device_class=DEVICE_CLASS_TEMPERATURE,
    state_class=STATE_CLASS_MEASUREMENT,
)
_level = sensor.sensor_schema(icon="mdi:fan", accuracy_decimals=0, state_class=STATE_CLASS_MEASUREMENT)
_counter = sensor.sensor_schema(
    accuracy_decimals=0,
    state_class=STATE_CLASS_TOTAL_INCREASING,
    entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
)

# key: (schema, kind, argument)
SENSORS = {
    "display_temperature": (_temp, "SENSOR_DISPLAY_TEMPERATURE", ""),
    "panel_room_temperature": (
        sensor.sensor_schema(
            unit_of_measurement=UNIT_CELSIUS,
            accuracy_decimals=1,
            device_class=DEVICE_CLASS_TEMPERATURE,
            state_class=STATE_CLASS_MEASUREMENT,
        ),
        "SENSOR_PANEL_ROOM_TEMPERATURE",
        "",
    ),
    "supply_fan_level": (_level, "SENSOR_FLOW", "INLET"),
    "extract_fan_level": (_level, "SENSOR_FLOW", "EXHAUST"),
    "bus_frames": (_counter, "SENSOR_BUS_FRAMES", ""),
    "bus_crc_errors": (_counter, "SENSOR_BUS_CRC_ERRORS", ""),
    "panel_key_presses": (_counter, "SENSOR_PANEL_KEY_PRESSES", ""),
}
SENSORS.update({p: (_temp, "SENSOR_PROBE", p.upper()) for p in PROBES})
# The same probes with two decimals, read from the controller's input registers and anchored
# on the whole-degree SHOW DATA value (so the probe must appear in SHOW DATA).
# `register` (1-16, T-numbering) reads the value from another input register, for units where
# the probe sits on another input (e.g. supply air on T7 while SHOW DATA calls it T2).
CONF_REGISTER = "register"
_precise = sensor.sensor_schema(
    unit_of_measurement=UNIT_CELSIUS,
    accuracy_decimals=2,
    device_class=DEVICE_CLASS_TEMPERATURE,
    state_class=STATE_CLASS_MEASUREMENT,
).extend({cv.Optional(CONF_REGISTER): cv.int_range(min=1, max=16)})
SENSORS.update({f"{p}_precise": (_precise, "SENSOR_PRECISE_PROBE", p.upper()) for p in PROBES})

CONFIG_SCHEMA = (
    HUB_SCHEMA.extend({cv.GenerateID(): cv.declare_id(NilanSensors)})
    .extend({cv.Optional(k): schema for k, (schema, _, _) in SENSORS.items()})
    .extend(cv.polling_component_schema("5s"))
)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    await cg.register_parented(var, config[CONF_NILAN_CTS600_ID])
    for key, (_, kind, arg) in SENSORS.items():
        if key in config:
            sens = await sensor.new_sensor(config[key])
            cg.add(var.add(getattr(SensorKind, kind), arg, sens))
            if CONF_REGISTER in config[key]:
                hub = await cg.get_variable(config[CONF_NILAN_CTS600_ID])
                cg.add(hub.set_precise_register(arg, config[key][CONF_REGISTER]))
