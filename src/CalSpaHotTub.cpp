#include "CalSpaHotTub.h"
#include "soc/gpio_reg.h"
#include "driver/gpio.h"
#include "esp_timer.h"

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
static const unsigned long BUS_TIMEOUT_MS = 3000;

// While the set point is being shown the display flashes (number / blank).
// A blank within this window means we are in "set mode".
static const unsigned long SET_MODE_WINDOW_MS = 1500;
// Longest time a number is shown during one flash cycle (measured ~0.5 s)
static const unsigned long FLASH_ON_MAX_MS = 900;
// A number must be steady (with no flashing) this long to be the water temp
static const unsigned long CURRENT_TEMP_STEADY_MS = 3000;
// "EC" shows periodically while economy mode is on
static const unsigned long ECO_WINDOW_MS = 6000;
// Indicator bits must be stable this long before reporting a change
static const unsigned long INDICATOR_DEBOUNCE_MS = 1500;
// After the display bus (re)appears the tub runs a boot sequence (" 20",
// " 11", " 01", ~3 s each, then the default set point). Ignore set-mode
// detection and wait this long before enforcing the owned set point.
static const unsigned long BOOT_GRACE_MS = 25000;
// Retry interval if enforcing the owned set point fails
static const unsigned long ENFORCE_RETRY_MS = 60000;

// Frame bit positions (bit 0 = first bit clocked out)
static const int HEATER_BIT = 4;
static const int OZONE_BIT = 5;

// Words are stored MSB first: frame bit i lives at word bit (31 - i)
static inline bool frameBit(uint32_t word, int i) { return (word >> (31 - i)) & 1; }
static inline uint8_t frameDigit(uint32_t word, int k) { return (word >> (25 - 7 * k)) & 0x7F; }

// ---------------------------------------------------------------------------
// Interrupt side
// ---------------------------------------------------------------------------
static volatile uint32_t isrLastEdge = 0;
static volatile uint32_t isrBits = 0;
static volatile uint8_t isrBitCount = 0;
static volatile uint32_t isrFrame = 0;
static volatile uint8_t isrFrameLen = 0;
static volatile uint32_t isrFrameSeq = 0;

static void IRAM_ATTR clockIsr() {
    uint32_t now = micros();
    uint32_t level = (REG_READ(GPIO_IN_REG) >> PIN_DATA) & 1;
    if (now - isrLastEdge > FRAME_GAP_US) {
        if (isrBitCount >= DIGIT_BITS) {
            isrFrame = isrBits;
            isrFrameLen = isrBitCount;
            isrFrameSeq++;
        }
        isrBits = 0;
        isrBitCount = 0;
    }
    isrLastEdge = now;
    if (isrBitCount < 32) {
        isrBits |= level << (31 - isrBitCount);
    }
    if (isrBitCount < 255) isrBitCount++;
}

// Button release runs from an esp_timer so a press can never be held longer
// than requested, even if loop() is blocked (e.g. by a network timeout).
static esp_timer_handle_t releaseTimer = nullptr;
static volatile uint8_t releasePin = 0;
static volatile bool releaseDone = true;

static void releaseCallback(void *) {
    digitalWrite(releasePin, LOW);
    releaseDone = true;
}

// ---------------------------------------------------------------------------

CalSpaHotTub::CalSpaHotTub() {}

void CalSpaHotTub::begin() {
    const uint8_t outs[] = {PIN_BTN_TEMP, PIN_BTN_JETS, PIN_BTN_OPTION, PIN_BTN_LIGHT};
    for (uint8_t p : outs) {
        digitalWrite(p, LOW);
        pinMode(p, OUTPUT);
        digitalWrite(p, LOW);
        gpio_set_drive_capability((gpio_num_t)p, GPIO_DRIVE_CAP_3);
    }
    pinMode(PIN_CLOCK, INPUT);
    pinMode(PIN_DATA, INPUT);
    esp_timer_create_args_t args = {};
    args.callback = releaseCallback;
    args.name = "btn_release";
    esp_timer_create(&args, &releaseTimer);
    bootMs = millis();
    attachInterrupt(digitalPinToInterrupt(PIN_CLOCK), clockIsr, RISING);
}

