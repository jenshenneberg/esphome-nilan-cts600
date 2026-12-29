import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import button
from esphome.const import ENTITY_CATEGORY_CONFIG

from . import CONF_NILAN_CTS600_ID, HUB_SCHEMA, nilan_ns

DEPENDENCIES = ["nilan_cts600"]

NilanButton = nilan_ns.class_("NilanButton", button.Button)
ButtonKind = nilan_ns.enum("ButtonKind")

BUTTONS = {
    # Switch the controller's menu language to English (the SHOW DATA scan and the menu
    # macros read English screen names). Allowed in read only: it changes no ventilation
    # setting.
    "set_menu_english": ("mdi:translate", "BUTTON_SET_ENGLISH"),
    # Read the SHOW DATA list now instead of at the next scan.
    "scan_data": ("mdi:refresh", "BUTTON_SCAN_DATA"),
}

CONFIG_SCHEMA = HUB_SCHEMA.extend(
    {
        cv.Optional(k): button.button_schema(NilanButton, icon=icon, entity_category=ENTITY_CATEGORY_CONFIG)
        for k, (icon, _) in BUTTONS.items()
    }
)


async def to_code(config):
    for key, (_, kind) in BUTTONS.items():
        if key in config:
            var = await button.new_button(config[key], getattr(ButtonKind, kind))
            await cg.register_parented(var, config[CONF_NILAN_CTS600_ID])
