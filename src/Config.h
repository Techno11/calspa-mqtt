#pragma once

#include <Arduino.h>

// ---------------------------------------------------------------------------
// Pin assignments (single source of truth; do not redefine elsewhere)
// ---------------------------------------------------------------------------
// Display bus from the tub controller (inputs)
#define PIN_CLOCK 15
#define PIN_DATA 5

// Button outputs. Each drives a switch that shorts the tub's +5V to the
// corresponding topside button line. Active HIGH (HIGH = button pressed).
#define PIN_BTN_TEMP 32
#define PIN_BTN_JETS 33
#define PIN_BTN_OPTION 23
#define PIN_BTN_LIGHT 26

namespace Config {
    extern const char* WIFI_SSID;
    extern const char* WIFI_PASSWORD;
    extern const char* HOSTNAME;

    extern const char* MQTT_HOST;
    extern const uint16_t MQTT_PORT;
    extern const char* MQTT_USERNAME;
    extern const char* MQTT_PASSWORD;
    extern const char* MQTT_CLIENT_ID;

    // Base topic for all state/command topics
    extern const char* BASE_TOPIC;
    // Object id used for Home Assistant discovery topics / unique ids
    extern const char* DEVICE_ID;

    // Supported set-point range (°F)
    extern const int MIN_SET_TEMP;
    extern const int MAX_SET_TEMP;
}
