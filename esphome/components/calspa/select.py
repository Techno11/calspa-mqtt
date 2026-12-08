import esphome.codegen as cg
from esphome.components import select
import esphome.config_validation as cv
from esphome.const import CONF_MODE

from . import CONF_CALSPA_ID, CalSpaComponent, calspa_ns

DEPENDENCIES = ["calspa"]

CalSpaModeSelect = calspa_ns.class_("CalSpaModeSelect", select.Select)

# Index order must match CalSpaModeSelect::control()
MODE_OPTIONS = ["Performance", "Eco"]

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_CALSPA_ID): cv.use_id(CalSpaComponent),
        cv.Optional(CONF_MODE): select.select_schema(
            CalSpaModeSelect, icon="mdi:leaf"
        ),
    }
)


async def to_code(config):
    hub = await cg.get_variable(config[CONF_CALSPA_ID])
    if CONF_MODE in config:
        var = await select.new_select(config[CONF_MODE], options=MODE_OPTIONS)
        cg.add(var.set_parent(hub))
        cg.add(hub.set_mode_select(var))
