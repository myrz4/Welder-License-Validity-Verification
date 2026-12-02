#include "../WeldingScanner/OfflineNfc.h"

#include <cassert>
#include <cstdio>
#include <vector>

static std::vector<uint8_t> frame(const std::vector<uint8_t> &data) {
  std::vector<uint8_t> output = {1, 0, 0, 0xFF, static_cast<uint8_t>(data.size()),
                                 static_cast<uint8_t>(-static_cast<int>(data.size()))};
  uint8_t sum = 0;
  for (uint8_t byte : data) {
    output.push_back(byte);
    sum += byte;
  }
  output.push_back(static_cast<uint8_t>(-sum));
  output.push_back(0);
  return output;
}

int main() {
  using OfflineNfc::Result;
  std::string uid;
  auto empty = frame({0xD5, 0x4B, 0});
  assert(OfflineNfc::parseFrame(empty.data(), empty.size(), uid) == Result::None);
  for (int length : {4, 7, 10}) {
    std::vector<uint8_t> data = {0xD5, 0x4B, 1, 1, 0, 0, 0, static_cast<uint8_t>(length)};
    for (int i = 0; i < length; ++i) data.push_back(static_cast<uint8_t>(i + 1));
    auto card = frame(data);
    assert(OfflineNfc::parseFrame(card.data(), card.size(), uid) == Result::Found);
    assert(uid == std::string("0102030405060708090A").substr(0, length * 2));
    assert(OfflineNfc::parseFrame(card.data(), card.size() - 1, uid) == Result::Error);
    card[card.size() - 2] ^= 1;
    assert(OfflineNfc::parseFrame(card.data(), card.size(), uid) == Result::Error);
  }
  auto shortUid = frame({0xD5, 0x4B, 1, 1, 0, 0, 0, 10, 1, 2, 3});
  assert(OfflineNfc::parseFrame(shortUid.data(), shortUid.size(), uid) == Result::Error);
  auto unsupported = frame({0xD5, 0x4B, 1, 1, 0, 0, 0, 3, 1, 2, 3});
  assert(OfflineNfc::parseFrame(unsupported.data(), unsupported.size(), uid) == Result::Unsupported);
  std::puts("Offline NFC frame tests passed.");
}
