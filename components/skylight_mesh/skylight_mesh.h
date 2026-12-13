#pragma once

#include <esp_gap_ble_api.h>

#include "esphome/components/esp32_ble/ble.h"
#include "esphome/components/esp32_ble/ble_scan_result.h"
#include "esphome/core/component.h"
#include "esphome/core/defines.h"
#include "esphome/core/preferences.h"
#include "mesh_crypto.h"

#ifdef USE_EVENT
#include "esphome/components/event/event.h"
#endif
#ifdef USE_BINARY_SENSOR
#include "esphome/components/binary_sensor/binary_sensor.h"
#endif

namespace esphome::skylight_mesh {

/// Preset names in wall-panel order (preset 1 = index 0).
static constexpr uint8_t PRESET_COUNT = 6;
extern const char *const PRESET_NAMES[PRESET_COUNT];

class SkylightLight;

/// Talks to a Philips Skylight over Bluetooth Mesh as an extra remote next to the wall panel.
///
/// Sends commands, listens to the wall panel, and asks the lamp for its on/off state
/// (the lamp answers truthfully; no answer three times in a row means it has no power).
class SkylightMesh final : public Component {
 public:
  void set_source_address(uint16_t address) { this->source_address_ = address; }
  void set_initial_sequence(uint32_t sequence) { this->initial_sequence_ = sequence; }
  void set_poll_interval(uint32_t ms) { this->poll_interval_ms_ = ms; }
  // Send commands only to this lamp instead of to every Skylight in range.
  void set_lamp_address(uint16_t address) {
    this->lamp_address_ = address;
    this->target_lamp_ = true;
  }
  void set_light(SkylightLight *light) { this->light_ = light; }
#ifdef USE_EVENT
  void set_panel_event(event::Event *event) { this->panel_event_ = event; }
#endif
#ifdef USE_BINARY_SENSOR
  void set_power_sensor(binary_sensor::BinarySensor *sensor) { this->power_sensor_ = sensor; }
#endif

  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override;
  void gap_event_handler(esp_gap_ble_cb_event_t event, esp_ble_gap_cb_param_t *param);
  void gap_scan_event_handler(const esp32_ble::BLEScanResult &result);

  /// Switch the lamp on or off (standard Generic OnOff; works without pairing).
  void set_power(bool on);
  void turn_on() { this->set_power(true); }
  void turn_off() { this->set_power(false); }
  /// One 20% step brighter or dimmer.
  void dim_up();
  void dim_down();
  /// Select a preset: 1 Refresh, 2 Energize, 3 Focus, 4 Relax, 5 Rest, 6 Auto rhythm.
  void preset(uint8_t number);
  /// Ask the lamp for its state now instead of at the next poll.
  void query_state() { this->request_state_soon_(0); }
  /// Send pairing messages for about 26 s. Start within 2 minutes after the lamp is powered on.
  void pair();

 protected:
  enum class TxState : uint8_t { IDLE, CONFIGURING, ADVERTISING, COOLDOWN };

  struct Message {
    uint16_t dst;
    bool is_query;
    uint8_t length;
    uint8_t data[MAX_ACCESS_LEN];
  };

  static constexpr size_t QUEUE_SIZE = 16;

  // Sending
  bool enqueue_(const uint8_t *access, size_t length, uint16_t dst, bool is_query = false);
  void enqueue_vendor_(uint8_t opcode, const uint8_t *payload, size_t length, bool to_all = false);
  uint16_t command_destination_() const;
  bool next_sequence_(uint32_t *seq);
  void start_next_();
  void set_state_(TxState state);

  // Receiving
  void handle_mesh_message_(const uint8_t *mac, const uint8_t *pdu, size_t len);
  void handle_lamp_status_(const ParsedPdu &p, const uint8_t *mac);
  void handle_remote_command_(const ParsedPdu &p);
  bool seen_before_(uint16_t src, uint32_t seq);
  void fire_event_(const char *type);

  // Lamp state
  void request_state_soon_(uint32_t delay_ms);
  void poll_(uint32_t now);
  void set_powered_(bool powered);

  uint16_t source_address_{0};
  uint32_t initial_sequence_{1};
  uint32_t sequence_{0};
  uint32_t reserved_until_{0};  // sequence numbers below this are already persisted as used
  uint8_t tid_{0};
  ESPPreferenceObject pref_;

  Message queue_[QUEUE_SIZE];
  uint8_t queue_head_{0};
  uint8_t queue_count_{0};
  TxState state_{TxState::IDLE};
  uint32_t state_since_{0};

  uint8_t pair_remaining_{0};
  uint32_t pair_next_{0};

  struct SeenMessage {
    uint16_t src;
    uint32_t seq;
  };
  static constexpr size_t SEEN_SIZE = 32;
  SeenMessage seen_[SEEN_SIZE]{};
  uint8_t seen_next_{0};

  // The lamp is learned from the first status reply addressed to us.
  uint16_t lamp_address_{0};
  bool target_lamp_{false};  // lamp_address set in YAML: commands go only to that lamp
  uint8_t lamp_mac_[6]{};
  bool other_lamp_warned_{false};

  uint32_t poll_interval_ms_{60000};
  uint32_t next_query_ms_{0};
  bool query_pending_{false};
  uint32_t query_sent_ms_{0};  // 0 while the query still waits in the send queue
  uint32_t query_queued_ms_{0};
  uint8_t query_misses_{0};
  int8_t powered_{-1};  // -1 unknown, 0 no power, 1 powered

  SkylightLight *light_{nullptr};
#ifdef USE_EVENT
  event::Event *panel_event_{nullptr};
#endif
#ifdef USE_BINARY_SENSOR
  binary_sensor::BinarySensor *power_sensor_{nullptr};
#endif
};

}  // namespace esphome::skylight_mesh
