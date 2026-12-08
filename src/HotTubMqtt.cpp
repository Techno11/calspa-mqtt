#include "HotTubMqtt.h"
#include "Config.h"

static const char *SW_VERSION = "2.0.0";

HotTubMqtt::HotTubMqtt(PicoMQTT::Client &c) : client(c) {}

void HotTubMqtt::onButton(const char *id, Handler h) {
    if (buttonCount < 6) buttons[buttonCount++] = {String(id), h};
}

void HotTubMqtt::begin(const String &macAddr) {
    mac = macAddr;
    devId = Config::DEVICE_ID;
    base = Config::BASE_TOPIC;

    client.host = Config::MQTT_HOST;
    client.port = Config::MQTT_PORT;
    client.client_id = Config::MQTT_CLIENT_ID;
    client.username = Config::MQTT_USERNAME;
    client.password = Config::MQTT_PASSWORD;
    client.will.topic = topic("available");
    client.will.payload = "offline";
    client.will.qos = 1;
    client.will.retain = true;
    client.reconnect_interval_millis = 5000;

    // Subscriptions are remembered by PicoMQTT and re-sent on every reconnect
    client.subscribe(topic("temperature/set"), [this](const char *, const char *payload) {
        Serial.printf("MQTT temperature/set: %s\n", payload);
        if (tempHandler) tempHandler(String(payload));
    });
    client.subscribe(topic("mode/set"), [this](const char *, const char *payload) {
        Serial.printf("MQTT mode/set: %s\n", payload);
        if (modeHandler) modeHandler(String(payload));
    });
    for (int i = 0; i < buttonCount; i++) {
        String id = buttons[i].id;
        Handler h = buttons[i].h;
        client.subscribe(topic((id + "/press").c_str()), [id, h](const char *, const char *payload) {
            Serial.printf("MQTT %s/press: %s\n", id.c_str(), payload);
            if (h) h(String(payload));
        });
    }
    // Republish discovery whenever Home Assistant restarts
    client.subscribe("homeassistant/status", [this](const char *, const char *payload) {
        if (strcmp(payload, "online") == 0) discoveryPending = true;
    });

    client.connected_callback = [this]() {
        Serial.println("MQTT connected");
    };
    client.disconnected_callback = []() { Serial.println("MQTT disconnected"); };
    client.connection_failure_callback = []() { Serial.println("MQTT connection failed, will retry"); };

    client.begin();
}

void HotTubMqtt::loop() {
    client.loop();
    bool c = client.connected();
    if (c && !wasConnected) {
        // Fresh connection: announce availability, discovery and state
        client.publish(topic("available"), "online", 1, true);
        publishDiscovery();
        if (connectedCb) connectedCb();
    }
    wasConnected = c;
    if (c && discoveryPending) {
        discoveryPending = false;
        publishDiscovery();
        if (connectedCb) connectedCb();
    }
}

void HotTubMqtt::publishState(const char *sub, const String &payload, bool retain) {
    if (!client.connected()) return;
    client.publish(topic(sub), payload, 0, retain);
}

String HotTubMqtt::deviceJson() const {
    String s = "{";
    s += "\"identifiers\":[\"" + devId + "\"],";
    s += "\"connections\":[[\"mac\",\"" + mac + "\"]],";
    s += "\"name\":\"Hot Tub\",";
    s += "\"manufacturer\":\"SPZ Software\",";
    s += "\"model\":\"ESP32 CalSpa Controller\",";
    s += "\"sw_version\":\"" + String(SW_VERSION) + "\"";
    s += "}";
    return s;
}

String HotTubMqtt::availabilityJson() const {
    return "\"availability_topic\":\"" + base + "/available\"";
}

void HotTubMqtt::publishConfig(const char *component, const char *object, const String &body) {
    String t = String("homeassistant/") + component + "/" + devId + "/" + object + "/config";
    String payload = "{" + body + ",\"unique_id\":\"" + devId + "_" + object + "\"," +
                     availabilityJson() + ",\"device\":" + deviceJson() + "}";
    bool ok = client.publish(t, payload, 0, true);
    Serial.printf("Discovery %s/%s (%d bytes): %s\n", component, object, payload.length(), ok ? "ok" : "FAILED");
}

