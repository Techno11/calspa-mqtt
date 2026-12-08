#pragma once

#include <cstdint>
#include <functional>
#include <string>

#include "esphome/core/hal.h"

#include <esp_timer.h>

namespace esphome {
namespace calspa {

// Driver for a CalSpa topside display bus + button outputs.
//
// The controller clocks a frame of ~24 bits roughly every 16 ms (about 300 us
// per bit). The first 21 bits are three 7-segment digits (segments a..g, MSB
// first). Bit 4 (segment e of the first digit) is the heater indicator and
// bit 5 (segment f of the first digit) is the ozone indicator.
//
// Frames are captured by an interrupt on the clock line and only accepted
// after the same pattern was seen on several consecutive frames, which filters
// out frames corrupted by stray clock edges.
//
// All button actions are non-blocking and closed-loop: the driver watches the
// display to confirm that each press had the expected effect.
class CalSpaDriver {
 public:
  enum class Button : uint8_t { Temp, Jets, Light, Option };

  void set_pins(InternalGPIOPin *clock, InternalGPIOPin *data, InternalGPIOPin *temp, InternalGPIOPin *jets,
                InternalGPIOPin *light, InternalGPIOPin *option) {
    clock_pin_ = clock;
    data_pin_ = data;
    btn_temp_ = temp;
    btn_jets_ = jets;
    btn_light_ = light;
    btn_option_ = option;
  }
  void set_temp_range(int min_t, int max_t) {
    min_set_temp_ = min_t;
    max_set_temp_ = max_t;
  }
  void set_jets_min_interval(uint32_t ms) { jets_min_interval_ms_ = ms; }

  // Drives the button outputs LOW. Call as early as possible.
  void setup_outputs();
  void begin();
  void loop();

  // ---- Callbacks (fired from loop()) ----
  void on_current_temp_change(std::function<void(int)> cb) { current_temp_cb_ = cb; }
  void on_set_temp_change(std::function<void(int)> cb) { set_temp_cb_ = cb; }
  void on_eco_change(std::function<void(bool)> cb) { eco_cb_ = cb; }
  void on_heat_change(std::function<void(bool)> cb) { heat_cb_ = cb; }
  void on_ozone_change(std::function<void(bool)> cb) { ozone_cb_ = cb; }
  void on_display_change(std::function<void(const std::string &)> cb) { display_cb_ = cb; }
  void on_bus_change(std::function<void(bool)> cb) { bus_cb_ = cb; }
  // Human readable result of an action ("set_temp 102: ok", ...)
  void on_action_result(std::function<void(const std::string &)> cb) { action_cb_ = cb; }
  void on_desired_set_temp_change(std::function<void(int)> cb) { desired_cb_ = cb; }
  void on_desired_eco_change(std::function<void(bool)> cb) { desired_eco_cb_ = cb; }

  // ---- State ----
  int get_current_temp() const { return current_temp_; }  // -1 = unknown
  int get_set_temp() const { return set_temp_; }          // -1 = unknown
  bool is_eco_known() const { return eco_known_; }
  bool is_eco() const { return eco_; }
  bool is_heat_on() const { return heat_on_; }
  bool is_ozone_on() const { return ozone_on_; }
  bool is_bus_ok() const { return bus_ok_; }
  bool is_set_mode_active() const;
  const std::string &get_display() const { return display_text_; }
  uint32_t get_raw_frame() const { return last_accepted_frame_; }
  bool is_busy() const { return task_ != Task::None; }
  int get_desired_set_temp() const { return desired_set_temp_; }
  int get_desired_eco() const { return desired_eco_; }  // -1 unknown, 0 performance, 1 eco
  int get_min_set_temp() const { return min_set_temp_; }
  int get_max_set_temp() const { return max_set_temp_; }

  // Seed the set point (e.g. from flash) before it has been observed.
  void seed_set_temp(int t);
  // The set point this controller "owns": restored after tub resets.
  void seed_desired_set_temp(int t);
  void seed_desired_eco(int v);

  // ---- Actions (return false if rejected) ----
  bool press_button(Button b, uint16_t hold_ms = 200);
  bool request_set_temp(int target);
  bool request_eco(bool on);
  bool request_reveal_set_temp();

 private:
  // ---- Pins / config ----
  InternalGPIOPin *clock_pin_{nullptr};
  InternalGPIOPin *data_pin_{nullptr};
  InternalGPIOPin *btn_temp_{nullptr};
  InternalGPIOPin *btn_jets_{nullptr};
  InternalGPIOPin *btn_light_{nullptr};
  InternalGPIOPin *btn_option_{nullptr};
  int min_set_temp_{80};
  int max_set_temp_{104};
  uint32_t jets_min_interval_ms_{3000};
  esp_timer_handle_t release_timer_{nullptr};

