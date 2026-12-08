import esphome.codegen as cg
from esphome.components import text_sensor
import esphome.config_validation as cv
from esphome.const import CONF_DISPLAY, ENTITY_CATEGORY_DIAGNOSTIC

from . import CONF_CALSPA_ID, CalSpaComponent

DEPENDENCIES = ["calspa"]

CONF_LAST_ACTION = "last_action"
CONF_OWNED_MODE = "owned_mode"

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_CALSPA_ID): cv.use_id(CalSpaComponent),
        cv.Optional(CONF_DISPLAY): text_sensor.text_sensor_schema(
            icon="mdi:numeric", entity_category=ENTITY_CATEGORY_DIAGNOSTIC
        ),
        cv.Optional(CONF_LAST_ACTION): text_sensor.text_sensor_schema(
            icon="mdi:script-text-outline", entity_category=ENTITY_CATEGORY_DIAGNOSTIC
        ),
        cv.Optional(CONF_OWNED_MODE): text_sensor.text_sensor_schema(
            icon="mdi:leaf-circle-outline"
        ),
    }
)


async def to_code(config):
    hub = await cg.get_variable(config[CONF_CALSPA_ID])
    for key, setter in (
        (CONF_DISPLAY, hub.set_display_text_sensor),
        (CONF_LAST_ACTION, hub.set_last_action_text_sensor),
        (CONF_OWNED_MODE, hub.set_owned_mode_text_sensor),
    ):
        if key in config:
            cg.add(setter(await text_sensor.new_text_sensor(config[key])))