void HotTubMqtt::publishDiscovery() {
    // Clean up the retained configs published by the previous firmware
    client.publish("homeassistant/water_heater/basement/hot_tub_water_heater/config", "", 0, true);
    const char *oldButtons[] = {"jets", "light", "temperature", "option"};
    for (const char *b : oldButtons) {
        client.publish(String("homeassistant/button/basement/hot_tub_button_") + b + "/config", "", 0, true);
    }

    // Water heater: current temp, set point and eco/performance mode
    publishConfig("water_heater", "heater",
                  "\"name\":null,"
                  "\"icon\":\"mdi:hot-tub\","
                  "\"modes\":[\"eco\",\"performance\"],"
                  "\"mode_state_topic\":\"" + base + "/mode\","
                  "\"mode_command_topic\":\"" + base + "/mode/set\","
                  "\"temperature_state_topic\":\"" + base + "/temperature\","
                  "\"temperature_command_topic\":\"" + base + "/temperature/set\","
                  "\"current_temperature_topic\":\"" + base + "/current_temperature\","
                  "\"temperature_unit\":\"F\","
                  "\"precision\":1.0,"
                  "\"min_temp\":" + String(Config::MIN_SET_TEMP) + ","
                  "\"max_temp\":" + String(Config::MAX_SET_TEMP) + ","
                  "\"optimistic\":false");

    publishConfig("sensor", "current_temperature",
                  "\"name\":\"Water Temperature\","
                  "\"state_topic\":\"" + base + "/current_temperature\","
                  "\"device_class\":\"temperature\","
                  "\"state_class\":\"measurement\","
                  "\"unit_of_measurement\":\"°F\"");

    publishConfig("sensor", "set_temperature",
                  "\"name\":\"Set Temperature\","
                  "\"state_topic\":\"" + base + "/temperature\","
                  "\"device_class\":\"temperature\","
                  "\"unit_of_measurement\":\"°F\"");

    publishConfig("sensor", "desired_temperature",
                  "\"name\":\"Owned Set Temperature\","
                  "\"icon\":\"mdi:thermometer-check\","
                  "\"state_topic\":\"" + base + "/desired_temperature\","
                  "\"device_class\":\"temperature\","
                  "\"unit_of_measurement\":\"°F\"");

    publishConfig("sensor", "desired_mode",
                  "\"name\":\"Owned Mode\","
                  "\"icon\":\"mdi:leaf-circle-outline\","
                  "\"state_topic\":\"" + base + "/desired_mode\"");

    publishConfig("binary_sensor", "heat",
                  "\"name\":\"Heater\","
                  "\"state_topic\":\"" + base + "/heat\","
                  "\"device_class\":\"heat\"");

    publishConfig("binary_sensor", "ozone",
                  "\"name\":\"Ozone\","
                  "\"icon\":\"mdi:molecule\","
                  "\"state_topic\":\"" + base + "/ozone\"");

    publishConfig("switch", "economy",
                  "\"name\":\"Economy Mode\","
                  "\"icon\":\"mdi:leaf\","
                  "\"state_topic\":\"" + base + "/mode\","
                  "\"state_on\":\"eco\",\"state_off\":\"performance\","
                  "\"command_topic\":\"" + base + "/mode/set\","
                  "\"payload_on\":\"eco\",\"payload_off\":\"performance\"");

    publishConfig("sensor", "display",
                  "\"name\":\"Display\","
                  "\"icon\":\"mdi:numeric\","
                  "\"entity_category\":\"diagnostic\","
                  "\"state_topic\":\"" + base + "/display\"");

    publishConfig("binary_sensor", "bus",
                  "\"name\":\"Display Link\","
                  "\"entity_category\":\"diagnostic\","
                  "\"device_class\":\"connectivity\","
                  "\"state_topic\":\"" + base + "/bus\"");

    publishConfig("sensor", "last_action",
                  "\"name\":\"Last Action\","
                  "\"icon\":\"mdi:script-text-outline\","
                  "\"entity_category\":\"diagnostic\","
                  "\"state_topic\":\"" + base + "/last_action\"");

    struct B { const char *id; const char *name; const char *icon; bool diag; };
    const B btns[] = {
        {"jets", "Jets", "mdi:turbine", false},
        {"light", "Light", "mdi:lightbulb", false},
        {"temp", "Temp Button", "mdi:thermometer", true},
        {"option", "Option Button", "mdi:dots-horizontal", true},
        {"refresh", "Refresh Set Temperature", "mdi:refresh", true},
    };
    for (const B &b : btns) {
        String body = String("\"name\":\"") + b.name + "\","
                      "\"icon\":\"" + b.icon + "\","
                      "\"command_topic\":\"" + base + "/" + b.id + "/press\","
                      "\"payload_press\":\"PRESS\"";
        if (b.diag) body += ",\"entity_category\":\"config\"";
        publishConfig("button", b.id, body);
    }
}
