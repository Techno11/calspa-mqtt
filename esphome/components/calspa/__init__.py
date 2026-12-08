"""CalSpa hot tub topside controller (display bus decoder + button outputs)."""

from esphome import pins
import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_MAX_TEMPERATURE, CONF_MIN_TEMPERATURE

CODEOWNERS = ["@Techno11"]

CONF_CALSPA_ID = "calspa_id"
CONF_CLOCK_PIN = "clock_pin"
CONF_DATA_PIN = "data_pin"
CONF_TEMP_BUTTON_PIN = "temp_button_pin"
CONF_JETS_BUTTON_PIN = "jets_button_pin"
CONF_LIGHT_BUTTON_PIN = "light_button_pin"
CONF_OPTION_BUTTON_PIN = "option_button_pin"
CONF_JETS_MIN_INTERVAL = "jets_min_interval"

calspa_ns = cg.esphome_ns.namespace("calspa")
CalSpaComponent = calspa_ns.class_("CalSpaComponent", cg.Component)


def _validate_range(config):
    if config[CONF_MIN_TEMPERATURE] >= config[CONF_MAX_TEMPERATURE]:
        raise cv.Invalid("min_temperature must be below max_temperature")
    return config


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(CalSpaComponent),
            cv.Required(CONF_CLOCK_PIN): pins.internal_gpio_input_pin_schema,
            cv.Required(CONF_DATA_PIN): pins.internal_gpio_input_pin_schema,
            cv.Required(CONF_TEMP_BUTTON_PIN): pins.internal_gpio_output_pin_schema,
            cv.Required(CONF_JETS_BUTTON_PIN): pins.internal_gpio_output_pin_schema,
            cv.Required(CONF_LIGHT_BUTTON_PIN): pins.internal_gpio_output_pin_schema,
            cv.Required(CONF_OPTION_BUTTON_PIN): pins.internal_gpio_output_pin_schema,
            # Set point range in °F
            cv.Optional(CONF_MIN_TEMPERATURE, default=80): cv.int_range(min=50, max=110),
            cv.Optional(CONF_MAX_TEMPERATURE, default=104): cv.int_range(min=50, max=110),
            # Minimum time between jets presses (protects the pump motor)
            cv.Optional(
                CONF_JETS_MIN_INTERVAL, default="3s"
            ): cv.positive_time_period_milliseconds,
        }
    ).extend(cv.COMPONENT_SCHEMA),
    _validate_range,
)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)

    clock = await cg.gpio_pin_expression(config[CONF_CLOCK_PIN])
    data = await cg.gpio_pin_expression(config[CONF_DATA_PIN])
    temp = await cg.gpio_pin_expression(config[CONF_TEMP_BUTTON_PIN])
    jets = await cg.gpio_pin_expression(config[CONF_JETS_BUTTON_PIN])
    light = await cg.gpio_pin_expression(config[CONF_LIGHT_BUTTON_PIN])
    option = await cg.gpio_pin_expression(config[CONF_OPTION_BUTTON_PIN])
    cg.add(var.set_pins(clock, data, temp, jets, light, option))
    cg.add(var.set_temp_range(config[CONF_MIN_TEMPERATURE], config[CONF_MAX_TEMPERATURE]))
    cg.add(var.set_jets_min_interval(config[CONF_JETS_MIN_INTERVAL]))
