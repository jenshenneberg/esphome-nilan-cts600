import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import switch
from esphome.const import ENTITY_CATEGORY_CONFIG

from . import CONF_NILAN_CTS600_ID, HUB_SCHEMA, nilan_ns

DEPENDENCIES = ["nilan_cts600"]

NilanSwitch = nilan_ns.class_("NilanSwitch", switch.Switch, cg.Component)
SwitchKind = nilan_ns.enum("SwitchKind")

# Both start on after the first flash and keep their state across restarts.
SWITCHES = {
    # Never transmit; decode the original panel's traffic instead.
    "listen_only": ("mdi:ear-hearing", "SWITCH_LISTEN_ONLY"),
    # As the panel: poll and read, refuse every change.
    "read_only": ("mdi:lock", "SWITCH_READ_ONLY"),
}

CONFIG_SCHEMA = HUB_SCHEMA.extend(
    {
        cv.Optional(k): switch.switch_schema(
            NilanSwitch,
            icon=icon,
            entity_category=ENTITY_CATEGORY_CONFIG,
            default_restore_mode="RESTORE_DEFAULT_ON",
        )
        for k, (icon, _) in SWITCHES.items()
    }
)


async def to_code(config):
    for key, (_, kind) in SWITCHES.items():
        if key in config:
            var = await switch.new_switch(config[key], getattr(SwitchKind, kind))
            await cg.register_component(var, config[key])
            await cg.register_parented(var, config[CONF_NILAN_CTS600_ID])