  // ---- Display decoding ----
  void poll_frames_();
  void accept_frame_(uint32_t word);
  void update_timers_();
  static char decode_digit_(uint8_t segments);
  void action_(const std::string &msg) {
    if (action_cb_)
      action_cb_(msg);
  }

  // ---- Button press queue ----
  struct Press {
    Button button;
    uint16_t hold_ms;
    uint16_t gap_ms;
  };
  static const int PRESS_QUEUE_LEN = 8;
  Press press_queue_[PRESS_QUEUE_LEN];
  int press_head_ = 0, press_tail_ = 0;
  enum class PressState : uint8_t { Idle, Holding, Gap } press_state_ = PressState::Idle;
  uint16_t active_gap_ = 0;
  uint32_t press_state_since_ = 0;
  uint32_t last_temp_press_ms_ = 0;
  uint32_t last_jets_press_ms_ = 0;
  bool jets_pressed_ever_ = false;
  bool enqueue_press_(Button b, uint16_t hold_ms = 200, uint16_t gap_ms = 300);
  bool press_queue_empty_() const { return press_head_ == press_tail_ && press_state_ == PressState::Idle; }
  void service_presses_();
  InternalGPIOPin *pin_for_(Button b) const;

  // ---- Tasks ----
  enum class Task : uint8_t { None, SetTemp, Eco, Reveal };
  enum class Step : uint8_t { Start, WaitSetMode, Adjust, WaitUpdate, WaitExit, EcoWait };
  Task task_ = Task::None;
  Step step_ = Step::Start;
  uint32_t task_start_ = 0;
  uint32_t step_start_ = 0;
  int target_ = 0;
  bool eco_target_ = false;
  int presses_ = 0;
  int flips_ = 0;
  int no_change_ = 0;
  int attempts_ = 0;
  int value_before_press_ = -1;
  bool task_succeeded_ = false;
  void run_task_();
  void finish_task_(bool ok, const std::string &msg);
  void set_step_(Step s);

  // ---- State ----
  int current_temp_ = -1;
  int set_temp_ = -1;
  bool eco_ = false;
  bool eco_known_ = false;
  bool heat_on_ = false;
  bool ozone_on_ = false;
  bool indicators_known_ = false;
  bool ozone_known_ = false;
  bool bus_ok_ = false;
  std::string display_text_;

  uint32_t last_seq_ = 0;
  uint32_t candidate_frame_ = 0xFFFFFFFF;
  int candidate_count_ = 0;
  uint32_t last_accepted_frame_ = 0;
  uint32_t last_frame_ms_ = 0;
  uint32_t boot_ms_ = 0;

  uint32_t last_blank_ms_ = 0;
  uint32_t last_eco_seen_ms_ = 0;
  bool ever_saw_blank_ = false;
  bool ever_saw_eco_ = false;

  // Most recent number shown while the display was flashing (set mode)
  int set_mode_value_ = -1;
  // Last number shown; promoted to set_mode_value_ when a blank follows it
  int flash_candidate_ = -1;
  uint32_t flash_candidate_ms_ = 0;
  uint32_t set_mode_value_ms_ = 0;
  bool was_set_mode_ = false;

  // Current temperature candidate (needs to be steady before committing)
  int temp_candidate_ = -1;
  uint32_t temp_candidate_since_ = 0;

  bool heat_candidate_ = false;
  uint32_t heat_candidate_since_ = 0;
  bool ozone_candidate_ = false;
  uint32_t ozone_candidate_since_ = 0;

  std::function<void(int)> current_temp_cb_;
  std::function<void(int)> set_temp_cb_;
  std::function<void(bool)> eco_cb_;
  std::function<void(bool)> heat_cb_;
  std::function<void(bool)> ozone_cb_;
  std::function<void(const std::string &)> display_cb_;
  std::function<void(bool)> bus_cb_;
  std::function<void(const std::string &)> action_cb_;

  void commit_set_temp_(int t);
  void start_set_temp_task_(int t);
  void set_desired_(int t);

  int desired_set_temp_ = -1;
  bool enforce_pending_ = false;
  uint32_t enforce_after_ms_ = 0;
  uint32_t bus_restored_ms_ = 0;
  bool ever_bus_ok_ = false;
  uint32_t set_mode_session_start_ = 0;
  std::function<void(int)> desired_cb_;
  void start_eco_task_(bool on);
  void set_desired_eco_(bool on);
  void eco_observed_();
  int desired_eco_ = -1;
  bool eco_enforce_pending_ = false;
  uint32_t last_eco_task_end_ = 0;
  std::function<void(bool)> desired_eco_cb_;
};

}  // namespace calspa
}  // namespace esphome
