#pragma once

#include <Arduino.h>
#include <PicoMQTT.h>
#include <functional>

// MQTT + Home Assistant discovery for the hot tub.
//
// Topics (relative to Config::BASE_TOPIC):
//   available            online/offline (LWT, retained)
//   current_temperature  water temperature °F (retained)
//   temperature          set point °F (retained)
//   mode                 eco | performance (retained)
//   heat, ozone          ON/OFF (retained)
//   display              raw 3-character display contents
//   bus                  ON/OFF - display data being received
//   last_action          result of the last command
//   temperature/set      <- set point command
//   mode/set             <- eco | performance
//   <button>/press       <- jets | light | temp | option (any payload)
//   refresh/press        <- re-read the set point from the tub
class HotTubMqtt {
  public:
    typedef std::function<void(const String &)> Handler;

    explicit HotTubMqtt(PicoMQTT::Client &client);

    void begin(const String &mac);
    void loop();
    bool connected() { return client.connected(); }

    // Handlers for incoming commands
    void onTemperatureCommand(Handler h) { tempHandler = h; }
    void onModeCommand(Handler h) { modeHandler = h; }
    void onButton(const char *id, Handler h);
    // Called after every (re)connect, so current state can be republished
    void onConnected(std::function<void()> cb) { connectedCb = cb; }

    // State publishing (no-ops while disconnected; resent on reconnect)
    void publishState(const char *subtopic, const String &payload, bool retain = true);
    void publishDiscovery();

  private:
    PicoMQTT::Client &client;
    String mac;
    String devId;
    String base;
    Handler tempHandler;
    Handler modeHandler;
    std::function<void()> connectedCb;
    struct ButtonHandler { String id; Handler h; };
    ButtonHandler buttons[6];
    int buttonCount = 0;
    bool wasConnected = false;
    bool discoveryPending = false;

    String topic(const char *sub) const { return base + "/" + sub; }
    String deviceJson() const;
    String availabilityJson() const;
    void publishConfig(const char *component, const char *object, const String &body);
};
