import esphome.codegen as cg
from esphome.components import sensor
import esphome.config_validation as cv
from esphome.const import (
    DEVICE_CLASS_TEMPERATURE,
    STATE_CLASS_MEASUREMENT,
    UNIT_FAHRENHEIT,
)

from . import CONF_CALSPA_ID, CalSpaComponent

DEPENDENCIES = ["calspa"]

CONF_WATER_TEMPERATURE = "water_temperature"
CONF_SET_TEMPERATURE = "set_temperature"
CONF_OWNED_SET_TEMPERATURE = "owned_set_temperature"

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_CALSPA_ID): cv.use_id(CalSpaComponent),
        cv.Optional(CONF_WATER_TEMPERATURE): sensor.sensor_schema(
            unit_of_measurement=UNIT_FAHRENHEIT,
            accuracy_decimals=0,
            device_class=DEVICE_CLASS_TEMPERATURE,
            state_class=STATE_CLASS_MEASUREMENT,
        ),
        cv.Optional(CONF_SET_TEMPERATURE): sensor.sensor_schema(
            unit_of_measurement=UNIT_FAHRENHEIT,
            accuracy_decimals=0,
            device_class=DEVICE_CLASS_TEMPERATURE,
        ),
        cv.Optional(CONF_OWNED_SET_TEMPERATURE): sensor.sensor_schema(
            unit_of_measurement=UNIT_FAHRENHEIT,
            accuracy_decimals=0,
            device_class=DEVICE_CLASS_TEMPERATURE,
            icon="mdi:thermometer-check",
        ),
    }
)


async def to_code(config):
    hub = await cg.get_variable(config[CONF_CALSPA_ID])
    for key, setter in (
        (CONF_WATER_TEMPERATURE, hub.set_water_temperature_sensor),
        (CONF_SET_TEMPERATURE, hub.set_set_temperature_sensor),
        (CONF_OWNED_SET_TEMPERATURE, hub.set_owned_set_temperature_sensor),
    ):
        if key in config:
            cg.add(setter(await sensor.new_sensor(config[key])))
