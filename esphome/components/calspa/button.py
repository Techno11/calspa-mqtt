import esphome.codegen as cg
from esphome.components import button
import esphome.config_validation as cv
from esphome.const import CONF_REFRESH, ENTITY_CATEGORY_CONFIG

from . import CONF_CALSPA_ID, CalSpaComponent, calspa_ns

DEPENDENCIES = ["calspa"]

CalSpaButton = calspa_ns.class_("CalSpaButton", button.Button)
CalSpaButtonAction = calspa_ns.enum("CalSpaButtonAction")

CONF_JETS = "jets"
CONF_LIGHT = "light"
CONF_TEMP = "temp"
CONF_OPTION = "option"

# key: (action, icon, entity_category)
BUTTONS = {
    CONF_JETS: (CalSpaButtonAction.CALSPA_BUTTON_JETS, "mdi:turbine", cv.UNDEFINED),
    CONF_LIGHT: (CalSpaButtonAction.CALSPA_BUTTON_LIGHT, "mdi:lightbulb", cv.UNDEFINED),
    CONF_TEMP: (
        CalSpaButtonAction.CALSPA_BUTTON_TEMP,
        "mdi:thermometer",
        ENTITY_CATEGORY_CONFIG,
    ),
    CONF_OPTION: (
        CalSpaButtonAction.CALSPA_BUTTON_OPTION,
        "mdi:dots-horizontal",
        ENTITY_CATEGORY_CONFIG,
    ),
    CONF_REFRESH: (
        CalSpaButtonAction.CALSPA_BUTTON_REFRESH,
        "mdi:refresh",
        ENTITY_CATEGORY_CONFIG,
    ),
}

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_CALSPA_ID): cv.use_id(CalSpaComponent),
        **{
            cv.Optional(key): button.button_schema(
                CalSpaButton, icon=icon, entity_category=category
            )
            for key, (_, icon, category) in BUTTONS.items()
        },
    }
)


async def to_code(config):
    hub = await cg.get_variable(config[CONF_CALSPA_ID])
    for key, (action, _, _) in BUTTONS.items():
        if key in config:
            var = await button.new_button(config[key])
            cg.add(var.set_parent(hub))
            cg.add(var.set_action(action))
