# Philips Skylight for ESPHome

Control a Philips Skylight daylight lamp from Home Assistant with an ESP32. The ESP32 pairs with the lamp as an
extra remote over Bluetooth Mesh, so the wall panel keeps working as before.

Not affiliated with or endorsed by Philips or Signify. Use at your own risk.

## What you get

| Entity | What it does |
| --- | --- |
| Light "Skylight" | On/off, with the six presets (Refresh, Energize, Focus, Relax, Rest, Auto rhythm) as effects |
| Binary sensor "Power" | Off when the lamp has no power (switched off at the light switch or breaker) |
| Event "Wall panel" | Fires for every press on the wall panel, for automations |
| Brighter / Dimmer buttons | One 20% step, like the wall panel |
| Pair button (config) | 53 pairing messages over about 26 seconds |

The light shows the lamp's real state, not a guess: the ESP32 asks the lamp after every command or wall-panel
press and once a minute, and the lamp answers. When it does not answer three times in a row, Power goes off and the
light shows as off. A power cut is noticed within about a minute.

## Limitations

- **Commands reach every Skylight in range.** By default on/off, dimming and presets are sent to all lamps, so a
  neighbour's Skylight within Bluetooth range can react too (at least to on/off). Set `lamp_address` to send only to
  your own lamp (see Configuration).
- **One lamp per ESP32.** For several lamps, use one ESP32 per lamp, each with its own `source_address` and
  `lamp_address`. Without `lamp_address`, one ESP32 switches all lamps in range together, but its light, power
  sensor and status follow only the first lamp that answers. Controlling several lamps separately from one ESP32
  is not supported (a second `skylight_mesh` on the same ESP32 does not work); open an issue if you need it.
- **Two remotes per lamp.** The lamp accepts two remotes in total: the wall panel and this ESP32. Pairing a third
  pushes one of them out.
- **Brightness goes in steps**, so there is no slider.
- **The lamp does not report its preset.** Home Assistant shows the last preset chosen from Home Assistant or the
  wall panel, and clears it when the light is switched off, even though the lamp itself resumes its preset when
  switched on again. Choosing the preset that is already shown sends nothing; pick another one and back to resend it.

A ready-made dashboard card (light, preset buttons, Brighter/Dimmer) is in
[`dashboard-card.yaml`](dashboard-card.yaml): edit a dashboard, add a card, choose Manual and paste it.

## Requirements

- An ESP32 with Bluetooth (tested on an ESP32-WROOM-32 dev board) within Bluetooth range of the lamp
- ESPHome 2026.11 or newer, ESP-IDF framework
- `esp32_ble_tracker` with the passive scan settings below: it scans almost continuously, so the ESP32 hears the
  short mesh messages from the lamp and the wall panel
- No other component on the same ESP32 that uses Bluetooth for something else (`esp32_ble_beacon`,
  `esp32_ble_server`, `esp32_improv`, `bluetooth_proxy`)

## Install

Add the component to your own ESPHome config without cloning this repo:

```yaml
external_components:
  - source: github://Renzzauw/esphome-philips-skylight
    components: [skylight_mesh]

esp32_ble:

esp32_ble_tracker:
  scan_parameters:
    active: false
    interval: 320ms
    window: 300ms

skylight_mesh:
  id: skylight
  source_address: 0x1001  # any unused address from 0x0001 to 0x7FFF

light:
  - platform: skylight_mesh
    name: None
```

Add the power sensor, wall-panel event and buttons as in [`skylight.example.yaml`](skylight.example.yaml), a
complete example.

Or clone the repo and use the example directly:

1. Install ESPHome (`pip install esphome`, or `uv tool install esphome`).
2. Copy `skylight.example.yaml` to `skylight.yaml` and choose your own `source_address`. Copy
   `secrets.yaml.example` to `secrets.yaml` and fill in your Wi-Fi and an API key (`openssl rand -base64 32`).
   OTA updates use the same key. Both copies are git-ignored.
