#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string>

namespace OfflineNfc {

enum class Result { None, Found, Unsupported, Error };

inline Result parseFrame(const uint8_t *frame, size_t received, std::string &uid) {
  uid.clear();
  if (!frame || received < 11 || frame[0] != 1 || frame[1] != 0 || frame[2] != 0 ||
      frame[3] != 0xFF || static_cast<uint8_t>(frame[4] + frame[5]) != 0 ||
      frame[4] < 3 || static_cast<size_t>(frame[4]) + 8 > received ||
      frame[6] != 0xD5 || frame[7] != 0x4B) return Result::Error;
  uint8_t sum = 0;
  for (size_t i = 0; i < frame[4]; ++i) sum += frame[6 + i];
  if (static_cast<uint8_t>(sum + frame[6 + frame[4]]) != 0 ||
      frame[7 + frame[4]] != 0) return Result::Error;
  if (frame[8] == 0) return Result::None;
  if (frame[8] != 1 || frame[4] < 8) return Result::Error;
  uint8_t length = frame[13];
  if (frame[4] < 8 + length) return Result::Error;
  if (length != 4 && length != 7 && length != 10) return Result::Unsupported;
  const char hex[] = "0123456789ABCDEF";
  for (uint8_t i = 0; i < length; ++i) {
    uid += hex[frame[14 + i] >> 4];
    uid += hex[frame[14 + i] & 15];
  }
  return Result::Found;
}

} // namespace OfflineNfc
