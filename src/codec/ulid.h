#pragma once

#include <stddef.h>
#include <stdint.h>

namespace fortis::codec::ulid {

constexpr size_t kUlidLength = 26;

// Encode a 48-bit millisecond timestamp and 80 caller-supplied random bits in Crockford base32.
bool NewUlid(int64_t now_ms, const uint8_t random[10], char output[kUlidLength + 1]);

}  // namespace fortis::codec::ulid
