#include <Arduino.h>
#include <WiFi.h>
#include <ArduinoOTA.h>
#include <Preferences.h>
#include <PicoMQTT.h>
#include "Config.h"
#include "HotTubMqtt.h"
#include "CalSpaHotTub.h"

/***************** Globals *****************/
// host etc. are set in HotTubMqtt::begin(); 3 s socket timeout keeps loop() responsive
PicoMQTT::Client mqttClient(nullptr, 1883, nullptr, nullptr, nullptr, 5000, 60000, 3000);
HotTubMqtt mqtt(mqttClient);
CalSpaHotTub hotTub;
Preferences prefs;

static void publishAll() {
    if (hotTub.getCurrentTemp() > 0) mqtt.publishState("current_temperature", String(hotTub.getCurrentTemp()));
    if (hotTub.getSetTemp() > 0) mqtt.publishState("temperature", String(hotTub.getSetTemp()));
    if (hotTub.getDesiredSetTemp() > 0) mqtt.publishState("desired_temperature", String(hotTub.getDesiredSetTemp()));
    if (hotTub.getDesiredEco() >= 0) mqtt.publishState("desired_mode", hotTub.getDesiredEco() ? "eco" : "performance");
    if (hotTub.isEcoKnown()) mqtt.publishState("mode", hotTub.isEco() ? "eco" : "performance");
    if (hotTub.areIndicatorsKnown()) {
        mqtt.publishState("heat", hotTub.isHeatOn() ? "ON" : "OFF");
        mqtt.publishState("ozone", hotTub.isOzoneOn() ? "ON" : "OFF");
    }
    mqtt.publishState("bus", hotTub.isBusOk() ? "ON" : "OFF");
    mqtt.publishState("display", hotTub.getDisplay(), false);
}

// Serial console for local debugging (115200 baud):
//   status | press <jets|light|temp|option> [ms] | set <temp> | eco <on|off> | reveal
static void handleSerial() {
    static String line;
    while (Serial.available()) {
        char c = Serial.read();
        if (c != '\n' && c != '\r') { line += c; continue; }
        line.trim();
        if (line.length() == 0) continue;
        String cmd = line;
        line = "";
        if (cmd == "status") {
            Serial.printf("STATUS bus=%d display='%s' raw=%08x frames=%u cur=%d set=%d owned=%d eco=%s heat=%d ozone=%d setmode=%d busy=%d mqtt=%d wifi=%d rssi=%d\n",
                          hotTub.isBusOk(), hotTub.getDisplay().c_str(), hotTub.getRawFrame(), hotTub.getFrameCount(),
                          hotTub.getCurrentTemp(), hotTub.getSetTemp(), hotTub.getDesiredSetTemp(),
                          hotTub.isEcoKnown() ? (hotTub.isEco() ? "on" : "off") : "?",
                          hotTub.isHeatOn(), hotTub.isOzoneOn(), hotTub.isSetModeActive(), hotTub.isBusy(),
                          mqtt.connected(), WiFi.status() == WL_CONNECTED, WiFi.RSSI());
        } else if (cmd.startsWith("press ")) {
            String b = cmd.substring(6);
            int hold = 200;
            int sp = b.indexOf(' ');
            if (sp > 0) { hold = b.substring(sp + 1).toInt(); b = b.substring(0, sp); }
            CalSpaHotTub::Button btn = CalSpaHotTub::Button::Temp;
            if (b == "jets") btn = CalSpaHotTub::Button::Jets;
            else if (b == "light") btn = CalSpaHotTub::Button::Light;
            else if (b == "option") btn = CalSpaHotTub::Button::Option;
            else if (b != "temp") { Serial.println("unknown button"); continue; }
            Serial.printf("press %s: %s\n", b.c_str(), hotTub.pressButton(btn, hold) ? "queued" : "rejected");
        } else if (cmd.startsWith("set ")) {
            hotTub.requestSetTemp(cmd.substring(4).toInt());
        } else if (cmd == "eco on" || cmd == "eco off") {
            hotTub.requestEco(cmd == "eco on");
        } else if (cmd == "reveal") {
            hotTub.requestRevealSetTemp();
        } else {
            Serial.println("commands: status | press <jets|light|temp|option> | set <temp> | eco <on|off> | reveal");
        }
    }
}

