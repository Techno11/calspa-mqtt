#include "calspa_select.h"

namespace esphome {
namespace calspa {

void CalSpaModeSelect::control(size_t index) {
  // Options are [Performance, Eco]
  parent_->driver().request_eco(index == 1);
}

}  // namespace calspa
}  // namespace esphome