3. Connect the ESP32 over USB and run `esphome run skylight.yaml`. Hold BOOT if it does not connect.
4. In Home Assistant, the ESPHome integration discovers "Skylight". Enter the API key.

## Configuration

```yaml
skylight_mesh:
  id: skylight
  source_address: 0x1001    # required: this ESP32's mesh address, 0x0001-0x7FFF, unique per remote
  lamp_address: 0x1234      # optional, recommended: send commands only to this lamp (see below)
  poll_interval: 60s        # optional: how often to ask the lamp for its state (minimum 10s)
  initial_sequence: 1       # optional: lowest sequence number, only matters after erasing the flash
```

**`lamp_address`:** the lamp's own mesh address. The log shows it (`Lamp address 0x....`) once the lamp has
answered; it is the last two bytes of the lamp's Bluetooth MAC with the top bit cleared. Pairing is always sent to
all lamps.

**Wall-panel event types:** `power_toggle`, `brighter`, `dimmer`, `refresh`, `energize`, `focus`, `relax`, `rest`,
`auto_rhythm`. Example automation in Home Assistant:

```yaml
triggers:
  - trigger: state
    entity_id: event.skylight_wall_panel
    attribute: event_type
    to: relax
actions:
  - action: light.turn_on
    target:
      entity_id: light.living_room
    data:
      brightness_pct: 30
```

**Methods for lambdas** (`id(skylight).…`): `set_power(bool)`, `turn_on()`, `turn_off()`, `dim_up()`,
`dim_down()`, `preset(n)` with n = 1-6, `pair()`, `query_state()`.

## Pair with the lamp

On/off works right away. Dimming and presets only work once the ESP32's address is paired:

1. Cut power to the lamp for at least 15 seconds, then turn it back on.
2. Within 2 minutes, press the Pair button in Home Assistant.
3. The lamp blinks when pairing succeeded. The wall panel stays paired.

## Troubleshooting

**Lamp ignores everything, even On/Off.** The lamp rejects sequence numbers it has already seen from an address.
The ESP32 stores its counter in flash, but erasing the flash resets it. Set `initial_sequence` higher (for
example `0x010000`), or pick a new `source_address` and pair again.

**Presets stopped working.** Pair again.

## How it works

The Skylight and its wall panel share a fixed factory Bluetooth Mesh network (NetKey `11…11`, AppKey `00…00`,
IV index 0) and talk through a Telink vendor model (company ID `0x0211`). The component builds standard mesh
network PDUs with those keys and broadcasts them as non-connectable advertisements, just like the wall panel.
On every boot it checks its encryption against a real captured wall-panel message.

The ESP32 also listens: it decrypts the wall panel's messages and the lamp's answers with the same keys, and asks
the lamp for its state with a standard Generic OnOff Get.

## Thanks and inspiration

This project builds on what these people figured out first. Thank you!

- [jphelan82/ha-philips-skylight](https://github.com/jphelan82/ha-philips-skylight): Home Assistant add-on and
  integration with a custom Bluetooth proxy firmware, as a second remote. Also the source of the note that the
  lamp accepts at most two remotes.
- [ineedhungry/skylight-remote](https://github.com/ineedhungry/skylight-remote): provisions the lamp into its own
  mesh network; on/off only.
- [Saturn33/ha-philips-ble](https://github.com/Saturn33/ha-philips-ble): Home Assistant integration for Philips
  Bluetooth lights.

This project needs nothing but an ESP32 running ESPHome.

## Security note

The factory keys appear to be the same on every Skylight, so any Bluetooth Mesh device within range can control any
Skylight; this project does not create that weakness, but it does make it easy to use. By default its commands go
to every Skylight in range: set `lamp_address` so it only talks to your own lamp.

## Development

Run the encryption test on your computer (needs `libmbedtls-dev`):

```sh
g++ -std=c++17 -Wall -Wextra -Icomponents/skylight_mesh tests/test_crypto.cpp \
    components/skylight_mesh/mesh_crypto.cpp -lmbedcrypto -o test_crypto && ./test_crypto
```

## License

[MIT](LICENSE)
