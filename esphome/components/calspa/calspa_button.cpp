#include "calspa_button.h"

namespace esphome {
namespace calspa {

void CalSpaButton::press_action() {
  CalSpaDriver &d = parent_->driver();
  switch (action_) {
    case CALSPA_BUTTON_JETS:
      d.press_button(CalSpaDriver::Button::Jets);
      break;
    case CALSPA_BUTTON_LIGHT:
      d.press_button(CalSpaDriver::Button::Light);
      break;
    case CALSPA_BUTTON_TEMP:
      d.press_button(CalSpaDriver::Button::Temp);
      break;
    case CALSPA_BUTTON_OPTION:
      d.press_button(CalSpaDriver::Button::Option);
      break;
    case CALSPA_BUTTON_REFRESH:
      d.request_reveal_set_temp();
      break;
  }
}

}  // namespace calspa
}  // namespace esphome
