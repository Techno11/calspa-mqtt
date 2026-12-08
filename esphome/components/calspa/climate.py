import esphome.codegen as cg
from esphome.components import climate
import esphome.config_validation as cv
from esphome.const import UNIT_FAHRENHEIT

from . import CONF_CALSPA_ID, CalSpaComponent, calspa_ns

DEPENDENCIES = ["calspa"]

CalSpaClimate = calspa_ns.class_("CalSpaClimate", climate.Climate)

# The tub works in °F only (traits() in calspa_climate.cpp)
CONFIG_SCHEMA = climate.climate_schema(
    CalSpaClimate, icon="mdi:hot-tub", fixed_temperature_unit=UNIT_FAHRENHEIT
).extend({cv.GenerateID(CONF_CALSPA_ID): cv.use_id(CalSpaComponent)})


async def to_code(config):
    hub = await cg.get_variable(config[CONF_CALSPA_ID])
    var = await climate.new_climate(config)
    cg.add(var.set_parent(hub))
    cg.add(hub.set_climate(var))
