#include "calspa_driver.h"

#include <cstdlib>

#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome {
namespace calspa {

static const char *const TAG = "calspa";

// ---------------------------------------------------------------------------
// Tunables
// ---------------------------------------------------------------------------
// A pause on the clock line longer than this marks the start of a new frame.
// Measured: ~300 us between bits, ~15.8 ms between frames.
static const uint32_t FRAME_GAP_US = 3000;
// Number of bits carrying the three 7-segment digits
static const int DIGIT_BITS = 21;
// A frame must be seen this many times in a row to be accepted
static const int STABLE_FRAMES = 3;
// No accepted frame for this long => bus considered down
static const uint32_t BUS_TIMEOUT_MS = 3000;

// While the set point is being shown the display flashes (number / blank).
// A blank within this window means we are in "set mode".
static const uint32_t SET_MODE_WINDOW_MS = 1500;
// Longest time a number is shown during one flash cycle (measured ~0.5 s)
static const uint32_t FLASH_ON_MAX_MS = 900;
// A number must be steady (with no flashing) this long to be the water temp
static const uint32_t CURRENT_TEMP_STEADY_MS = 3000;
// "EC" shows periodically while economy mode is on
static const uint32_t ECO_WINDOW_MS = 6000;
// Indicator bits must be stable this long before reporting a change
static const uint32_t INDICATOR_DEBOUNCE_MS = 1500;
// After the display bus (re)appears the tub runs a boot sequence (" 20",
// " 11", " 01", ~3 s each, then the default set point). Ignore set-mode
// detection and wait this long before enforcing the owned set point.
static const uint32_t BOOT_GRACE_MS = 25000;
// Retry interval if enforcing the owned set point fails
static const uint32_t ENFORCE_RETRY_MS = 60000;

// Frame bit positions (bit 0 = first bit clocked out)
static const int HEATER_BIT = 4;
static const int OZONE_BIT = 5;

// Words are stored MSB first: frame bit i lives at word bit (31 - i)
static inline bool frame_bit(uint32_t word, int i) { return (word >> (31 - i)) & 1; }
static inline uint8_t frame_digit(uint32_t word, int k) { return (word >> (25 - 7 * k)) & 0x7F; }
static inline bool is_digit(char c) { return c >= '0' && c <= '9'; }

// ---------------------------------------------------------------------------
// Interrupt side (single instance)
// ---------------------------------------------------------------------------
static ISRInternalGPIOPin isr_data_pin;
static volatile uint32_t isr_last_edge = 0;
static volatile uint32_t isr_bits = 0;
static volatile uint8_t isr_bit_count = 0;
static volatile uint32_t isr_frame = 0;
static volatile uint32_t isr_frame_seq = 0;

static void IRAM_ATTR clock_isr(void *) {
  uint32_t now = micros();
  uint32_t level = isr_data_pin.digital_read() ? 1 : 0;
  if (now - isr_last_edge > FRAME_GAP_US) {
    if (isr_bit_count >= DIGIT_BITS) {
      isr_frame = isr_bits;
      isr_frame_seq = isr_frame_seq + 1;
    }
    isr_bits = 0;
    isr_bit_count = 0;
  }
  isr_last_edge = now;
  if (isr_bit_count < 32) {
    isr_bits = isr_bits | (level << (31 - isr_bit_count));
  }
  if (isr_bit_count < 255)
    isr_bit_count = isr_bit_count + 1;
}

// Button release runs from an esp_timer so a press can never be held longer
// than requested, even if the main loop is blocked (e.g. by a network stall).
static ISRInternalGPIOPin release_pin;
static volatile bool release_done = true;

static void release_callback(void *) {
  release_pin.digital_write(false);
  release_done = true;
}

// ---------------------------------------------------------------------------

void CalSpaDriver::setup_outputs() {
  for (InternalGPIOPin *p : {btn_temp_, btn_jets_, btn_option_, btn_light_}) {
    p->digital_write(false);
    p->setup();
    p->digital_write(false);
  }
}

void CalSpaDriver::begin() {
  clock_pin_->setup();
  data_pin_->setup();
  isr_data_pin = data_pin_->to_isr();
  esp_timer_create_args_t args = {};
  args.callback = release_callback;
  args.name = "calspa_release";
  esp_timer_create(&args, &release_timer_);
  boot_ms_ = millis();
  clock_pin_->attach_interrupt(clock_isr, static_cast<void *>(nullptr), gpio::INTERRUPT_RISING_EDGE);
}

void CalSpaDriver::seed_set_temp(int t) {
  if (set_temp_ < 0 && t >= min_set_temp_ && t <= max_set_temp_)
    set_temp_ = t;
}

char CalSpaDriver::decode_digit_(uint8_t s) {
  switch (s) {
    case 0x7E: return '0';
    case 0x30: return '1';
    case 0x6D: return '2';
    case 0x79: return '3';
    case 0x33: return '4';
    case 0x5B: return '5';
    case 0x5F: return '6';
    case 0x70: return '7';
    case 0x7F: return '8';
    case 0x7B: return '9';
    case 0x00: return ' ';
    case 0x47: return 'F';
    case 0x4E: return 'C';
    case 0x4F: return 'E';
    case 0x0E: return 'L';
    case 0x37: return 'H';
    case 0x67: return 'P';
    case 0x3E: return 'U';
    case 0x1D: return 'o';
    case 0x05: return 'r';
    case 0x0F: return 't';
    case 0x3D: return 'd';
    case 0x77: return 'A';
    case 0x01: return '-';
    default: return '?';
  }
}

bool CalSpaDriver::is_set_mode_active() const {
  uint32_t now = millis();
  if (!ever_saw_blank_ || now - last_blank_ms_ > SET_MODE_WINDOW_MS)
    return false;
  // In economy mode the display also alternates; only treat flashing as set
  // mode then if we recently pressed the temperature button ourselves.
  if (ever_saw_eco_ && now - last_eco_seen_ms_ < ECO_WINDOW_MS) {
    return now - last_temp_press_ms_ < 8000;
  }
  return true;
}

void CalSpaDriver::loop() {
  poll_frames_();
  update_timers_();
  service_presses_();
  run_task_();
}

void CalSpaDriver::poll_frames_() {
  uint32_t seq, word;
  {
    InterruptLock lock;
    seq = isr_frame_seq;
    word = isr_frame;
  }
  if (seq == last_seq_)
    return;
  last_seq_ = seq;

  // Compare only the bits we understand (digits + indicators)
  uint32_t key = word & 0xFFFFF800;  // first 21 bits
  if (key == candidate_frame_) {
    candidate_count_++;
  } else {
    candidate_frame_ = key;
    candidate_count_ = 1;
  }
  if (candidate_count_ >= STABLE_FRAMES) {
    last_frame_ms_ = millis();
    if (!bus_ok_) {
      bus_ok_ = true;
      bus_restored_ms_ = millis();
      // Either the ESP just booted or the tub lost power / rebooted:
      // in both cases verify the tub's set point once it has settled.
      enforce_pending_ = true;
      eco_enforce_pending_ = true;
      enforce_after_ms_ = bus_restored_ms_ + BOOT_GRACE_MS;
      ESP_LOGI(TAG, ever_bus_ok_ ? "Display bus restored (tub restarted?)" : "Display bus up");
      ever_bus_ok_ = true;
      if (bus_cb_)
        bus_cb_(true);
    }
    // Accept every stable frame (timing logic needs to see them all)
    accept_frame_(word);
  }
}

void CalSpaDriver::accept_frame_(uint32_t word) {
  uint32_t now = millis();
  last_accepted_frame_ = word;

  // Indicators (blank flash frames carry no indicator bits - skip them)
  if ((word & 0xFFFFF800) != 0) {
    bool h = frame_bit(word, HEATER_BIT);
    bool o = frame_bit(word, OZONE_BIT);
    if (h != heat_candidate_) {
      heat_candidate_ = h;
      heat_candidate_since_ = now;
    }
    if (o != ozone_candidate_) {
      ozone_candidate_ = o;
      ozone_candidate_since_ = now;
    }
  }

  // Digits (mask the indicator bits out of the first digit)
  uint8_t s0 = frame_digit(word, 0) & ~((1 << (6 - HEATER_BIT)) | (1 << (6 - OZONE_BIT)));
  char c0 = decode_digit_(s0);
  char c1 = decode_digit_(frame_digit(word, 1));
  char c2 = decode_digit_(frame_digit(word, 2));
  std::string text{c0, c1, c2};

  if (display_text_ != text) {
    display_text_ = text;
    ESP_LOGV(TAG, "Display: '%s' raw=%08x", text.c_str(), (unsigned) word);
    if (display_cb_)
      display_cb_(display_text_);
  }

  bool blank = (c0 == ' ' && c1 == ' ' && c2 == ' ');
  bool eco_text = (c1 == 'E' && c2 == 'C') || (c0 == 'E' && c1 == 'C');
  bool numeric = (c0 == ' ' || c0 == '1') && is_digit(c1) && is_digit(c2);

  if (blank) {
    // A number that is followed by a blank is part of the set-point flash.
    // (The value shown after the final blank is the water temperature.)
    // Flash "on" phases last ~0.5 s; a steady water-temperature reading
    // right before the first blank is shown much longer and is ignored.
    if (flash_candidate_ > 0 && now - flash_candidate_ms_ <= FLASH_ON_MAX_MS) {
      if (flash_candidate_ != set_mode_value_) {
        ESP_LOGD(TAG, "Set mode value: %d", flash_candidate_);
      }
      set_mode_value_ = flash_candidate_;
      set_mode_value_ms_ = now;
    }
    flash_candidate_ = -1;
    last_blank_ms_ = now;
    ever_saw_blank_ = true;
    temp_candidate_ = -1;
    return;
  }

  if (eco_text) {
    last_eco_seen_ms_ = now;
    ever_saw_eco_ = true;
    if (!eco_ || !eco_known_) {
      eco_ = true;
      eco_known_ = true;
      ESP_LOGI(TAG, "Eco mode: ON");
      if (eco_cb_)
        eco_cb_(true);
      eco_observed_();
    }
    return;
  }

  if (!numeric) {
    // Unknown message (error code etc.) - shown in display text only
    temp_candidate_ = -1;
    return;
  }

  int value = (c0 == '1' ? 100 : 0) + (c1 - '0') * 10 + (c2 - '0');

  // Remember the number; it only becomes the set point if a blank follows
  if (value != flash_candidate_) {
    flash_candidate_ = value;
    flash_candidate_ms_ = now;
  }

  if (is_set_mode_active()) {
    temp_candidate_ = -1;
    return;
  }

  // Possibly the current water temperature; require it to be steady
  if (value != temp_candidate_) {
    temp_candidate_ = value;
    temp_candidate_since_ = now;
  }
}

void CalSpaDriver::commit_set_temp_(int t) {
  if (t < min_set_temp_ - 20 || t > max_set_temp_ + 5)
    return;
  if (t != set_temp_) {
    set_temp_ = t;
    ESP_LOGI(TAG, "Set temperature: %d", t);
  }
  if (set_temp_cb_)
    set_temp_cb_(t);
}

void CalSpaDriver::update_timers_() {
  uint32_t now = millis();

  // Bus health
  if (bus_ok_ && now - last_frame_ms_ > BUS_TIMEOUT_MS) {
    bus_ok_ = false;
    ESP_LOGW(TAG, "Display bus lost");
    if (bus_cb_)
      bus_cb_(false);
  }
  if (!bus_ok_)
    return;

  // Set mode exit => the last value shown is the set point
  bool sm = is_set_mode_active();
  if (sm && !was_set_mode_) {
    set_mode_session_start_ = now;
  }
  if (was_set_mode_ && !sm) {
    bool seen_this_session = set_mode_value_ > 0 && set_mode_value_ms_ >= set_mode_session_start_;
    bool in_boot_grace = now - bus_restored_ms_ < BOOT_GRACE_MS;
    if (seen_this_session && !in_boot_grace && task_ == Task::None) {
      // Someone changed (or looked at) the set point at the panel.
      // A panel change is a deliberate choice: adopt it as the owned value.
      commit_set_temp_(set_mode_value_);
      if (set_mode_value_ >= min_set_temp_ && set_mode_value_ <= max_set_temp_ &&
          set_mode_value_ != desired_set_temp_ && now - last_temp_press_ms_ > 8000) {
        ESP_LOGI(TAG, "Panel change: owned set point %d -> %d", desired_set_temp_, set_mode_value_);
        set_desired_(set_mode_value_);
      }
    }
  }
  was_set_mode_ = sm;

  // Enforce the owned set point after an ESP boot or tub restart
  if (enforce_pending_ && task_ == Task::None && !sm && (int32_t) (now - enforce_after_ms_) >= 0 &&
      press_queue_empty_()) {
    enforce_pending_ = false;
    if (desired_set_temp_ > 0) {
      ESP_LOGI(TAG, "Verifying tub set point against owned value %d", desired_set_temp_);
      start_set_temp_task_(desired_set_temp_);
    } else {
      request_reveal_set_temp();
    }
  }

  // Then enforce the owned eco mode (once the set point is settled)
  if (eco_enforce_pending_ && !enforce_pending_ && task_ == Task::None && !sm && eco_known_ &&
      (int32_t) (now - enforce_after_ms_) >= 0 && press_queue_empty_()) {
    eco_enforce_pending_ = false;
    if (desired_eco_ < 0) {
      set_desired_eco_(eco_);  // nothing owned yet: adopt what the tub has
    } else if ((desired_eco_ == 1) != eco_) {
      ESP_LOGI(TAG, "Restoring owned eco mode: %s", desired_eco_ ? "on" : "off");
      start_eco_task_(desired_eco_ == 1);
    }
  }

  // Current temperature
  if (temp_candidate_ > 0 && !sm && now - temp_candidate_since_ >= CURRENT_TEMP_STEADY_MS &&
      now - last_blank_ms_ >= CURRENT_TEMP_STEADY_MS && temp_candidate_ != current_temp_) {
    current_temp_ = temp_candidate_;
    ESP_LOGD(TAG, "Current temperature: %d", current_temp_);
    if (current_temp_cb_)
      current_temp_cb_(current_temp_);
  }

  // Eco timeout (only decide "off" once we've been watching long enough)
  if (now - boot_ms_ > ECO_WINDOW_MS) {
    bool eco_now = ever_saw_eco_ && now - last_eco_seen_ms_ < ECO_WINDOW_MS;
    if (!eco_known_ || eco_now != eco_) {
      eco_ = eco_now;
      eco_known_ = true;
      ESP_LOGI(TAG, "Eco mode: %s", eco_ ? "ON" : "OFF");
      if (eco_cb_)
        eco_cb_(eco_);
      eco_observed_();
    }
  }

  // Indicators
  if ((!indicators_known_ || heat_candidate_ != heat_on_) && now - heat_candidate_since_ >= INDICATOR_DEBOUNCE_MS &&
      now - boot_ms_ >= INDICATOR_DEBOUNCE_MS) {
    indicators_known_ = true;
    heat_on_ = heat_candidate_;
    ESP_LOGD(TAG, "Heater: %s", heat_on_ ? "ON" : "OFF");
    if (heat_cb_)
      heat_cb_(heat_on_);
  }
  if ((!ozone_known_ || ozone_candidate_ != ozone_on_) && now - ozone_candidate_since_ >= INDICATOR_DEBOUNCE_MS &&
      now - boot_ms_ >= INDICATOR_DEBOUNCE_MS) {
    ozone_known_ = true;
    ozone_on_ = ozone_candidate_;
    ESP_LOGD(TAG, "Ozone: %s", ozone_on_ ? "ON" : "OFF");
    if (ozone_cb_)
      ozone_cb_(ozone_on_);
  }
}

// ---------------------------------------------------------------------------
// Buttons
// ---------------------------------------------------------------------------
InternalGPIOPin *CalSpaDriver::pin_for_(Button b) const {
  switch (b) {
    case Button::Temp: return btn_temp_;
    case Button::Jets: return btn_jets_;
    case Button::Light: return btn_light_;
    case Button::Option: return btn_option_;
  }
  return btn_temp_;
}

bool CalSpaDriver::enqueue_press_(Button b, uint16_t hold_ms, uint16_t gap_ms) {
  int next = (press_tail_ + 1) % PRESS_QUEUE_LEN;
  if (next == press_head_)
    return false;
  press_queue_[press_tail_] = {b, hold_ms, gap_ms};
  press_tail_ = next;
  return true;
}

void CalSpaDriver::service_presses_() {
  uint32_t now = millis();
  switch (press_state_) {
    case PressState::Idle:
      if (press_head_ != press_tail_) {
        Press p = press_queue_[press_head_];
        press_head_ = (press_head_ + 1) % PRESS_QUEUE_LEN;
        InternalGPIOPin *pin = pin_for_(p.button);
        active_gap_ = p.gap_ms;
        if (p.button == Button::Temp)
          last_temp_press_ms_ = now;
        release_pin = pin->to_isr();
        release_done = false;
        pin->digital_write(true);
        esp_timer_start_once(release_timer_, (uint64_t) p.hold_ms * 1000ULL);
        press_state_ = PressState::Holding;
        press_state_since_ = now;
        ESP_LOGD(TAG, "Press GPIO%u (%u ms)", (unsigned) pin->get_pin(), (unsigned) p.hold_ms);
      }
      break;
    case PressState::Holding:
      if (release_done) {
        press_state_ = PressState::Gap;
        press_state_since_ = now;
      }
      break;
    case PressState::Gap:
      if (now - press_state_since_ >= active_gap_) {
        press_state_ = PressState::Idle;
      }
      break;
  }
}

bool CalSpaDriver::press_button(Button b, uint16_t hold_ms) {
  if (task_ != Task::None) {
    ESP_LOGW(TAG, "Button press rejected: busy with a task");
    return false;
  }
  if (b == Button::Jets) {
    // Limit jets presses to protect the pump motor
    uint32_t now = millis();
    if (jets_pressed_ever_ && now - last_jets_press_ms_ < jets_min_interval_ms_) {
      ESP_LOGW(TAG, "Jets press rejected: less than %u ms since the last one", (unsigned) jets_min_interval_ms_);
      return false;
    }
    if (!enqueue_press_(b, hold_ms))
      return false;
    last_jets_press_ms_ = now;
    jets_pressed_ever_ = true;
    return true;
  }
  return enqueue_press_(b, hold_ms);
}

// ---------------------------------------------------------------------------
// Closed-loop tasks
// ---------------------------------------------------------------------------
bool CalSpaDriver::request_set_temp(int t) {
  if (t < min_set_temp_ || t > max_set_temp_) {
    action_("set_temp " + std::to_string(t) + ": rejected (out of range)");
    return false;
  }
  // The requested value becomes the owned set point immediately; if the tub
  // can't be reached right now it is applied as soon as it can.
  set_desired_(t);
  if (!bus_ok_ || (task_ != Task::None && task_ != Task::SetTemp)) {
    enforce_pending_ = true;
    if (!bus_ok_)
      enforce_after_ms_ = millis();
    action_("set_temp " + std::to_string(t) + ": queued");
    return true;
  }
  if (task_ == Task::SetTemp) {
    target_ = t;  // retarget the running task
    return true;
  }
  start_set_temp_task_(t);
  return true;
}

void CalSpaDriver::start_set_temp_task_(int t) {
  task_ = Task::SetTemp;
  target_ = t;
  presses_ = flips_ = no_change_ = attempts_ = 0;
  task_start_ = millis();
  set_step_(Step::Start);
  ESP_LOGI(TAG, "Task: set temperature to %d", t);
}

void CalSpaDriver::set_desired_(int t) {
  if (t == desired_set_temp_)
    return;
  desired_set_temp_ = t;
  if (desired_cb_)
    desired_cb_(t);
}

void CalSpaDriver::seed_desired_set_temp(int t) {
  if (t >= min_set_temp_ && t <= max_set_temp_)
    desired_set_temp_ = t;
}

bool CalSpaDriver::request_eco(bool on) {
  // The requested mode becomes the owned mode immediately
  set_desired_eco_(on);
  if (!bus_ok_ || task_ != Task::None) {
    eco_enforce_pending_ = true;
    if (!bus_ok_)
      enforce_after_ms_ = millis();
    action_(std::string("eco ") + (on ? "on" : "off") + ": queued");
    return true;
  }
  if (eco_known_ && eco_ == on) {
    if (eco_cb_)
      eco_cb_(eco_);  // re-publish state
    return true;
  }
  start_eco_task_(on);
  return true;
}

void CalSpaDriver::start_eco_task_(bool on) {
  task_ = Task::Eco;
  eco_target_ = on;
  attempts_ = 0;
  task_start_ = millis();
  set_step_(Step::Start);
  ESP_LOGI(TAG, "Task: eco %s", on ? "on" : "off");
}

void CalSpaDriver::set_desired_eco_(bool on) {
  int v = on ? 1 : 0;
  if (v == desired_eco_)
    return;
  desired_eco_ = v;
  if (desired_eco_cb_)
    desired_eco_cb_(on);
}

void CalSpaDriver::seed_desired_eco(int v) {
  if (v == 0 || v == 1)
    desired_eco_ = v;
}

// Called whenever the observed eco state changes. A change we did not cause,
// outside the post-boot window, was made at the panel: adopt it.
void CalSpaDriver::eco_observed_() {
  uint32_t now = millis();
  if (task_ != Task::None)
    return;
  if (now - bus_restored_ms_ < BOOT_GRACE_MS)
    return;
  if (now - last_eco_task_end_ < 15000)
    return;
  if (desired_eco_ >= 0 && (desired_eco_ == 1) != eco_) {
    ESP_LOGI(TAG, "Panel change: owned eco %d -> %d", desired_eco_, eco_);
    set_desired_eco_(eco_);
  }
}

bool CalSpaDriver::request_reveal_set_temp() {
  if (!bus_ok_ || task_ != Task::None)
    return false;
  task_ = Task::Reveal;
  attempts_ = 0;
  task_start_ = millis();
  set_step_(Step::Start);
  ESP_LOGI(TAG, "Task: reveal set temperature");
  return true;
}

void CalSpaDriver::set_step_(Step s) {
  step_ = s;
  step_start_ = millis();
}

void CalSpaDriver::finish_task_(bool ok, const std::string &msg) {
  if (ok) {
    ESP_LOGI(TAG, "Task finished (ok): %s", msg.c_str());
  } else {
    ESP_LOGW(TAG, "Task finished (FAILED): %s", msg.c_str());
  }
  if (task_ == Task::SetTemp && !ok) {
    // Keep trying to reach the owned set point
    enforce_pending_ = true;
    enforce_after_ms_ = millis() + ENFORCE_RETRY_MS;
  } else if (task_ == Task::SetTemp && ok && target_ != desired_set_temp_) {
    enforce_pending_ = true;  // desired changed while we were working
    enforce_after_ms_ = millis();
  }
  if (task_ == Task::Eco) {
    last_eco_task_end_ = millis();
    if (!ok) {
      eco_enforce_pending_ = true;
      enforce_after_ms_ = millis() + ENFORCE_RETRY_MS;
    } else if (desired_eco_ >= 0 && (desired_eco_ == 1) != eco_target_) {
      eco_enforce_pending_ = true;
      enforce_after_ms_ = millis();
    }
  }
  action_(msg);
  task_ = Task::None;
  step_ = Step::Start;
}

void CalSpaDriver::run_task_() {
  if (task_ == Task::None)
    return;
  uint32_t now = millis();
  uint32_t in_step = now - step_start_;

  if (!press_queue_empty_())
    return;  // let queued presses complete first

  if (now - task_start_ > 180000UL) {
    finish_task_(false, "task timed out");
    return;
  }

  bool sm = is_set_mode_active();

  // ---------------- Economy mode toggle ----------------
  if (task_ == Task::Eco) {
    std::string name = std::string("eco ") + (eco_target_ ? "on" : "off");
    switch (step_) {
      case Step::Start:
        if (sm) {
          // Wait for any set mode to time out first
          if (in_step > 30000) {
            finish_task_(false, name + ": failed (display stuck flashing)");
          }
          return;
        }
        attempts_++;
        // Mode change = Temp followed by Light
        enqueue_press_(Button::Temp, 200, 400);
        enqueue_press_(Button::Light, 200, 300);
        set_step_(Step::EcoWait);
        return;
      case Step::EcoWait:
        if (eco_target_ && ever_saw_eco_ && now - last_eco_seen_ms_ < 2000 && last_eco_seen_ms_ > step_start_) {
          finish_task_(true, name + ": ok");
          return;
        }
        if (!eco_target_ && in_step > ECO_WINDOW_MS + 2000 &&
            (!ever_saw_eco_ || now - last_eco_seen_ms_ > ECO_WINDOW_MS)) {
          finish_task_(true, name + ": ok");
          return;
        }
        if (in_step > ECO_WINDOW_MS + 6000) {
          if (attempts_ < 2) {
            set_step_(Step::Start);
          } else {
            finish_task_(false, name + ": failed (no change on display)");
          }
        }
        return;
      default:
        set_step_(Step::Start);
        return;
    }
  }

  // ---------------- Set point (Reveal / SetTemp) ----------------
  std::string name = task_ == Task::Reveal ? std::string("reveal") : "set_temp " + std::to_string(target_);
  switch (step_) {
    case Step::Start:
      if (sm && set_mode_value_ > 0) {
        set_step_(Step::Adjust);
        return;
      }
      attempts_++;
      if (attempts_ > 3) {
        finish_task_(false, name + ": failed (tub did not respond to temp button)");
        return;
      }
      set_mode_value_ = -1;
      enqueue_press_(Button::Temp);
      set_step_(Step::WaitSetMode);
      return;

    case Step::WaitSetMode:
      if (sm && set_mode_value_ > 0) {
        set_step_(Step::Adjust);
      } else if (in_step > 4000) {
        set_step_(Step::Start);
      }
      return;

    case Step::Adjust: {
      if (!sm) {
        set_step_(Step::Start);
        return;
      }
      int v = set_mode_value_;
      if (task_ == Task::Reveal) {
        target_ = v;
        task_succeeded_ = true;
        set_step_(Step::WaitExit);
        return;
      }
      if (v == target_) {
        task_succeeded_ = true;
        set_step_(Step::WaitExit);
        return;
      }
      if (++presses_ > 60) {
        finish_task_(false, name + ": failed (too many presses)");
        return;
      }
      value_before_press_ = v;
      enqueue_press_(Button::Temp);
      set_step_(Step::WaitUpdate);
      return;
    }

    case Step::WaitUpdate: {
      int v = set_mode_value_;
      if (v != value_before_press_ && v > 0 && set_mode_value_ms_ > step_start_) {
        no_change_ = 0;
        if (std::abs(v - target_) < std::abs(value_before_press_ - target_)) {
          set_step_(Step::Adjust);  // moving the right way
        } else {
          // Moving away from the target: let set mode time out so the
          // tub reverses direction, then start again.
          flips_++;
          ESP_LOGD(TAG, "Set point moving the wrong way (%d -> %d), waiting for direction change",
                   value_before_press_, v);
          if (flips_ > 4) {
            finish_task_(false, name + ": failed (could not change direction)");
            return;
          }
          task_succeeded_ = false;
          set_step_(Step::WaitExit);
        }
      } else if (in_step > 2500) {
        if (!sm) {
          set_step_(Step::Start);
          return;
        }
        // Press didn't change the value (limit reached, or press missed)
        if (++no_change_ >= 3) {
          flips_++;
          no_change_ = 0;
          task_succeeded_ = false;
          set_step_(Step::WaitExit);
        } else {
          set_step_(Step::Adjust);
        }
      }
      return;
    }

    case Step::WaitExit:
      if (sm) {
        if (in_step > 30000)
          finish_task_(false, name + ": failed (display stuck flashing)");
        return;
      }
      // Give the display a moment after leaving set mode
      if (in_step < 1000)
        return;
      if (task_succeeded_) {
        task_succeeded_ = false;
        commit_set_temp_(target_);
        finish_task_(true, name + ": ok (" + std::to_string(target_) + ")");
      } else {
        attempts_ = 0;
        set_step_(Step::Start);
      }
      return;

    default:
      set_step_(Step::Start);
      return;
  }
}

}  // namespace calspa
}  // namespace esphome
