#include "ulid.h"

namespace fortis::codec::ulid {

bool NewUlid(int64_t now_ms, const uint8_t random[10], char output[kUlidLength + 1]) {
  static const char kAlphabet[] = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";
  if (!random || now_ms < 0 || static_cast<uint64_t>(now_ms) > 0xFFFFFFFFFFFFULL) return false;
  uint64_t time = static_cast<uint64_t>(now_ms);
  for (int i = 9; i >= 0; --i) {
    output[i] = kAlphabet[time & 31];
    time >>= 5;
  }
  // 80 random bits, five per character, most significant first.
  for (size_t i = 0; i < 16; ++i) {
    const size_t bit = i * 5;
    const unsigned pair = (static_cast<unsigned>(random[bit / 8]) << 8) |
                          (bit / 8 + 1 < 10 ? random[bit / 8 + 1] : 0);
    output[10 + i] = kAlphabet[(pair >> (11 - bit % 8)) & 31];
  }
  output[kUlidLength] = '\0';
  return true;
}

}  // namespace fortis::codec::ulid
