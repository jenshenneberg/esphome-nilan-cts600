import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import select

from . import CONF_NILAN_CTS600_ID, HUB_SCHEMA, nilan_ns

DEPENDENCIES = ["nilan_cts600"]

NilanModeSelect = nilan_ns.class_("NilanModeSelect", select.Select, cg.PollingComponent)

# Same order as the CTS600 mode menu (AUTO, COOL, HEAT): the index is the menu position.
MODE_OPTIONS = ["Auto", "Cooling", "Heating"]

CONFIG_SCHEMA = HUB_SCHEMA.extend(
    {
        # Operating mode, read from the top display; setting it is refused while listen
        # only or read only is on.
        cv.Optional("mode"): select.select_schema(NilanModeSelect, icon="mdi:sun-snowflake-variant").extend(
            cv.polling_component_schema("1s")
        ),
    }
)


async def to_code(config):
    if "mode" in config:
        var = await select.new_select(config["mode"], options=MODE_OPTIONS, fixed_options=True)
        await cg.register_component(var, config["mode"])
        await cg.register_parented(var, config[CONF_NILAN_CTS600_ID])