void CalSpaHotTub::seedSetTemp(int t) {
    if (setTemp < 0 && t >= Config::MIN_SET_TEMP && t <= Config::MAX_SET_TEMP) {
        setTemp = t;
    }
}

char CalSpaHotTub::decodeDigit(uint8_t s) {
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

bool CalSpaHotTub::isSetModeActive() const {
    if (!everSawBlank || millis() - lastBlankMs > SET_MODE_WINDOW_MS) return false;
    // In economy mode the display also alternates; only treat flashing as set
    // mode then if we recently pressed the temperature button ourselves.
    if (everSawEco && millis() - lastEcoSeenMs < ECO_WINDOW_MS) {
        return millis() - lastTempPressMs < 8000;
    }
    return true;
}

void CalSpaHotTub::loop() {
    pollFrames();
    updateTimers();
    servicePresses();
    runTask();
}

void CalSpaHotTub::pollFrames() {
    uint32_t seq, word;
    noInterrupts();
    seq = isrFrameSeq;
    word = isrFrame;
    interrupts();
    if (seq == lastSeq) return;
    lastSeq = seq;

    // Compare only the bits we understand (digits + indicators)
    uint32_t key = word & 0xFFFFF800; // first 21 bits
    if (key == candidateFrame) {
        candidateCount++;
    } else {
        candidateFrame = key;
        candidateCount = 1;
    }
    if (candidateCount >= STABLE_FRAMES) {
        lastFrameMs = millis();
        if (!busOk) {
            busOk = true;
            busRestoredMs = millis();
            // Either the ESP just booted or the tub lost power / rebooted:
            // in both cases verify the tub's set point once it has settled.
            enforcePending = true;
            ecoEnforcePending = true;
            enforceAfterMs = busRestoredMs + BOOT_GRACE_MS;
            Serial.println(everBusOk ? "Display bus restored (tub restarted?)" : "Display bus up");
            everBusOk = true;
            if (busCb) busCb(true);
        }
        // Accept every stable frame (timing logic needs to see them all)
        acceptFrame(word);
    }
}

void CalSpaHotTub::acceptFrame(uint32_t word) {
    unsigned long now = millis();
    lastAcceptedFrame = word;
    acceptedFrames++;

    // Indicators (blank flash frames carry no indicator bits - skip them)
    if ((word & 0xFFFFF800) != 0) {
        bool h = frameBit(word, HEATER_BIT);
        bool o = frameBit(word, OZONE_BIT);
        if (h != heatCandidate) { heatCandidate = h; heatCandidateSince = now; }
        if (o != ozoneCandidate) { ozoneCandidate = o; ozoneCandidateSince = now; }
    }

    // Digits (mask the indicator bits out of the first digit)
    uint8_t s0 = frameDigit(word, 0) & ~((1 << (6 - HEATER_BIT)) | (1 << (6 - OZONE_BIT)));
    char c0 = decodeDigit(s0);
    char c1 = decodeDigit(frameDigit(word, 1));
    char c2 = decodeDigit(frameDigit(word, 2));
    char text[4] = {c0, c1, c2, 0};

    if (displayText != text) {
        displayText = text;
        if (displayCb) displayCb(displayText);
    }

    bool blank = (c0 == ' ' && c1 == ' ' && c2 == ' ');
    bool ecoText = (c1 == 'E' && c2 == 'C') || (c0 == 'E' && c1 == 'C');
    bool numeric = (c0 == ' ' || c0 == '1') && isDigit(c1) && isDigit(c2);

    if (blank) {
        // A number that is followed by a blank is part of the set-point flash.
        // (The value shown after the final blank is the water temperature.)
        // Flash "on" phases last ~0.5 s; a steady water-temperature reading
        // right before the first blank is shown much longer and is ignored.
        if (flashCandidate > 0 && now - flashCandidateMs <= FLASH_ON_MAX_MS) {
            if (flashCandidate != setModeValue) {
                Serial.printf("Set mode value: %d\n", flashCandidate);
            }
            setModeValue = flashCandidate;
            setModeValueMs = now;
        }
        flashCandidate = -1;
        lastBlankMs = now;
        everSawBlank = true;
        tempCandidate = -1;
        return;
    }

    if (ecoText) {
        lastEcoSeenMs = now;
        everSawEco = true;
        if (!eco || !ecoKnown) {
            eco = true;
            ecoKnown = true;
            Serial.println("Eco mode: ON");
            if (ecoCb) ecoCb(true);
            ecoObserved();
        }
        return;
    }

    if (!numeric) {
        // Unknown message (error code etc.) - shown in display text only
        tempCandidate = -1;
        return;
    }

    int value = (c0 == '1' ? 100 : 0) + (c1 - '0') * 10 + (c2 - '0');

    // Remember the number; it only becomes the set point if a blank follows
    if (value != flashCandidate) {
        flashCandidate = value;
        flashCandidateMs = now;
    }

    if (isSetModeActive()) {
        tempCandidate = -1;
        return;
    }

    // Possibly the current water temperature; require it to be steady
    if (value != tempCandidate) {
        tempCandidate = value;
        tempCandidateSince = now;
    }
}

void CalSpaHotTub::commitSetTemp(int t) {
    if (t < Config::MIN_SET_TEMP - 20 || t > Config::MAX_SET_TEMP + 5) return;
    if (t != setTemp) {
        setTemp = t;
        Serial.printf("Set temperature: %d\n", t);
    }
    // Always notify so a retained MQTT value is refreshed
    if (setTempCb) setTempCb(t);
}

void CalSpaHotTub::updateTimers() {
    unsigned long now = millis();

    // Bus health
    if (busOk && now - lastFrameMs > BUS_TIMEOUT_MS) {
        busOk = false;
        Serial.println("Display bus lost");
        if (busCb) busCb(false);
    }
    if (!busOk) return;

    // Set mode exit => the last value shown is the set point
    bool sm = isSetModeActive();
    if (sm && !wasSetMode) {
        setModeSessionStart = now;
    }
    if (wasSetMode && !sm) {
        bool seenThisSession = setModeValue > 0 && setModeValueMs >= setModeSessionStart;
        bool inBootGrace = now - busRestoredMs < BOOT_GRACE_MS;
        if (seenThisSession && !inBootGrace && task == Task::None) {
            // Someone changed (or looked at) the set point at the panel.
            // A panel change is a deliberate choice: adopt it as the owned value.
            commitSetTemp(setModeValue);
            if (setModeValue >= Config::MIN_SET_TEMP && setModeValue <= Config::MAX_SET_TEMP &&
                setModeValue != desiredSetTemp && millis() - lastTempPressMs > 8000) {
                Serial.printf("Panel change: owned set point %d -> %d\n", desiredSetTemp, setModeValue);
                setDesired(setModeValue);
            }
        }
    }
    wasSetMode = sm;

    // Enforce the owned set point after an ESP boot or tub restart
    if (enforcePending && task == Task::None && !sm && (long)(now - enforceAfterMs) >= 0 &&
        pressQueueEmpty()) {
        enforcePending = false;
        if (desiredSetTemp > 0) {
            Serial.printf("Verifying tub set point against owned value %d\n", desiredSetTemp);
            enforcing = true;
            startSetTempTask(desiredSetTemp);
        } else {
            requestRevealSetTemp();
        }
    }

    // Then enforce the owned eco mode (once the set point is settled)
    if (ecoEnforcePending && !enforcePending && task == Task::None && !sm && ecoKnown &&
        (long)(now - enforceAfterMs) >= 0 && pressQueueEmpty()) {
        ecoEnforcePending = false;
        if (desiredEco < 0) {
            setDesiredEco(eco); // nothing owned yet: adopt what the tub has
        } else if ((desiredEco == 1) != eco) {
            Serial.printf("Restoring owned eco mode: %s\n", desiredEco ? "on" : "off");
            startEcoTask(desiredEco == 1);
        }
    }

    // Current temperature
    if (tempCandidate > 0 && !sm && now - tempCandidateSince >= CURRENT_TEMP_STEADY_MS &&
        now - lastBlankMs >= CURRENT_TEMP_STEADY_MS && tempCandidate != currentTemp) {
        currentTemp = tempCandidate;
        Serial.printf("Current temperature: %d\n", currentTemp);
        if (currentTempCb) currentTempCb(currentTemp);
    }

    // Eco timeout (only decide "off" once we've been watching long enough)
    if (now - bootMs > ECO_WINDOW_MS) {
        bool ecoNow = everSawEco && now - lastEcoSeenMs < ECO_WINDOW_MS;
        if (!ecoKnown || ecoNow != eco) {
            eco = ecoNow;
            ecoKnown = true;
            Serial.printf("Eco mode: %s\n", eco ? "ON" : "OFF");
            if (ecoCb) ecoCb(eco);
            ecoObserved();
        }
    }

    // Indicators
    if ((!indicatorsKnown || heatCandidate != heatOn) && now - heatCandidateSince >= INDICATOR_DEBOUNCE_MS &&
        now - bootMs >= INDICATOR_DEBOUNCE_MS) {
        indicatorsKnown = true;
        heatOn = heatCandidate;
        Serial.printf("Heater: %s\n", heatOn ? "ON" : "OFF");
        if (heatCb) heatCb(heatOn);
    }
    if ((!ozoneKnown || ozoneCandidate != ozoneOn) && now - ozoneCandidateSince >= INDICATOR_DEBOUNCE_MS &&
        now - bootMs >= INDICATOR_DEBOUNCE_MS) {
        ozoneKnown = true;
        ozoneOn = ozoneCandidate;
        Serial.printf("Ozone: %s\n", ozoneOn ? "ON" : "OFF");
        if (ozoneCb) ozoneCb(ozoneOn);
    }
}

// ---------------------------------------------------------------------------
// Buttons
// ---------------------------------------------------------------------------
uint8_t CalSpaHotTub::pinFor(Button b) {
    switch (b) {
    case Button::Temp: return PIN_BTN_TEMP;
    case Button::Jets: return PIN_BTN_JETS;
    case Button::Light: return PIN_BTN_LIGHT;
    case Button::Option: return PIN_BTN_OPTION;
    }
    return PIN_BTN_TEMP;
}

bool CalSpaHotTub::enqueuePress(Button b, uint16_t holdMs, uint16_t gapMs) {
    int next = (pressTail + 1) % PRESS_QUEUE_LEN;
    if (next == pressHead) return false;
    pressQueue[pressTail] = {b, holdMs, gapMs};
    pressTail = next;
    return true;
}

void CalSpaHotTub::servicePresses() {
    unsigned long now = millis();
    switch (pressState) {
    case PressState::Idle:
        if (pressHead != pressTail) {
            Press p = pressQueue[pressHead];
            pressHead = (pressHead + 1) % PRESS_QUEUE_LEN;
            activePin = pinFor(p.button);
            activeGap = p.gapMs;
            activeHold = p.holdMs;
            if (p.button == Button::Temp) lastTempPressMs = now;
            releasePin = activePin;
            releaseDone = false;
            digitalWrite(activePin, HIGH);
            esp_timer_start_once(releaseTimer, (uint64_t)activeHold * 1000ULL);
            pressState = PressState::Holding;
            pressStateSince = now;
            Serial.printf("Press pin %d (%d ms)\n", activePin, p.holdMs);
        }
        break;
    case PressState::Holding: {
        if (releaseDone) {
            pressState = PressState::Gap;
            pressStateSince = now;
        }
        break;
    }
    case PressState::Gap:
        if (now - pressStateSince >= activeGap) {
            pressState = PressState::Idle;
        }
        break;
    }
}

bool CalSpaHotTub::pressButton(Button b, uint16_t holdMs) {
    if (task != Task::None) return false;
    return enqueuePress(b, holdMs);
}

// ---------------------------------------------------------------------------
// Closed-loop tasks
// ---------------------------------------------------------------------------
bool CalSpaHotTub::requestSetTemp(int t) {
    if (t < Config::MIN_SET_TEMP || t > Config::MAX_SET_TEMP) {
        if (actionCb) actionCb("set_temp " + String(t) + ": rejected (out of range)");
        return false;
    }
    // The requested value becomes the owned set point immediately; if the tub
    // can't be reached right now it is applied as soon as it can.
    setDesired(t);
    if (!busOk || (task != Task::None && task != Task::SetTemp)) {
        enforcePending = true;
        if (!busOk) enforceAfterMs = millis();
        if (actionCb) actionCb("set_temp " + String(t) + ": queued");
        return true;
    }
    if (task == Task::SetTemp) {
        target = t; // retarget the running task
        return true;
    }
    startSetTempTask(t);
    return true;
}

void CalSpaHotTub::startSetTempTask(int t) {
    task = Task::SetTemp;
    target = t;
    presses = flips = noChange = attempts = 0;
    taskStart = millis();
    setStep(Step::Start);
    Serial.printf("Task: set temperature to %d\n", t);
}

void CalSpaHotTub::setDesired(int t) {
    if (t == desiredSetTemp) return;
    desiredSetTemp = t;
    if (desiredCb) desiredCb(t);
}

void CalSpaHotTub::seedDesiredSetTemp(int t) {
    if (t >= Config::MIN_SET_TEMP && t <= Config::MAX_SET_TEMP) desiredSetTemp = t;
}

bool CalSpaHotTub::requestEco(bool on) {
    // The requested mode becomes the owned mode immediately
    setDesiredEco(on);
    if (!busOk || task != Task::None) {
        ecoEnforcePending = true;
        if (!busOk) enforceAfterMs = millis();
        if (actionCb) actionCb(String("eco ") + (on ? "on" : "off") + ": queued");
        return true;
    }
    if (ecoKnown && eco == on) {
        if (ecoCb) ecoCb(eco); // re-publish state
        return true;
    }
    startEcoTask(on);
    return true;
}

void CalSpaHotTub::startEcoTask(bool on) {
    task = Task::Eco;
    ecoTarget = on;
    attempts = 0;
    taskStart = millis();
    setStep(Step::Start);
    Serial.printf("Task: eco %s\n", on ? "on" : "off");
}

void CalSpaHotTub::setDesiredEco(bool on) {
    int v = on ? 1 : 0;
    if (v == desiredEco) return;
    desiredEco = v;
    if (desiredEcoCb) desiredEcoCb(on);
}

void CalSpaHotTub::seedDesiredEco(int v) {
    if (v == 0 || v == 1) desiredEco = v;
}

// Called whenever the observed eco state changes. A change we did not cause,
// outside the post-boot window, was made at the panel: adopt it.
void CalSpaHotTub::ecoObserved() {
    unsigned long now = millis();
    if (task != Task::None) return;
    if (now - busRestoredMs < BOOT_GRACE_MS) return;
    if (now - lastEcoTaskEnd < 15000) return;
    if (desiredEco >= 0 && (desiredEco == 1) != eco) {
        Serial.printf("Panel change: owned eco %d -> %d\n", desiredEco, eco);
        setDesiredEco(eco);
    }
}

bool CalSpaHotTub::requestRevealSetTemp() {
    if (!busOk || task != Task::None) return false;
    task = Task::Reveal;
    attempts = 0;
    taskStart = millis();
    setStep(Step::Start);
    Serial.println("Task: reveal set temperature");
    return true;
}

void CalSpaHotTub::setStep(Step s) {
    step = s;
    stepStart = millis();
}

void CalSpaHotTub::finishTask(bool ok, const String &msg) {
    Serial.printf("Task finished (%s): %s\n", ok ? "ok" : "FAILED", msg.c_str());
    if (task == Task::SetTemp && !ok) {
        // Keep trying to reach the owned set point
        enforcePending = true;
        enforceAfterMs = millis() + ENFORCE_RETRY_MS;
    } else if (task == Task::SetTemp && ok && target != desiredSetTemp) {
        enforcePending = true; // desired changed while we were working
        enforceAfterMs = millis();
    }
    if (task == Task::Eco) {
        lastEcoTaskEnd = millis();
        if (!ok) {
            ecoEnforcePending = true;
            enforceAfterMs = millis() + ENFORCE_RETRY_MS;
        } else if (desiredEco >= 0 && (desiredEco == 1) != ecoTarget) {
            ecoEnforcePending = true;
            enforceAfterMs = millis();
        }
    }
    enforcing = false;
    if (actionCb) actionCb(msg);
    task = Task::None;
    step = Step::Start;
}

void CalSpaHotTub::runTask() {
    if (task == Task::None) return;
    unsigned long now = millis();
    unsigned long inStep = now - stepStart;

    if (!pressQueueEmpty()) return; // let queued presses complete first

    if (now - taskStart > 180000UL) {
        finishTask(false, "task timed out");
        return;
    }

    bool sm = isSetModeActive();

    // ---------------- Economy mode toggle ----------------
    if (task == Task::Eco) {
        String name = String("eco ") + (ecoTarget ? "on" : "off");
        switch (step) {
        case Step::Start:
            if (sm) {
                // Wait for any set mode to time out first
                if (inStep > 30000) { finishTask(false, name + ": failed (display stuck flashing)"); }
                return;
            }
            attempts++;
            // Mode change = Temp followed by Light
            enqueuePress(Button::Temp, 200, 400);
            enqueuePress(Button::Light, 200, 300);
            setStep(Step::EcoWait);
            return;
        case Step::EcoWait:
            if (ecoTarget && everSawEco && now - lastEcoSeenMs < 2000 && lastEcoSeenMs > stepStart) {
                finishTask(true, name + ": ok");
                return;
            }
            if (!ecoTarget && inStep > ECO_WINDOW_MS + 2000 &&
                (!everSawEco || now - lastEcoSeenMs > ECO_WINDOW_MS)) {
                finishTask(true, name + ": ok");
                return;
            }
            if (inStep > ECO_WINDOW_MS + 6000) {
                if (attempts < 2) {
                    setStep(Step::Start);
                } else {
                    finishTask(false, name + ": failed (no change on display)");
                }
            }
            return;
        default:
            setStep(Step::Start);
            return;
        }
    }

    // ---------------- Set point (Reveal / SetTemp) ----------------
    String name = task == Task::Reveal ? String("reveal") : "set_temp " + String(target);
    switch (step) {
    case Step::Start:
        if (sm && setModeValue > 0) {
            setStep(Step::Adjust);
            return;
        }
        attempts++;
        if (attempts > 3) {
            finishTask(false, name + ": failed (tub did not respond to temp button)");
            return;
        }
        setModeValue = -1;
        enqueuePress(Button::Temp);
        setStep(Step::WaitSetMode);
        return;

    case Step::WaitSetMode:
        if (sm && setModeValue > 0) {
            setStep(Step::Adjust);
        } else if (inStep > 4000) {
            setStep(Step::Start);
        }
        return;

    case Step::Adjust: {
        if (!sm) { setStep(Step::Start); return; }
        int v = setModeValue;
        if (task == Task::Reveal) {
            target = v;
            taskSucceeded = true;
            setStep(Step::WaitExit);
            return;
        }
        if (v == target) {
            taskSucceeded = true;
            setStep(Step::WaitExit);
            return;
        }
        if (++presses > 60) {
            finishTask(false, name + ": failed (too many presses)");
            return;
        }
        valueBeforePress = v;
        enqueuePress(Button::Temp);
        setStep(Step::WaitUpdate);
        return;
    }

    case Step::WaitUpdate: {
        int v = setModeValue;
        if (v != valueBeforePress && v > 0 && setModeValueMs > stepStart) {
            noChange = 0;
            if (abs(v - target) < abs(valueBeforePress - target)) {
                setStep(Step::Adjust); // moving the right way
            } else {
                // Moving away from the target: let set mode time out so the
                // tub reverses direction, then start again.
                flips++;
                Serial.printf("Set point moving the wrong way (%d -> %d), waiting for direction change\n",
                              valueBeforePress, v);
                if (flips > 4) {
                    finishTask(false, name + ": failed (could not change direction)");
                    return;
                }
                taskSucceeded = false;
                setStep(Step::WaitExit);
            }
        } else if (inStep > 2500) {
            if (!sm) { setStep(Step::Start); return; }
            // Press didn't change the value (limit reached, or press missed)
            if (++noChange >= 3) {
                flips++;
                noChange = 0;
                taskSucceeded = false;
                setStep(Step::WaitExit);
            } else {
                setStep(Step::Adjust);
            }
        }
        return;
    }

    case Step::WaitExit:
        if (sm) {
            if (inStep > 30000) finishTask(false, name + ": failed (display stuck flashing)");
            return;
        }
        // Give the display a moment after leaving set mode
        if (inStep < 1000) return;
        if (taskSucceeded) {
            taskSucceeded = false;
            commitSetTemp(target);
            finishTask(true, name + ": ok (" + String(target) + ")");
        } else {
            attempts = 0;
            setStep(Step::Start);
        }
        return;

    default:
        setStep(Step::Start);
        return;
    }
}
