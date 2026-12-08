#pragma once

#include "esphome/components/climate/climate.h"

#include "calspa.h"

namespace esphome {
namespace calspa {

// Heat-only thermostat in °F. The target is the owned set point (what this
// controller keeps the tub at); the tub's own value is the set_temperature sensor.
class CalSpaClimate : public climate::Climate {
 public:
  void set_parent(CalSpaComponent *parent) { parent_ = parent; }
  void publish_from_driver();

 protected:
  climate::ClimateTraits traits() override;
  void control(const climate::ClimateCall &call) override;

  CalSpaComponent *parent_{nullptr};
};

}  // namespace calspa
}  // namespace esphome
