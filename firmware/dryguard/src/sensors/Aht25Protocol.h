#pragma once

#include <stddef.h>
#include <stdint.h>

namespace dryguard {

constexpr uint8_t kAht25Address = 0x38;

// ASAIR AHT25 CRC-8: polynomial x^8 + x^5 + x^4 + 1 (0x31), initial value 0xFF.
inline uint8_t aht25Crc8(const uint8_t* data, size_t len) {
  uint8_t crc = 0xFFu;
  for (size_t i = 0; i < len; ++i) {
    crc ^= data[i];
    for (int bit = 0; bit < 8; ++bit) {
      if (crc & 0x80u) {
        crc = static_cast<uint8_t>((crc << 1) ^ 0x31u);
      } else {
        crc = static_cast<uint8_t>(crc << 1);
      }
    }
  }
  return crc;
}

inline bool aht25IsBusy(uint8_t status) {
  return (status & 0x80u) != 0u;
}

inline bool aht25NeedsInit(uint8_t status) {
  return (status & 0x18u) != 0x18u;
}

inline bool decodeAht25Frame(const uint8_t frame[7],
                             float& tempC,
                             float& rhPct,
                             bool verifyCrc = true) {
  tempC = 0.0f;
  rhPct = 0.0f;
  if (aht25IsBusy(frame[0])) return false;
  if (verifyCrc && aht25Crc8(frame, 6) != frame[6]) return false;

  const uint32_t rawRh =
      (static_cast<uint32_t>(frame[1]) << 12) |
      (static_cast<uint32_t>(frame[2]) << 4) |
      (static_cast<uint32_t>(frame[3]) >> 4);
  const uint32_t rawTemp =
      (static_cast<uint32_t>(frame[3] & 0x0Fu) << 16) |
      (static_cast<uint32_t>(frame[4]) << 8) |
      static_cast<uint32_t>(frame[5]);

  rhPct = (static_cast<float>(rawRh) / 1048576.0f) * 100.0f;
  if (rhPct < 0.0f) rhPct = 0.0f;
  if (rhPct > 100.0f) rhPct = 100.0f;
  tempC = (static_cast<float>(rawTemp) / 1048576.0f) * 200.0f - 50.0f;
  if (tempC <= -40.0f || tempC >= 85.0f) return false;
  return true;
}

}  // namespace dryguard
