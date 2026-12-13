#include "skylight_mesh.h"

#include <algorithm>
#include <cstring>

#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#ifdef USE_LIGHT
#include "skylight_light.h"
#endif

namespace esphome::skylight_mesh {

static const char *const TAG = "skylight_mesh";

const char *const PRESET_NAMES[PRESET_COUNT] = {"Refresh", "Energize", "Focus", "Relax", "Rest", "Auto rhythm"};
// Event types fired for wall-panel presses, in the same order as PRESET_NAMES for the presets.
static const char *const PRESET_EVENTS[PRESET_COUNT] = {"refresh", "energize", "focus", "relax", "rest", "auto_rhythm"};

static const uint16_t DESTINATION_ALL = 0xFFFF;
static const uint8_t TTL = 5;
static const uint8_t AD_TYPE_MESH_MESSAGE = 0x2A;
static const uint32_t MAX_SEQUENCE = 0xFFFFFF;  // 24-bit field in the mesh header
static const uint32_t SEQUENCE_BLOCK = 64;      // numbers reserved per flash write
static const uint32_t ADVERTISE_MS = 300;       // how long each message is repeated
static const uint32_t COOLDOWN_MS = 40;         // pause between two messages
static const uint32_t CONFIGURE_TIMEOUT_MS = 1000;
static const uint8_t PAIR_MESSAGES = 53;  // same count as the wall panel
static const uint32_t PAIR_INTERVAL_MS = 500;

static const uint32_t FIRST_QUERY_MS = 5000;      // after boot
static const uint32_t AFTER_COMMAND_MS = 2000;    // let the lamp finish its fade before asking
static const uint32_t QUERY_TIMEOUT_MS = 2500;    // the lamp normally answers within 200 ms
static const uint32_t QUERY_STUCK_MS = 10000;     // a query that never left the queue counts as a miss after this
static const uint32_t QUERY_RETRY_MS = 1000;
static const uint8_t MISSES_FOR_NO_POWER = 3;     // single replies get lost now and then

// Generic OnOff (Bluetooth SIG) opcodes
static const uint8_t OP_GENERIC = 0x82;
static const uint8_t OP_ONOFF_GET = 0x01;
static const uint8_t OP_ONOFF_SET = 0x02;
static const uint8_t OP_ONOFF_SET_UNACK = 0x03;
static const uint8_t OP_ONOFF_STATUS = 0x04;
// Telink vendor model (company ID 0x0211) opcodes used by the wall panel
static const uint8_t OP_PANEL_CONTROL = 0xC8;
static const uint8_t OP_PANEL_PRESET = 0xC9;
static const uint8_t OP_PANEL_PAIR = 0xCF;

static esp_ble_adv_params_t adv_params = {
    .adv_int_min = 0x20,  // 20 ms
    .adv_int_max = 0x20,
    .adv_type = ADV_TYPE_NONCONN_IND,
    .own_addr_type = BLE_ADDR_TYPE_PUBLIC,
    .peer_addr = {0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
    .peer_addr_type = BLE_ADDR_TYPE_PUBLIC,
    .channel_map = ADV_CHNL_ALL,
    .adv_filter_policy = ADV_FILTER_ALLOW_SCAN_ANY_CON_ANY,
};

float SkylightMesh::get_setup_priority() const { return setup_priority::AFTER_BLUETOOTH; }

void SkylightMesh::setup() {
  if (!crypto_selftest()) {
    ESP_LOGE(TAG, "Encryption self-test failed; nothing will be sent");
    this->mark_failed();
    return;
  }

  // The lamp tracks sequence numbers per source address, so each address keeps its own counter.
  this->pref_ = global_preferences->make_preference<uint32_t>(fnv1_hash("skylight_mesh_seq") ^ this->source_address_);
  uint32_t stored = 0;
  this->sequence_ = this->initial_sequence_;
  if (this->pref_.load(&stored))
    this->sequence_ = std::max(this->sequence_, stored);
  this->reserved_until_ = this->sequence_;
  this->tid_ = static_cast<uint8_t>(random_uint32());
  this->next_query_ms_ = millis() + FIRST_QUERY_MS;
}

void SkylightMesh::dump_config() {
  ESP_LOGCONFIG(TAG,
                "Skylight Mesh:\n"
                "  Source address: 0x%04X\n"
                "  Next sequence number: 0x%06" PRIX32 "\n"
                "  Lamp address: 0x%04X%s\n"
                "  State poll interval: %" PRIu32 " s\n"
                "  Encryption self-test: %s",
                this->source_address_, this->sequence_, this->lamp_address_,
                this->lamp_address_ == 0 ? " (not learned yet)" : "", this->poll_interval_ms_ / 1000,
                this->is_failed() ? "FAILED" : "OK");
}

// ---------------------------------------------------------------------------------------------------------------
// Commands
// ---------------------------------------------------------------------------------------------------------------

bool SkylightMesh::enqueue_(const uint8_t *access, size_t length, uint16_t dst, bool is_query) {
  if (this->is_failed() || length == 0 || length > MAX_ACCESS_LEN)
    return false;
  if (this->queue_count_ >= QUEUE_SIZE) {
    ESP_LOGW(TAG, "Queue full; message dropped");
    return false;
  }
  Message &msg = this->queue_[(this->queue_head_ + this->queue_count_) % QUEUE_SIZE];
  msg.dst = dst;
  msg.is_query = is_query;
  msg.length = static_cast<uint8_t>(length);
  memcpy(msg.data, access, length);
  this->queue_count_++;
  return true;
}

uint16_t SkylightMesh::command_destination_() const {
  return this->target_lamp_ ? this->lamp_address_ : DESTINATION_ALL;
}

void SkylightMesh::enqueue_vendor_(uint8_t opcode, const uint8_t *payload, size_t length, bool to_all) {
  if (length > MAX_ACCESS_LEN - 4)
    return;
  // Panel message: opcode, Telink company ID (0x0211, little-endian), transaction ID, payload
  uint8_t access[MAX_ACCESS_LEN] = {opcode, 0x11, 0x02, this->tid_++};
  memcpy(access + 4, payload, length);
  this->enqueue_(access, 4 + length, to_all ? DESTINATION_ALL : this->command_destination_());
}

void SkylightMesh::set_power(bool on) {
  // Generic OnOff Set. This lamp has the value inverted in Set (0 = on), but not in its status replies.
  const uint8_t access[4] = {OP_GENERIC, OP_ONOFF_SET, static_cast<uint8_t>(on ? 0x00 : 0x01), this->tid_++};
  this->enqueue_(access, sizeof(access), this->command_destination_());
  this->request_state_soon_(AFTER_COMMAND_MS);
}

void SkylightMesh::dim_up() {
  static const uint8_t PAYLOAD[4] = {0x01, 0x01, 0x14, 0x41};
  this->enqueue_vendor_(OP_PANEL_CONTROL, PAYLOAD, sizeof(PAYLOAD));
}

void SkylightMesh::dim_down() {
  static const uint8_t PAYLOAD[4] = {0x01, 0x00, 0x14, 0x41};
  this->enqueue_vendor_(OP_PANEL_CONTROL, PAYLOAD, sizeof(PAYLOAD));
}

void SkylightMesh::preset(uint8_t number) {
  if (number < 1 || number > PRESET_COUNT) {
    ESP_LOGW(TAG, "Unknown preset %u (valid: 1 to %u)", number, PRESET_COUNT);
    return;
  }
  const uint8_t payload[4] = {0x04, 0xFF, number, 0x41};
  this->enqueue_vendor_(OP_PANEL_PRESET, payload, sizeof(payload));
  this->request_state_soon_(AFTER_COMMAND_MS);
}

void SkylightMesh::pair() {
  if (this->is_failed())
    return;
  ESP_LOGI(TAG, "Pairing started: %u messages from address 0x%04X (about 26 s)", PAIR_MESSAGES,
           this->source_address_);
  this->pair_remaining_ = PAIR_MESSAGES;
  this->pair_next_ = millis();
}

// ---------------------------------------------------------------------------------------------------------------
// Transmitting
// ---------------------------------------------------------------------------------------------------------------

bool SkylightMesh::next_sequence_(uint32_t *seq) {
  if (this->sequence_ > MAX_SEQUENCE) {
    ESP_LOGE(TAG, "Sequence numbers exhausted for address 0x%04X; pick a new source_address", this->source_address_);
    return false;
  }
  if (this->sequence_ >= this->reserved_until_) {
    // Persist a block ahead before using it: after a reboot we resume past anything that may have been sent.
    this->reserved_until_ = std::min(this->sequence_ + SEQUENCE_BLOCK, MAX_SEQUENCE + 1);
    this->pref_.save(&this->reserved_until_);
    global_preferences->sync();
  }
  *seq = this->sequence_++;
  return true;
}

void SkylightMesh::set_state_(TxState state) {
  this->state_ = state;
  this->state_since_ = millis();
}

void SkylightMesh::start_next_() {
  const Message msg = this->queue_[this->queue_head_];
  this->queue_head_ = (this->queue_head_ + 1) % QUEUE_SIZE;
  this->queue_count_--;

  uint32_t seq;
  if (!this->next_sequence_(&seq))
    return;

  uint8_t adv[2 + MAX_NETWORK_PDU_LEN];
  const size_t pdu_len = build_network_pdu(TTL, seq, this->source_address_, msg.dst, msg.data, msg.length, adv + 2);
  if (pdu_len == 0) {
    ESP_LOGE(TAG, "Building the mesh message failed; message dropped");
    return;
  }
  adv[0] = static_cast<uint8_t>(pdu_len + 1);
  adv[1] = AD_TYPE_MESH_MESSAGE;

  const esp_err_t err = esp_ble_gap_config_adv_data_raw(adv, pdu_len + 2);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Setting advertising data failed (%s); message dropped", esp_err_to_name(err));
    return;
  }
  if (msg.is_query)
    this->query_sent_ms_ = std::max<uint32_t>(millis(), 1);
  ESP_LOGV(TAG, "Sending sequence 0x%06" PRIX32 ", opcode 0x%02X, length %u", seq, msg.data[0], msg.length);
  this->set_state_(TxState::CONFIGURING);
}

void SkylightMesh::loop() {
  const uint32_t now = millis();

  if (this->pair_remaining_ > 0 && static_cast<int32_t>(now - this->pair_next_) >= 0) {
    static const uint8_t PAYLOAD[7] = {0x01, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11};
    this->enqueue_vendor_(OP_PANEL_PAIR, PAYLOAD, sizeof(PAYLOAD), true);
    this->pair_next_ = now + PAIR_INTERVAL_MS;
    if (--this->pair_remaining_ == 0) {
      ESP_LOGI(TAG, "Pairing finished; the lamp blinks if it succeeded");
      this->request_state_soon_(AFTER_COMMAND_MS);
    }
  }

  this->poll_(now);

  switch (this->state_) {
    case TxState::IDLE:
      if (this->queue_count_ > 0 && esp32_ble::global_ble != nullptr && esp32_ble::global_ble->is_active())
        this->start_next_();
      break;
    case TxState::CONFIGURING:
      if (now - this->state_since_ > CONFIGURE_TIMEOUT_MS) {
        ESP_LOGW(TAG, "No confirmation from the Bluetooth stack; message dropped");
        this->set_state_(TxState::IDLE);
      }
      break;
    case TxState::ADVERTISING:
      if (now - this->state_since_ >= ADVERTISE_MS) {
        esp_ble_gap_stop_advertising();
        this->set_state_(TxState::COOLDOWN);
      }
      break;
    case TxState::COOLDOWN:
      if (now - this->state_since_ >= COOLDOWN_MS)
        this->set_state_(TxState::IDLE);
      break;
  }
}

void SkylightMesh::gap_event_handler(esp_gap_ble_cb_event_t event, esp_ble_gap_cb_param_t *param) {
  if (event == ESP_GAP_BLE_ADV_DATA_RAW_SET_COMPLETE_EVT && this->state_ == TxState::CONFIGURING) {
    const esp_err_t err = esp_ble_gap_start_advertising(&adv_params);
    if (err != ESP_OK) {
      ESP_LOGE(TAG, "Starting advertising failed (%s); message dropped", esp_err_to_name(err));
      this->set_state_(TxState::IDLE);
      return;
    }
    this->set_state_(TxState::ADVERTISING);
  } else if (event == ESP_GAP_BLE_ADV_START_COMPLETE_EVT && param->adv_start_cmpl.status != ESP_BT_STATUS_SUCCESS) {
    ESP_LOGE(TAG, "Advertising did not start, status %d", param->adv_start_cmpl.status);
  }
}

// ---------------------------------------------------------------------------------------------------------------
// Lamp state: ask, wait for the answer, count missed answers
// ---------------------------------------------------------------------------------------------------------------

void SkylightMesh::request_state_soon_(uint32_t delay_ms) {
  const uint32_t at = millis() + delay_ms;
  if (static_cast<int32_t>(this->next_query_ms_ - at) > 0)
    this->next_query_ms_ = at;
}

void SkylightMesh::poll_(uint32_t now) {
  if (this->is_failed() || this->pair_remaining_ > 0)
    return;  // pairing keeps the queue busy; ask afterwards

  if (this->query_pending_) {
    if (this->query_sent_ms_ == 0) {
      // Still queued, or dropped before it went out: give up after a while and count it as a miss.
      if (now - this->query_queued_ms_ < QUERY_STUCK_MS)
        return;
    } else if (now - this->query_sent_ms_ < QUERY_TIMEOUT_MS) {
      return;
    }
    this->query_pending_ = false;
    if (++this->query_misses_ >= MISSES_FOR_NO_POWER) {
      this->query_misses_ = 0;
      this->set_powered_(false);
#ifdef USE_LIGHT
      // Also when the lamp was already without power: the user may have switched the light on in the meantime.
      if (this->light_ != nullptr)
        this->light_->lamp_state(false);
#endif
      this->next_query_ms_ = now + this->poll_interval_ms_;
    } else {
      ESP_LOGD(TAG, "No answer from the lamp (%u of %u); asking again", this->query_misses_, MISSES_FOR_NO_POWER);
      this->next_query_ms_ = now + QUERY_RETRY_MS;
    }
    return;
  }

  if (static_cast<int32_t>(now - this->next_query_ms_) >= 0) {
    static const uint8_t GET[2] = {OP_GENERIC, OP_ONOFF_GET};
    this->next_query_ms_ = now + this->poll_interval_ms_;
    if (this->enqueue_(GET, sizeof(GET), this->lamp_address_ != 0 ? this->lamp_address_ : DESTINATION_ALL, true)) {
      this->query_pending_ = true;
      this->query_sent_ms_ = 0;
      this->query_queued_ms_ = now;
    }
  }
}

void SkylightMesh::set_powered_(bool powered) {
  if (this->powered_ == static_cast<int8_t>(powered))
    return;
  this->powered_ = powered;
  ESP_LOGI(TAG, "Lamp %s", powered ? "has power" : "does not answer: no power");
#ifdef USE_BINARY_SENSOR
  if (this->power_sensor_ != nullptr)
    this->power_sensor_->publish_state(powered);
#endif
}

// ---------------------------------------------------------------------------------------------------------------
// Listening
// ---------------------------------------------------------------------------------------------------------------

void SkylightMesh::gap_scan_event_handler(const esp32_ble::BLEScanResult &result) {
  if (this->is_failed() || result.search_evt != ESP_GAP_SEARCH_INQ_RES_EVT)
    return;

  // Anything from the lamp while it seemed powerless (for example its "ready to pair" announcement
  // right after power comes back): ask for its state.
  if (this->lamp_address_ != 0 && this->powered_ != 1 && memcmp(result.bda, this->lamp_mac_, 6) == 0)
    this->request_state_soon_(AFTER_COMMAND_MS);

  const uint8_t *data = result.ble_adv;
  const size_t total = result.adv_data_len + result.scan_rsp_len;
  for (size_t i = 0; i + 1 < total;) {
    const uint8_t field_len = data[i];
    if (field_len == 0 || i + 1 + field_len > total)
      break;
    if (data[i + 1] == AD_TYPE_MESH_MESSAGE)
      this->handle_mesh_message_(result.bda, data + i + 2, field_len - 1);
    i += 1 + field_len;
  }
}

bool SkylightMesh::seen_before_(uint16_t src, uint32_t seq) {
  for (const auto &s : this->seen_) {
    if (s.src == src && s.seq == seq)
      return true;
  }
  this->seen_[this->seen_next_] = {src, seq};
  this->seen_next_ = (this->seen_next_ + 1) % SEEN_SIZE;
  return false;
}

void SkylightMesh::handle_mesh_message_(const uint8_t *mac, const uint8_t *pdu, size_t len) {
  ParsedPdu p;
  if (!parse_network_pdu(pdu, len, &p) || !p.access_ok || p.access_len < 2)
    return;  // another network, or nothing we can read
  if (p.src == this->source_address_ || this->seen_before_(p.src, p.seq))
    return;  // our own message, or a repeat/relay of one already handled

  const uint8_t *a = p.access;
  if (a[0] == OP_GENERIC && a[1] == OP_ONOFF_STATUS) {
    this->handle_lamp_status_(p, mac);
  } else {
    this->handle_remote_command_(p);
  }
}

void SkylightMesh::handle_lamp_status_(const ParsedPdu &p, const uint8_t *mac) {
  if (p.dst != this->source_address_)
    return;  // an answer to someone else
  // The reply to a Set (with target and remaining time) only echoes what was sent.
  // The reply to a Get (present state only) is the lamp's real state.
  if (p.access_len != 3)
    return;

  if (this->lamp_address_ == 0) {
    this->lamp_address_ = p.src;
    memcpy(this->lamp_mac_, mac, 6);
    ESP_LOGI(TAG, "Lamp found at mesh address 0x%04X", p.src);
  } else if (p.src != this->lamp_address_) {
    if (!this->other_lamp_warned_) {
      ESP_LOGW(TAG, "A second lamp (0x%04X) answered; only 0x%04X is followed", p.src, this->lamp_address_);
      this->other_lamp_warned_ = true;
    }
    return;
  }

  const bool on = p.access[2] != 0;
  ESP_LOGD(TAG, "Lamp state: %s", on ? "on" : "off");
  this->query_pending_ = false;
  this->query_misses_ = 0;
  this->set_powered_(true);
#ifdef USE_LIGHT
  if (this->light_ != nullptr)
    this->light_->lamp_state(on);
#endif
}

void SkylightMesh::handle_remote_command_(const ParsedPdu &p) {
  const uint8_t *a = p.access;
  const size_t len = p.access_len;

  // Another controller switching the lamp: just check the result.
  if (a[0] == OP_GENERIC && (a[1] == OP_ONOFF_SET || a[1] == OP_ONOFF_SET_UNACK)) {
    ESP_LOGD(TAG, "Heard on/off command from 0x%04X", p.src);
    this->request_state_soon_(AFTER_COMMAND_MS);
    return;
  }

  // Wall panel (Telink vendor model 0x0211)
  if (len < 7 || a[1] != 0x11 || a[2] != 0x02)
    return;
  if (a[0] == OP_PANEL_CONTROL && a[4] == 0x03) {
    ESP_LOGD(TAG, "Wall panel: ON/OFF");
    this->fire_event_("power_toggle");
    this->request_state_soon_(AFTER_COMMAND_MS);
  } else if (a[0] == OP_PANEL_CONTROL && a[4] == 0x01 && len >= 8) {
    ESP_LOGD(TAG, "Wall panel: %s", a[5] ? "brighter" : "dimmer");
    this->fire_event_(a[5] ? "brighter" : "dimmer");
  } else if (a[0] == OP_PANEL_PRESET && len >= 8 && a[6] >= 1 && a[6] <= PRESET_COUNT) {
    const uint8_t n = a[6];
    ESP_LOGD(TAG, "Wall panel: preset %s", PRESET_NAMES[n - 1]);
    this->fire_event_(PRESET_EVENTS[n - 1]);
#ifdef USE_LIGHT
    if (this->light_ != nullptr)
      this->light_->lamp_preset(n);
#endif
    this->request_state_soon_(AFTER_COMMAND_MS);
  } else if (a[0] != OP_PANEL_PAIR) {
    ESP_LOGD(TAG, "Unknown panel message, opcode 0x%02X", a[0]);
  }
}

void SkylightMesh::fire_event_(const char *type) {
#ifdef USE_EVENT
  if (this->panel_event_ != nullptr)
    this->panel_event_->trigger(type);
#endif
}

}  // namespace esphome::skylight_mesh
