#include "calspa.h"

#include "esphome/core/hal.h"
#include "esphome/core/log.h"

#ifdef USE_CLIMATE
#include "calspa_climate.h"
#endif
#ifdef USE_SELECT
#include "calspa_select.h"
#endif

namespace esphome {
namespace calspa {

static const char *const TAG = "calspa";
// Rate limit for the diagnostic display text (it flashes in set mode)
static const uint32_t DISPLAY_PUBLISH_INTERVAL_MS = 250;
static const uint32_t PREF_HASH = 0x43a15a01;

void CalSpaComponent::setup() {
  // Tub I/O first so button outputs are driven LOW as early as possible
  driver_.setup_outputs();

  pref_ = global_preferences->make_preference<CalSpaSavedState>(PREF_HASH, true);
  CalSpaSavedState loaded;
  if (pref_.load(&loaded)) {
    saved_ = loaded;
    ESP_LOGD(TAG, "Restored: owned set point %d, last set point %d, owned eco %d", saved_.desired_set_temp,
             saved_.last_set_temp, saved_.desired_eco);
  }
  driver_.seed_set_temp(saved_.last_set_temp);
  // The owned set point; falls back to the last observed one
  driver_.seed_desired_set_temp(saved_.desired_set_temp > 0 ? saved_.desired_set_temp : saved_.last_set_temp);
  driver_.seed_desired_eco(saved_.desired_eco);

  driver_.on_current_temp_change([this](int t) {
#ifdef USE_SENSOR
    if (water_temperature_sensor_)
      water_temperature_sensor_->publish_state(t);
#endif
#ifdef USE_CLIMATE
    if (climate_)
      climate_->publish_from_driver();
#endif
  });
  driver_.on_set_temp_change([this](int t) {
#ifdef USE_SENSOR
    if (set_temperature_sensor_)
      set_temperature_sensor_->publish_state(t);
#endif
#ifdef USE_CLIMATE
    if (climate_)
      climate_->publish_from_driver();
#endif
    if (saved_.last_set_temp != t) {
      saved_.last_set_temp = t;
      save_state_();
    }
  });
  driver_.on_desired_set_temp_change([this](int t) {
    ESP_LOGI(TAG, "Owned set point: %d", t);
#ifdef USE_SENSOR
    if (owned_set_temperature_sensor_)
      owned_set_temperature_sensor_->publish_state(t);
#endif
#ifdef USE_CLIMATE
    if (climate_)
      climate_->publish_from_driver();
#endif
    saved_.desired_set_temp = t;
    save_state_();
  });
  driver_.on_desired_eco_change([this](bool on) {
    ESP_LOGI(TAG, "Owned eco mode: %s", on ? "eco" : "performance");
#ifdef USE_TEXT_SENSOR
    if (owned_mode_text_sensor_)
      owned_mode_text_sensor_->publish_state(on ? MODE_ECO : MODE_PERFORMANCE);
#endif
    saved_.desired_eco = on ? 1 : 0;
    save_state_();
  });
  driver_.on_eco_change([this](bool eco) {
#ifdef USE_SELECT
    if (mode_select_)
      mode_select_->publish_state(eco ? MODE_ECO : MODE_PERFORMANCE);
#endif
  });
  driver_.on_heat_change([this](bool on) {
#ifdef USE_BINARY_SENSOR
    if (heater_binary_sensor_)
      heater_binary_sensor_->publish_state(on);
#endif
#ifdef USE_CLIMATE
    if (climate_)
      climate_->publish_from_driver();
#endif
  });
  driver_.on_ozone_change([this](bool on) {
#ifdef USE_BINARY_SENSOR
    if (ozone_binary_sensor_)
      ozone_binary_sensor_->publish_state(on);
#endif
  });
  driver_.on_bus_change([this](bool ok) {
#ifdef USE_BINARY_SENSOR
    if (display_link_binary_sensor_)
      display_link_binary_sensor_->publish_state(ok);
#endif
  });
  driver_.on_display_change([this](const std::string &text) {
    pending_display_ = text;
    display_dirty_ = true;
  });
  driver_.on_action_result([this](const std::string &msg) {
#ifdef USE_TEXT_SENSOR
    if (last_action_text_sensor_)
      last_action_text_sensor_->publish_state(msg);
#endif
  });

#ifdef USE_SENSOR
  if (owned_set_temperature_sensor_ && driver_.get_desired_set_temp() > 0)
    owned_set_temperature_sensor_->publish_state(driver_.get_desired_set_temp());
  if (set_temperature_sensor_ && driver_.get_set_temp() > 0)
    set_temperature_sensor_->publish_state(driver_.get_set_temp());
#endif
#ifdef USE_TEXT_SENSOR
  if (owned_mode_text_sensor_ && driver_.get_desired_eco() >= 0)
    owned_mode_text_sensor_->publish_state(driver_.get_desired_eco() ? MODE_ECO : MODE_PERFORMANCE);
#endif
#ifdef USE_BINARY_SENSOR
  if (display_link_binary_sensor_)
    display_link_binary_sensor_->publish_state(false);
#endif
#ifdef USE_CLIMATE
  if (climate_)
    climate_->publish_from_driver();
#endif

  driver_.begin();
}

void CalSpaComponent::loop() {
  driver_.loop();

#ifdef USE_TEXT_SENSOR
  if (display_dirty_ && display_text_sensor_) {
    uint32_t now = millis();
    if (now - last_display_publish_ms_ >= DISPLAY_PUBLISH_INTERVAL_MS) {
      last_display_publish_ms_ = now;
      display_dirty_ = false;
      display_text_sensor_->publish_state(pending_display_);
    }
  }
#endif
}

void CalSpaComponent::save_state_() {
  if (!pref_.save(&saved_))
    ESP_LOGW(TAG, "Failed to save state");
}

void CalSpaComponent::dump_config() {
  ESP_LOGCONFIG(TAG, "CalSpa hot tub:");
  ESP_LOGCONFIG(TAG, "  Set point range: %d-%d °F", driver_.get_min_set_temp(), driver_.get_max_set_temp());
  ESP_LOGCONFIG(TAG, "  Owned set point: %d, owned eco: %d", driver_.get_desired_set_temp(),
                driver_.get_desired_eco());
}

}  // namespace calspa
}  // namespace esphome
