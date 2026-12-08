#include "calspa_climate.h"

#include <cmath>

#include "esphome/core/log.h"

namespace esphome {
namespace calspa {

static const char *const TAG = "calspa.climate";

climate::ClimateTraits CalSpaClimate::traits() {
  climate::ClimateTraits traits;
  traits.set_temperature_unit(TemperatureUnit::FAHRENHEIT);
  traits.add_feature_flags(climate::CLIMATE_SUPPORTS_CURRENT_TEMPERATURE | climate::CLIMATE_SUPPORTS_ACTION);
  traits.add_supported_mode(climate::CLIMATE_MODE_HEAT);
  traits.set_visual_min_temperature(parent_->driver().get_min_set_temp());
  traits.set_visual_max_temperature(parent_->driver().get_max_set_temp());
  traits.set_visual_target_temperature_step(1.0f);
  traits.set_visual_current_temperature_step(1.0f);
  return traits;
}

void CalSpaClimate::control(const climate::ClimateCall &call) {
  auto target = call.get_target_temperature();
  if (target.has_value()) {
    int t = (int) std::lround(*target);
    ESP_LOGD(TAG, "Target temperature requested: %d", t);
    parent_->driver().request_set_temp(t);
  }
  // Re-publish so a rejected value or a mode change snaps back
  this->publish_from_driver();
}

void CalSpaClimate::publish_from_driver() {
  CalSpaDriver &d = parent_->driver();
  this->mode = climate::CLIMATE_MODE_HEAT;
  int cur = d.get_current_temp();
  this->current_temperature = cur > 0 ? (float) cur : NAN;
  int target = d.get_desired_set_temp() > 0 ? d.get_desired_set_temp() : d.get_set_temp();
  this->target_temperature = target > 0 ? (float) target : NAN;
  this->action = d.is_heat_on() ? climate::CLIMATE_ACTION_HEATING : climate::CLIMATE_ACTION_IDLE;
  this->publish_state();
}

}  // namespace calspa
}  // namespace esphome
