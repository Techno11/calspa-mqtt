#pragma once

#include "esphome/components/button/button.h"

#include "calspa.h"

namespace esphome {
namespace calspa {

enum CalSpaButtonAction : uint8_t {
  CALSPA_BUTTON_JETS,
  CALSPA_BUTTON_LIGHT,
  CALSPA_BUTTON_TEMP,
  CALSPA_BUTTON_OPTION,
  CALSPA_BUTTON_REFRESH,
};

class CalSpaButton : public button::Button {
 public:
  void set_parent(CalSpaComponent *parent) { parent_ = parent; }
  void set_action(CalSpaButtonAction action) { action_ = action; }

 protected:
  void press_action() override;

  CalSpaComponent *parent_{nullptr};
  CalSpaButtonAction action_{CALSPA_BUTTON_JETS};
};

}  // namespace calspa
}  // namespace esphome
