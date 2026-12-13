#include "mesh_crypto.h"

#include <cstring>

#include <mbedtls/aes.h>
#include <mbedtls/ccm.h>

namespace esphome::skylight_mesh {

// Skylight factory network: NetKey = 16x 0x11, AppKey = 16x 0x00, IV index 0.
// EncryptionKey, PrivacyKey and NID come from the NetKey via the mesh spec's k2 function, AID via k4.
static const uint8_t ENCRYPTION_KEY[16] = {0x42, 0x13, 0x9d, 0xa8, 0x7a, 0xb5, 0x1a, 0xe7,
                                           0xed, 0xdf, 0x2b, 0x38, 0x9e, 0x92, 0xf5, 0xd0};
static const uint8_t PRIVACY_KEY[16] = {0x0c, 0xbe, 0x11, 0x8b, 0x7f, 0xcc, 0x23, 0x8e,
                                        0xad, 0xfa, 0x2e, 0xb3, 0x73, 0xd7, 0x54, 0xee};
static const uint8_t APP_KEY[16] = {0};
static const uint8_t NID = 0x1b;
static const uint8_t AID = 0x38;
static const uint8_t IV_INDEX[4] = {0, 0, 0, 0};
static const size_t MIC_LEN = 4;

/// AES-CCM with a 13-byte nonce, no associated data and a 4-byte tag appended to the ciphertext.
static void ccm_encrypt(const uint8_t key[16], const uint8_t nonce[13], const uint8_t *in, size_t len,
                        uint8_t *out) {
  mbedtls_ccm_context ctx;
  mbedtls_ccm_init(&ctx);
  mbedtls_ccm_setkey(&ctx, MBEDTLS_CIPHER_ID_AES, key, 128);
  mbedtls_ccm_encrypt_and_tag(&ctx, len, nonce, 13, nullptr, 0, in, out, out + len, MIC_LEN);
  mbedtls_ccm_free(&ctx);
}

/// AES-CCM decryption counterpart of ccm_encrypt(); returns false if the tag does not match.
static bool ccm_decrypt(const uint8_t key[16], const uint8_t nonce[13], const uint8_t *in, size_t len,
                        const uint8_t *tag, size_t tag_len, uint8_t *out) {
  mbedtls_ccm_context ctx;
  mbedtls_ccm_init(&ctx);
  mbedtls_ccm_setkey(&ctx, MBEDTLS_CIPHER_ID_AES, key, 128);
  const int ret = mbedtls_ccm_auth_decrypt(&ctx, len, nonce, 13, nullptr, 0, in, out, tag, tag_len);
  mbedtls_ccm_free(&ctx);
  return ret == 0;
}

static void aes_encrypt_block(const uint8_t key[16], const uint8_t in[16], uint8_t out[16]) {
  mbedtls_aes_context ctx;
  mbedtls_aes_init(&ctx);
  mbedtls_aes_setkey_enc(&ctx, key, 128);
  mbedtls_aes_crypt_ecb(&ctx, MBEDTLS_AES_ENCRYPT, in, out);
  mbedtls_aes_free(&ctx);
}

size_t build_network_pdu(uint8_t ttl, uint32_t seq, uint16_t src, uint16_t dst, const uint8_t *access,
                         size_t access_len, uint8_t *out) {
  if (access_len < 1 || access_len > MAX_ACCESS_LEN)
    return 0;

  // CTL/TTL, SEQ (24 bit), SRC: the six header bytes that get obfuscated.
  const uint8_t hdr[6] = {static_cast<uint8_t>(ttl & 0x7f), static_cast<uint8_t>(seq >> 16),
                          static_cast<uint8_t>(seq >> 8),   static_cast<uint8_t>(seq),
                          static_cast<uint8_t>(src >> 8),   static_cast<uint8_t>(src)};

  // Application nonce: 0x01, ASZMIC/pad, SEQ, SRC, DST, IV index
  uint8_t app_nonce[13] = {0x01, 0x00, hdr[1], hdr[2], hdr[3], hdr[4], hdr[5], static_cast<uint8_t>(dst >> 8),
                           static_cast<uint8_t>(dst)};
  memcpy(app_nonce + 9, IV_INDEX, 4);
  // Network nonce: 0x00, CTL/TTL, SEQ, SRC, 0x0000, IV index
  uint8_t net_nonce[13] = {0x00, hdr[0], hdr[1], hdr[2], hdr[3], hdr[4], hdr[5], 0x00, 0x00};
  memcpy(net_nonce + 9, IV_INDEX, 4);

  // DST + lower transport header (SEG=0, AKF=1, AID) + access payload encrypted with the AppKey
  uint8_t plain[3 + MAX_ACCESS_LEN + MIC_LEN];
  plain[0] = static_cast<uint8_t>(dst >> 8);
  plain[1] = static_cast<uint8_t>(dst);
  plain[2] = 0x40 | AID;
  ccm_encrypt(APP_KEY, app_nonce, access, access_len, plain + 3);
  const size_t plain_len = 3 + access_len + MIC_LEN;

  out[0] = NID;  // IVI = 0
  uint8_t *enc = out + 7;
  ccm_encrypt(ENCRYPTION_KEY, net_nonce, plain, plain_len, enc);

  // Obfuscate the header: PECB = AES(PrivacyKey, 0x0000000000 || IV index || first 7 encrypted bytes)
  uint8_t pin[16] = {0};
  uint8_t pecb[16];
  memcpy(pin + 5, IV_INDEX, 4);
  memcpy(pin + 9, enc, 7);
  aes_encrypt_block(PRIVACY_KEY, pin, pecb);
  for (int i = 0; i < 6; i++)
    out[1 + i] = hdr[i] ^ pecb[i];

  return 7 + plain_len + MIC_LEN;
}

bool parse_network_pdu(const uint8_t *pdu, size_t len, ParsedPdu *out) {
  // 1 IVI/NID + 6 header + 2 DST + at least 1 transport byte + 4 NetMIC
  if (len < 14 || len > MAX_NETWORK_PDU_LEN || pdu[0] != NID)
    return false;

  // Undo the header obfuscation (same PECB as when sending)
  uint8_t pin[16] = {0};
  uint8_t pecb[16];
  memcpy(pin + 5, IV_INDEX, 4);
  memcpy(pin + 9, pdu + 7, 7);
  aes_encrypt_block(PRIVACY_KEY, pin, pecb);
  uint8_t hdr[6];
  for (int i = 0; i < 6; i++)
    hdr[i] = pdu[1 + i] ^ pecb[i];

  out->ctl = (hdr[0] & 0x80) != 0;
  out->ttl = hdr[0] & 0x7f;
  out->seq = (uint32_t(hdr[1]) << 16) | (uint32_t(hdr[2]) << 8) | hdr[3];
  out->src = (uint16_t(hdr[4]) << 8) | hdr[5];
  out->access_ok = false;
  out->access_len = 0;

  const size_t net_mic = out->ctl ? 8 : 4;
  if (len < 7 + 3 + net_mic)
    return false;
  const size_t enc_len = len - 7 - net_mic;
  uint8_t net_nonce[13] = {0x00, hdr[0], hdr[1], hdr[2], hdr[3], hdr[4], hdr[5], 0x00, 0x00};
  memcpy(net_nonce + 9, IV_INDEX, 4);
  uint8_t plain[MAX_NETWORK_PDU_LEN];
  if (!ccm_decrypt(ENCRYPTION_KEY, net_nonce, pdu + 7, enc_len, pdu + 7 + enc_len, net_mic, plain))
    return false;

  out->dst = (uint16_t(plain[0]) << 8) | plain[1];
  const uint8_t ltp = plain[2];
  out->segmented = (ltp & 0x80) != 0;
  out->app_key = (ltp & 0x40) != 0;
  if (out->ctl || out->segmented || !out->app_key || (ltp & 0x3f) != AID)
    return true;

  // Unsegmented access message: upper transport PDU = access payload + 4-byte TransMIC
  if (enc_len < 3 + 1 + MIC_LEN)
    return true;
  const size_t access_len = enc_len - 3 - MIC_LEN;
  if (access_len > MAX_ACCESS_LEN)
    return true;
  uint8_t app_nonce[13] = {0x01, 0x00, hdr[1], hdr[2], hdr[3], hdr[4], hdr[5], plain[0], plain[1]};
  memcpy(app_nonce + 9, IV_INDEX, 4);
  if (ccm_decrypt(APP_KEY, app_nonce, plain + 3, access_len, plain + 3 + access_len, MIC_LEN, out->access)) {
    out->access_ok = true;
    out->access_len = static_cast<uint8_t>(access_len);
  }
  return true;
}

bool crypto_selftest() {
  // ON/OFF press captured from a wall panel (src 0x63f3, seq 0x000b54, ttl 5), byte for byte as received.
  static const uint8_t expected[25] = {0x1b, 0x7a, 0xb0, 0x3b, 0xf3, 0x24, 0xb3, 0xf6, 0xeb, 0x99, 0xad, 0xa6, 0x5e,
                                       0xfd, 0xba, 0x94, 0x17, 0xba, 0x4f, 0xd9, 0x9e, 0x22, 0x01, 0xa9, 0x17};
  static const uint8_t access[7] = {0xc8, 0x11, 0x02, 0x99, 0x03, 0x01, 0x41};
  uint8_t out[MAX_NETWORK_PDU_LEN];
  const size_t n = build_network_pdu(5, 0x000b54, 0x63f3, 0xffff, access, sizeof(access), out);
  return n == sizeof(expected) && memcmp(out, expected, sizeof(expected)) == 0;
}

}  // namespace esphome::skylight_mesh
