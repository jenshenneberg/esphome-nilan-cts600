import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import text_sensor
from esphome.const import CONF_ID, ENTITY_CATEGORY_DIAGNOSTIC

from . import CONF_NILAN_CTS600_ID, HUB_SCHEMA, nilan_ns

DEPENDENCIES = ["nilan_cts600"]

NilanTextSensors = nilan_ns.class_("NilanTextSensors", cg.PollingComponent)
TextKind = nilan_ns.enum("TextKind")

TEXTS = {
    # The panel screen, rows joined by " / ". Its history records every menu walked.
    "display": (text_sensor.text_sensor_schema(icon="mdi:card-text-outline"), "TEXT_DISPLAY"),
    "mode": (text_sensor.text_sensor_schema(icon="mdi:fan-auto"), "TEXT_MODE"),
    "status": (text_sensor.text_sensor_schema(icon="mdi:information-outline"), "TEXT_STATUS"),
    # Everything the SHOW DATA list showed at the last scan, as one text.
    "data": (text_sensor.text_sensor_schema(icon="mdi:format-list-bulleted"), "TEXT_DATA"),
    "led": (text_sensor.text_sensor_schema(entity_category=ENTITY_CATEGORY_DIAGNOSTIC), "TEXT_LED"),
    "controller": (
        text_sensor.text_sensor_schema(entity_category=ENTITY_CATEGORY_DIAGNOSTIC),
        "TEXT_CONTROLLER",
    ),
}

CONFIG_SCHEMA = (
    HUB_SCHEMA.extend({cv.GenerateID(): cv.declare_id(NilanTextSensors)})
    .extend({cv.Optional(k): schema for k, (schema, _) in TEXTS.items()})
    .extend(cv.polling_component_schema("500ms"))
)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    await cg.register_parented(var, config[CONF_NILAN_CTS600_ID])
    for key, (_, kind) in TEXTS.items():
        if key in config:
            sens = await text_sensor.new_text_sensor(config[key])
            cg.add(var.add(getattr(TextKind, kind), sens))
