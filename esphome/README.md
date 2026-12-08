# ESPHome version

This is an ESPHome port of the PlatformIO firmware in `../src`. The display bus
decoder and the closed-loop button logic are the same code, moved into an
ESPHome external component (`components/calspa`). ESPHome handles WiFi, OTA,
logging and Home Assistant, which replaces MQTT discovery.

## Setup

```sh
pip install esphome
cd esphome
cp secrets.yaml.example secrets.yaml   # fill in WiFi, API key, OTA password
esphome run calspa-hottub.yaml
```

## Entities

| Entity | Notes |
|---|---|
| Climate (`Hot Tub`) | Heat only, 80–104 °F. Target = the owned set point; current = water temperature; action = heating while the heater indicator is on |
| `Mode` select | Performance / Eco, reflects what the display shows |
| `Water Temperature`, `Set Temperature`, `Owned Set Temperature` sensors | Set Temperature is what the tub last showed; Owned is what this controller keeps the tub at |
| `Heater`, `Ozone`, `Display Link` binary sensors | |
| `Display`, `Last Action`, `Owned Mode` text sensors | |
| `Jets`, `Light`, `Temp Button`, `Option Button`, `Refresh Set Temperature` buttons | Jets presses are limited to one per `jets_min_interval` (default 3 s) |

Every entity is optional: leave a key out of the YAML to drop it.

## Behaviour

Same as the PlatformIO firmware:

- The owned set point and eco mode are saved to flash and restored to the tub
  25 s after the display bus comes back (ESP boot or tub power loss).
- A change made at the tub's panel is adopted as the new owned value.
- Set point changes press Temp, watch the flashing display, and reverse
  direction when the tub counts the wrong way.

ESPHome writes saved values to flash at most once a minute by default
(`preferences: flash_write_interval`). A change made less than a minute before a
power cut can be lost.

## Configuration

```yaml
calspa:
  clock_pin: GPIO15
  data_pin: GPIO5
  temp_button_pin: GPIO32     # outputs: HIGH = button pressed
  jets_button_pin: GPIO33
  light_button_pin: GPIO26
  option_button_pin: GPIO23
  min_temperature: 80         # °F, optional
  max_temperature: 104        # °F, optional
  jets_min_interval: 3s       # optional
```

The button pins accept the usual ESP32 pin options (`drive_strength`, `inverted`, ...).

## Migrating from the MQTT firmware

- The first flash can go over USB, or over the old firmware's ArduinoOTA with
  `espota.py` and the `firmware.bin` from `.esphome/build/`. After that, use
  `esphome run` / `esphome upload`.
- Home Assistant gets new entities from the ESPHome integration. Delete the old
  MQTT "Hot Tub" device and its retained `homeassistant/.../calspa_hot_tub/...`
  discovery topics, then point automations and dashboards at the new entities.
