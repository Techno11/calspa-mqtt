#pragma once

#include <Arduino.h>
#include <functional>
#include "Config.h"

// Driver for a CalSpa topside display bus + button outputs.
//
// The controller clocks a frame of ~24 bits roughly every 16 ms (about 300 us
// per bit).  The first 21 bits are three 7-segment digits (segments a..g, MSB
// first).  Bit 4 (segment e of the first digit) is the heater indicator and
// bit 5 (segment f of the first digit) is the ozone indicator.
//
// Frames are captured by an interrupt on the clock line and only accepted
// after the same pattern was seen on several consecutive frames, which filters
// out frames corrupted by stray clock edges.
//
// All button actions are non-blocking and closed-loop: the driver watches the
// display to confirm that each press had the expected effect.
class CalSpaHotTub {
  public:
    enum class Button : uint8_t { Temp, Jets, Light, Option };

    CalSpaHotTub();

    void begin();
    void loop();

    // ---- Callbacks (fired from loop()) ----
    void onCurrentTempChange(std::function<void(int)> cb) { currentTempCb = cb; }
    void onSetTempChange(std::function<void(int)> cb) { setTempCb = cb; }
    void onEcoChange(std::function<void(bool)> cb) { ecoCb = cb; }
    void onHeatChange(std::function<void(bool)> cb) { heatCb = cb; }
    void onOzoneChange(std::function<void(bool)> cb) { ozoneCb = cb; }
    void onDisplayChange(std::function<void(const String &)> cb) { displayCb = cb; }
    void onBusChange(std::function<void(bool)> cb) { busCb = cb; }
    // Human readable result of an action ("set_temp 102: ok", ...)
    void onActionResult(std::function<void(const String &)> cb) { actionCb = cb; }

    // ---- State ----
    int getCurrentTemp() const { return currentTemp; }   // -1 = unknown
    int getSetTemp() const { return setTemp; }           // -1 = unknown
    bool isEcoKnown() const { return ecoKnown; }
    bool isEco() const { return eco; }
    bool isHeatOn() const { return heatOn; }
    bool isOzoneOn() const { return ozoneOn; }
    bool areIndicatorsKnown() const { return indicatorsKnown && ozoneKnown; }
    bool isBusOk() const { return busOk; }
    bool isSetModeActive() const;
    const String &getDisplay() const { return displayText; }
    uint32_t getRawFrame() const { return lastAcceptedFrame; }
    uint32_t getFrameCount() const { return acceptedFrames; }
    bool isBusy() const { return task != Task::None; }

    // Seed the set point (e.g. from flash) before it has been observed.
    void seedSetTemp(int t);
    // The set point this controller "owns": restored after tub resets.
    void seedDesiredSetTemp(int t);
    int getDesiredSetTemp() const { return desiredSetTemp; }
    void onDesiredSetTempChange(std::function<void(int)> cb) { desiredCb = cb; }
    // Owned eco mode: -1 unknown, 0 performance, 1 eco
    void seedDesiredEco(int v);
    int getDesiredEco() const { return desiredEco; }
    void onDesiredEcoChange(std::function<void(bool)> cb) { desiredEcoCb = cb; }

    // ---- Actions (return false if rejected) ----
    bool pressButton(Button b, uint16_t holdMs = 200);
    bool requestSetTemp(int target);
    bool requestEco(bool on);
    bool requestRevealSetTemp();

  private:
    // ---- Display decoding ----
    void pollFrames();
    void acceptFrame(uint32_t word);
    void updateTimers();
    static char decodeDigit(uint8_t segments);

    // ---- Button press queue ----
    struct Press { Button button; uint16_t holdMs; uint16_t gapMs; };
    static const int PRESS_QUEUE_LEN = 8;
    Press pressQueue[PRESS_QUEUE_LEN];
    int pressHead = 0, pressTail = 0;
    enum class PressState : uint8_t { Idle, Holding, Gap } pressState = PressState::Idle;
    uint8_t activePin = 0;
    uint16_t activeGap = 0;
    uint16_t activeHold = 0;
    unsigned long pressStateSince = 0;
    unsigned long lastTempPressMs = 0;
    bool enqueuePress(Button b, uint16_t holdMs = 200, uint16_t gapMs = 300);
    bool pressQueueEmpty() const { return pressHead == pressTail && pressState == PressState::Idle; }
    void servicePresses();
    static uint8_t pinFor(Button b);

    // ---- Tasks ----
    enum class Task : uint8_t { None, SetTemp, Eco, Reveal };
    enum class Step : uint8_t { Start, WaitSetMode, Adjust, WaitUpdate, WaitExit, EcoWait };
    Task task = Task::None;
    Step step = Step::Start;
    unsigned long taskStart = 0;
    unsigned long stepStart = 0;
    int target = 0;
    bool ecoTarget = false;
    int presses = 0;
    int flips = 0;
    int noChange = 0;
    int attempts = 0;
    int valueBeforePress = -1;
    bool taskSucceeded = false;
    void runTask();
    void finishTask(bool ok, const String &msg);
    void setStep(Step s);

    // ---- State ----
    int currentTemp = -1;
    int setTemp = -1;
    bool eco = false;
    bool ecoKnown = false;
    bool heatOn = false;
    bool ozoneOn = false;
    bool indicatorsKnown = false;
    bool ozoneKnown = false;
    bool busOk = false;
    String displayText;

    uint32_t lastSeq = 0;
    uint32_t candidateFrame = 0xFFFFFFFF;
    int candidateCount = 0;
    uint32_t lastAcceptedFrame = 0;
    uint32_t acceptedFrames = 0;
    unsigned long lastFrameMs = 0;
    unsigned long bootMs = 0;

    unsigned long lastBlankMs = 0;
    unsigned long lastEcoSeenMs = 0;
    bool everSawBlank = false;
    bool everSawEco = false;

    // Most recent number shown while the display was flashing (set mode)
    int setModeValue = -1;
    // Last number shown; promoted to setModeValue when a blank follows it
    int flashCandidate = -1;
    unsigned long flashCandidateMs = 0;
    unsigned long setModeValueMs = 0;
    bool wasSetMode = false;

    // Current temperature candidate (needs to be steady before committing)
    int tempCandidate = -1;
    unsigned long tempCandidateSince = 0;

    bool heatCandidate = false;
    unsigned long heatCandidateSince = 0;
    bool ozoneCandidate = false;
    unsigned long ozoneCandidateSince = 0;

    std::function<void(int)> currentTempCb;
    std::function<void(int)> setTempCb;
    std::function<void(bool)> ecoCb;
    std::function<void(bool)> heatCb;
    std::function<void(bool)> ozoneCb;
    std::function<void(const String &)> displayCb;
    std::function<void(bool)> busCb;
    std::function<void(const String &)> actionCb;

    void commitSetTemp(int t);
    void startSetTempTask(int t);
    void setDesired(int t);

    int desiredSetTemp = -1;
    bool enforcePending = false;
    bool enforcing = false;
    unsigned long enforceAfterMs = 0;
    unsigned long busRestoredMs = 0;
    bool everBusOk = false;
    unsigned long setModeSessionStart = 0;
    std::function<void(int)> desiredCb;
    void startEcoTask(bool on);
    void setDesiredEco(bool on);
    void ecoObserved();
    int desiredEco = -1;
    bool ecoEnforcePending = false;
    unsigned long lastEcoTaskEnd = 0;
    std::function<void(bool)> desiredEcoCb;
};
