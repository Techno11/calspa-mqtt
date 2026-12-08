#pragma once

#include "esphome/core/component.h"
#include "esphome/core/defines.h"
#include "esphome/core/preferences.h"

#include "calspa_driver.h"

#ifdef USE_SENSOR
#include "esphome/components/sensor/sensor.h"
#endif
#ifdef USE_BINARY_SENSOR
#include "esphome/components/binary_sensor/binary_sensor.h"
#endif
#ifdef USE_TEXT_SENSOR
#include "esphome/components/text_sensor/text_sensor.h"
#endif

namespace esphome {
namespace calspa {

// Mode select options (index order matters: see select.py)
static const char *const MODE_PERFORMANCE = "Performance";
static const char *const MODE_ECO = "Eco";

// Owned state kept across reboots
struct CalSpaSavedState {
  int16_t desired_set_temp;
  int16_t last_set_temp;
  int8_t desired_eco;
} __attribute__((packed));

class CalSpaClimate;
class CalSpaModeSelect;

class CalSpaComponent : public Component {
 public:
  // Button outputs must be driven LOW before anything else runs
  float get_setup_priority() const override { return setup_priority::HARDWARE; }
  void setup() override;
  void loop() override;
  void dump_config() override;

  CalSpaDriver &driver() { return driver_; }

  void set_pins(InternalGPIOPin *clock, InternalGPIOPin *data, InternalGPIOPin *temp, InternalGPIOPin *jets,
                InternalGPIOPin *light, InternalGPIOPin *option) {
    driver_.set_pins(clock, data, temp, jets, light, option);
  }
  void set_temp_range(int min_t, int max_t) { driver_.set_temp_range(min_t, max_t); }
  void set_jets_min_interval(uint32_t ms) { driver_.set_jets_min_interval(ms); }

  void set_climate(CalSpaClimate *c) { climate_ = c; }
  void set_mode_select(CalSpaModeSelect *s) { mode_select_ = s; }

#ifdef USE_SENSOR
  void set_water_temperature_sensor(sensor::Sensor *s) { water_temperature_sensor_ = s; }
  void set_set_temperature_sensor(sensor::Sensor *s) { set_temperature_sensor_ = s; }
  void set_owned_set_temperature_sensor(sensor::Sensor *s) { owned_set_temperature_sensor_ = s; }
#endif
#ifdef USE_BINARY_SENSOR
  void set_heater_binary_sensor(binary_sensor::BinarySensor *s) { heater_binary_sensor_ = s; }
  void set_ozone_binary_sensor(binary_sensor::BinarySensor *s) { ozone_binary_sensor_ = s; }
  void set_display_link_binary_sensor(binary_sensor::BinarySensor *s) { display_link_binary_sensor_ = s; }
#endif
#ifdef USE_TEXT_SENSOR
  void set_display_text_sensor(text_sensor::TextSensor *s) { display_text_sensor_ = s; }
  void set_last_action_text_sensor(text_sensor::TextSensor *s) { last_action_text_sensor_ = s; }
  void set_owned_mode_text_sensor(text_sensor::TextSensor *s) { owned_mode_text_sensor_ = s; }
#endif

 protected:
  void save_state_();

  CalSpaDriver driver_;
  ESPPreferenceObject pref_;
  CalSpaSavedState saved_{-1, -1, -1};
  CalSpaClimate *climate_{nullptr};
  CalSpaModeSelect *mode_select_{nullptr};
  uint32_t last_display_publish_ms_{0};
  std::string pending_display_;
  bool display_dirty_{false};

#ifdef USE_SENSOR
  sensor::Sensor *water_temperature_sensor_{nullptr};
  sensor::Sensor *set_temperature_sensor_{nullptr};
  sensor::Sensor *owned_set_temperature_sensor_{nullptr};
#endif
#ifdef USE_BINARY_SENSOR
  binary_sensor::BinarySensor *heater_binary_sensor_{nullptr};
  binary_sensor::BinarySensor *ozone_binary_sensor_{nullptr};
  binary_sensor::BinarySensor *display_link_binary_sensor_{nullptr};
#endif
#ifdef USE_TEXT_SENSOR
  text_sensor::TextSensor *display_text_sensor_{nullptr};
  text_sensor::TextSensor *last_action_text_sensor_{nullptr};
  text_sensor::TextSensor *owned_mode_text_sensor_{nullptr};
#endif
};

}  // namespace calspa
}  // namespace esphome
