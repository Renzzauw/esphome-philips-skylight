#pragma once
// Bluetooth Mesh network PDU encryption for the Philips Skylight factory network.

#include <cstddef>
#include <cstdint>

namespace esphome::skylight_mesh {

/// Largest access payload that fits in one unsegmented mesh message.
static constexpr size_t MAX_ACCESS_LEN = 11;
/// Largest network PDU build_network_pdu() produces (7 header + 3 + 11 access + 4 TransMIC + 4 NetMIC).
static constexpr size_t MAX_NETWORK_PDU_LEN = 29;

/// Builds an encrypted, obfuscated network PDU carrying an unsegmented access message.
/// Returns the PDU length, or 0 if `access_len` is out of range. `out` must hold MAX_NETWORK_PDU_LEN bytes.
size_t build_network_pdu(uint8_t ttl, uint32_t seq, uint16_t src, uint16_t dst, const uint8_t *access,
                         size_t access_len, uint8_t *out);

/// A received network PDU, de-obfuscated and decrypted as far as the factory keys allow.
struct ParsedPdu {
  uint8_t ttl;
  bool ctl;          // control message (no access payload)
  uint32_t seq;
  uint16_t src;
  uint16_t dst;
  bool segmented;    // segmented messages are not reassembled
  bool app_key;      // AKF: encrypted with an AppKey (false = device key, which we do not have)
  bool access_ok;    // access payload decrypted with the factory AppKey
  uint8_t access[MAX_ACCESS_LEN];
  uint8_t access_len;
};

/// Decrypts a network PDU from the factory network. Returns false if it is not from that network
/// (wrong NID or failed NetMIC). `access_ok` says whether the access payload could be decrypted too.
bool parse_network_pdu(const uint8_t *pdu, size_t len, ParsedPdu *out);

/// Checks build_network_pdu() against a message captured from a real Skylight wall panel.
bool crypto_selftest();

}  // namespace esphome::skylight_mesh