static void registerTubCallbacks() {
    hotTub.onCurrentTempChange([](int t) { mqtt.publishState("current_temperature", String(t)); });
    hotTub.onSetTempChange([](int t) {
        mqtt.publishState("temperature", String(t));
        if (prefs.getInt("set_temp", -1) != t) prefs.putInt("set_temp", t);
    });
    hotTub.onDesiredSetTempChange([](int t) {
        Serial.printf("Owned set point: %d\n", t);
        prefs.putInt("desired_temp", t);
        mqtt.publishState("desired_temperature", String(t));
    });
    hotTub.onDesiredEcoChange([](bool on) {
        Serial.printf("Owned eco mode: %s\n", on ? "eco" : "performance");
        prefs.putInt("desired_eco", on ? 1 : 0);
        mqtt.publishState("desired_mode", on ? "eco" : "performance");
    });
    hotTub.onEcoChange([](bool eco) { mqtt.publishState("mode", eco ? "eco" : "performance"); });
    hotTub.onHeatChange([](bool on) { mqtt.publishState("heat", on ? "ON" : "OFF"); });
    hotTub.onOzoneChange([](bool on) { mqtt.publishState("ozone", on ? "ON" : "OFF"); });
    hotTub.onBusChange([](bool ok) {
        Serial.printf("Display bus: %s\n", ok ? "OK" : "LOST");
        mqtt.publishState("bus", ok ? "ON" : "OFF");
    });
    hotTub.onDisplayChange([](const String &text) {
        Serial.printf("Display: '%s' raw=%08x\n", text.c_str(), hotTub.getRawFrame());
        // The display flashes during set mode; rate-limit the diagnostic topic
        static unsigned long last = 0;
        if (millis() - last >= 250) {
            last = millis();
            mqtt.publishState("display", text, false);
        }
    });
    hotTub.onActionResult([](const String &msg) { mqtt.publishState("last_action", msg); });
}

static void registerMqttHandlers() {
    mqtt.onTemperatureCommand([](const String &payload) {
        float t = payload.toFloat();
        int target = (int)lroundf(t);
        if (!hotTub.requestSetTemp(target)) {
            // Re-publish the real set point so HA doesn't show the rejected value
            if (hotTub.getSetTemp() > 0) mqtt.publishState("temperature", String(hotTub.getSetTemp()));
        }
    });
    mqtt.onModeCommand([](const String &payload) {
        String p = payload;
        p.trim();
        p.toLowerCase();
        if (p == "eco" || p == "on") hotTub.requestEco(true);
        else if (p == "performance" || p == "off" || p == "standard") hotTub.requestEco(false);
        else Serial.printf("Unknown mode '%s'\n", payload.c_str());
    });
    mqtt.onButton("jets", [](const String &) { hotTub.pressButton(CalSpaHotTub::Button::Jets); });
    mqtt.onButton("light", [](const String &) { hotTub.pressButton(CalSpaHotTub::Button::Light); });
    mqtt.onButton("temp", [](const String &) { hotTub.pressButton(CalSpaHotTub::Button::Temp); });
    mqtt.onButton("option", [](const String &) { hotTub.pressButton(CalSpaHotTub::Button::Option); });
    mqtt.onButton("refresh", [](const String &) { hotTub.requestRevealSetTemp(); });
    mqtt.onConnected(publishAll);
}

void setup() {
    Serial.begin(115200);
    Serial.println();
    Serial.println("CalSpa hot tub controller starting");

    // Tub I/O first so button outputs are driven LOW as early as possible
    hotTub.begin();

    prefs.begin("hottub", false);
    hotTub.seedSetTemp(prefs.getInt("set_temp", -1));
    // The owned set point; falls back to the last observed one
    hotTub.seedDesiredSetTemp(prefs.getInt("desired_temp", prefs.getInt("set_temp", -1)));
    hotTub.seedDesiredEco(prefs.getInt("desired_eco", -1));

    WiFi.setHostname(Config::HOSTNAME);
    WiFi.mode(WIFI_STA);
    WiFi.setAutoReconnect(true);
    WiFi.setSleep(false);
    WiFi.begin(Config::WIFI_SSID, Config::WIFI_PASSWORD);

    ArduinoOTA.setHostname(Config::HOSTNAME);
    ArduinoOTA.begin();

    registerTubCallbacks();
    registerMqttHandlers();
    mqtt.begin(WiFi.macAddress());
}

void loop() {
    static bool wifiWasUp = false;
    bool wifiUp = WiFi.status() == WL_CONNECTED;
    if (wifiUp != wifiWasUp) {
        wifiWasUp = wifiUp;
        if (wifiUp) Serial.printf("WiFi connected, IP %s\n", WiFi.localIP().toString().c_str());
        else Serial.println("WiFi disconnected");
    }

    hotTub.loop();

    if (wifiUp) {
        mqtt.loop();
        ArduinoOTA.handle();
    }
    handleSerial();
}
