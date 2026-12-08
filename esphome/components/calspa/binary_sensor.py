import esphome.codegen as cg
from esphome.components import binary_sensor
import esphome.config_validation as cv
from esphome.const import (
    DEVICE_CLASS_CONNECTIVITY,
    DEVICE_CLASS_HEAT,
    ENTITY_CATEGORY_DIAGNOSTIC,
)

from . import CONF_CALSPA_ID, CalSpaComponent

DEPENDENCIES = ["calspa"]

CONF_HEATER = "heater"
CONF_OZONE = "ozone"
CONF_DISPLAY_LINK = "display_link"

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_CALSPA_ID): cv.use_id(CalSpaComponent),
        cv.Optional(CONF_HEATER): binary_sensor.binary_sensor_schema(
            device_class=DEVICE_CLASS_HEAT
        ),
        cv.Optional(CONF_OZONE): binary_sensor.binary_sensor_schema(
            icon="mdi:molecule"
        ),
        cv.Optional(CONF_DISPLAY_LINK): binary_sensor.binary_sensor_schema(
            device_class=DEVICE_CLASS_CONNECTIVITY,
            entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
        ),
    }
)


async def to_code(config):
    hub = await cg.get_variable(config[CONF_CALSPA_ID])
    for key, setter in (
        (CONF_HEATER, hub.set_heater_binary_sensor),
        (CONF_OZONE, hub.set_ozone_binary_sensor),
        (CONF_DISPLAY_LINK, hub.set_display_link_binary_sensor),
    ):
        if key in config:
            cg.add(setter(await binary_sensor.new_binary_sensor(config[key])))
