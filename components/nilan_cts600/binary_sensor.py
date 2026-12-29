import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import binary_sensor
from esphome.const import CONF_ID, DEVICE_CLASS_CONNECTIVITY

from . import CONF_NILAN_CTS600_ID, HUB_SCHEMA, nilan_ns

DEPENDENCIES = ["nilan_cts600"]

NilanBinarySensors = nilan_ns.class_("NilanBinarySensors", cg.PollingComponent)
CONF_ONLINE = "online"
CONF_BYPASS_OPEN = "bypass_open"

CONFIG_SCHEMA = (
    HUB_SCHEMA.extend({cv.GenerateID(): cv.declare_id(NilanBinarySensors)})
    .extend(
        {
            # The controller answers (panel mode) or the bus carries traffic (listen only).
            cv.Optional(CONF_ONLINE): binary_sensor.binary_sensor_schema(
                device_class=DEVICE_CLASS_CONNECTIVITY
            ),
            # The panel LED is steady while the bypass damper is open (no heat recovery).
            cv.Optional(CONF_BYPASS_OPEN): binary_sensor.binary_sensor_schema(icon="mdi:valve-open"),
        }
    )
    .extend(cv.polling_component_schema("1s"))
)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    await cg.register_parented(var, config[CONF_NILAN_CTS600_ID])
    if CONF_ONLINE in config:
        sens = await binary_sensor.new_binary_sensor(config[CONF_ONLINE])
        cg.add(var.set_online(sens))
    if CONF_BYPASS_OPEN in config:
        sens = await binary_sensor.new_binary_sensor(config[CONF_BYPASS_OPEN])
        cg.add(var.set_bypass_open(sens))
