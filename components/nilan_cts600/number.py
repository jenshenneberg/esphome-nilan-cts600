import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import number
from esphome.const import DEVICE_CLASS_TEMPERATURE, UNIT_CELSIUS

from . import CONF_NILAN_CTS600_ID, HUB_SCHEMA, nilan_ns

DEPENDENCIES = ["nilan_cts600"]

NilanNumber = nilan_ns.class_("NilanNumber", number.Number, cg.PollingComponent)
NumberKind = nilan_ns.enum("NumberKind")

# key: (schema, kind, min, max). Setting either is refused while listen only or read only is on.
NUMBERS = {
    # Flow level on the top display.
    "fan_level": (number.number_schema(NilanNumber, icon="mdi:fan"), "NUMBER_FAN_LEVEL", 1, 4),
    # Thermostat setpoint (read from its edit field once a minute).
    "setpoint": (
        number.number_schema(
            NilanNumber,
            icon="mdi:thermometer",
            unit_of_measurement=UNIT_CELSIUS,
            device_class=DEVICE_CLASS_TEMPERATURE,
        ),
        "NUMBER_SETPOINT",
        5,
        30,
    ),
}

CONFIG_SCHEMA = HUB_SCHEMA.extend(
    {
        cv.Optional(k): schema.extend(cv.polling_component_schema("5s"))
        for k, (schema, _, _, _) in NUMBERS.items()
    }
)


async def to_code(config):
    for key, (_, kind, lo, hi) in NUMBERS.items():
        if key in config:
            var = await number.new_number(
                config[key], getattr(NumberKind, kind), min_value=lo, max_value=hi, step=1
            )
            await cg.register_component(var, config[key])
            await cg.register_parented(var, config[CONF_NILAN_CTS600_ID])
