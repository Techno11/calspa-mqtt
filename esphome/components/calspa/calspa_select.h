#pragma once

#include "esphome/components/select/select.h"

#include "calspa.h"

namespace esphome {
namespace calspa {

// Eco / Performance mode. State reflects what the tub display shows.
class CalSpaModeSelect : public select::Select {
 public:
  void set_parent(CalSpaComponent *parent) { parent_ = parent; }

 protected:
  void control(size_t index) override;

  CalSpaComponent *parent_{nullptr};
};

}  // namespace calspa
}  // namespace esphome
