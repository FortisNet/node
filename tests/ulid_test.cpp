// ULID encoding vectors shared by AI, news and wallet storage.
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "ulid.h"

namespace {

void check_ulid() {
  char id[fortis::codec::ulid::kUlidLength + 1];
  const uint8_t zero[10] = {};
  const uint8_t ones[10] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
  // The ulid specification's time vector.
  assert(fortis::codec::ulid::NewUlid(1469918176385LL, zero, id) && strcmp(id, "01ARYZ6S410000000000000000") == 0);
  assert(fortis::codec::ulid::NewUlid(0, ones, id) && strcmp(id, "0000000000ZZZZZZZZZZZZZZZZ") == 0);
  const uint8_t pattern[10] = {0x84, 0x21, 0x08, 0x42, 0x10, 0x84, 0x21, 0x08, 0x42, 0x10};
  // 10000100 00100001 00001000 ...: every five-bit group is 0b10000 (G).
  assert(fortis::codec::ulid::NewUlid(0, pattern, id) && strcmp(id + 10, "GGGGGGGGGGGGGGGG") == 0);
  assert(fortis::codec::ulid::NewUlid(0xFFFFFFFFFFFFLL, zero, id) && strncmp(id, "7ZZZZZZZZZ", 10) == 0);
  assert(!fortis::codec::ulid::NewUlid(0x1000000000000LL, zero, id));
  assert(!fortis::codec::ulid::NewUlid(-1, zero, id));
}

}  // namespace

int main() {
  check_ulid();
  puts("ULID vectors passed");
  return 0;
}
