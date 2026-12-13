// Host test for the mesh encryption. Build and run:
//   g++ -std=c++17 -Icomponents/skylight_mesh tests/test_crypto.cpp
//     components/skylight_mesh/mesh_crypto.cpp -lmbedcrypto -o test_crypto && ./test_crypto
#include <cstdio>
#include <cstring>

#include "mesh_crypto.h"

using namespace esphome::skylight_mesh;

int main() {
  int failures = 0;

  if (!crypto_selftest()) {
    std::puts("FAIL: captured wall-panel message not reproduced");
    failures++;
  }

  uint8_t out[MAX_NETWORK_PDU_LEN];
  const uint8_t access[MAX_ACCESS_LEN + 1] = {0};
  if (build_network_pdu(5, 1, 1, 0xffff, access, 0, out) != 0 ||
      build_network_pdu(5, 1, 1, 0xffff, access, MAX_ACCESS_LEN + 1, out) != 0) {
    std::puts("FAIL: invalid lengths not rejected");
    failures++;
  }
  if (build_network_pdu(5, 1, 1, 0xffff, access, MAX_ACCESS_LEN, out) != MAX_NETWORK_PDU_LEN) {
    std::puts("FAIL: maximum length PDU has the wrong size");
    failures++;
  }

  // Round trip: what we send must parse back to the same header and access payload.
  const uint8_t vendor[7] = {0xc9, 0x11, 0x02, 0x42, 0x04, 0xff, 0x03};
  const size_t n = build_network_pdu(5, 0x123456, 0x1001, 0xffff, vendor, sizeof(vendor), out);
  ParsedPdu p{};
  if (!parse_network_pdu(out, n, &p) || !p.access_ok || p.seq != 0x123456 || p.src != 0x1001 || p.dst != 0xffff ||
      p.ttl != 5 || p.access_len != sizeof(vendor) || std::memcmp(p.access, vendor, sizeof(vendor)) != 0) {
    std::puts("FAIL: round trip");
    failures++;
  }

  // The real wall-panel capture parses to the panel's ON/OFF press.
  const uint8_t panel[25] = {0x1b, 0x7a, 0xb0, 0x3b, 0xf3, 0x24, 0xb3, 0xf6, 0xeb, 0x99, 0xad, 0xa6, 0x5e,
                             0xfd, 0xba, 0x94, 0x17, 0xba, 0x4f, 0xd9, 0x9e, 0x22, 0x01, 0xa9, 0x17};
  const uint8_t panel_access[7] = {0xc8, 0x11, 0x02, 0x99, 0x03, 0x01, 0x41};
  if (!parse_network_pdu(panel, sizeof(panel), &p) || !p.access_ok || p.src != 0x63f3 || p.seq != 0x000b54 ||
      p.access_len != 7 || std::memcmp(p.access, panel_access, 7) != 0) {
    std::puts("FAIL: captured panel message not decoded");
    failures++;
  }

  // A corrupted byte must fail the NetMIC.
  out[10] ^= 0x01;
  if (parse_network_pdu(out, n, &p)) {
    std::puts("FAIL: corrupted message accepted");
    failures++;
  }

  std::puts(failures == 0 ? "OK" : "FAILED");
  return failures == 0 ? 0 : 1;
}
