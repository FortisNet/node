// The node's case mapping (src/codec/ascii_case.h), written as its
// specification: only A-Z and a-z change, every other character is kept,
// invalid UTF-8 and a short output are refused.
// docs/compat-decisions.md#js-case
#include "ascii_case.h"

#include <stdio.h>
#include <string.h>

namespace {

int failures = 0;

void check(bool condition, const char* label) {
  if (!condition) {
    fprintf(stderr, "FAIL: %s\n", label);
    ++failures;
  }
}

void maps(bool upper, const char* in, const char* expected) {
  char out[64];
  size_t used = 99;
  const bool ok = upper ? fortis::codec::AsciiToUpperCase(in, strlen(in), out, sizeof(out), &used)
                        : fortis::codec::AsciiToLowerCase(in, strlen(in), out, sizeof(out), &used);
  if (!ok || used != strlen(expected) || strcmp(out, expected) != 0) {
    fprintf(stderr, "FAIL: %s case of \"%s\"\n", upper ? "upper" : "lower", in);
    ++failures;
  }
}

}  // namespace

int main() {
  // Identifiers.
  maps(false, "BitCoin-0x_AB", "bitcoin-0x_ab");
  maps(true, "01hzx-ulid", "01HZX-ULID");
  maps(false, "ABCDEFGHIJKLMNOPQRSTUVWXYZ", "abcdefghijklmnopqrstuvwxyz");
  maps(true, "abcdefghijklmnopqrstuvwxyz", "ABCDEFGHIJKLMNOPQRSTUVWXYZ");
  // The neighbours of the letters do not change.
  maps(false, "@[`{ 0-9_", "@[`{ 0-9_");
  maps(true, "@[`{ 0-9_", "@[`{ 0-9_");
  maps(true, "", "");
  // Non-ASCII characters are kept in both directions.
  maps(false, "\342\204\252ASPA", "\342\204\252aspa");                  // U+212A KELVIN SIGN is not "k"
  maps(true, "stra\303\237e", "STRA\303\237E");                         // ß is not "SS"
  maps(false, "\xc4\xb0", "\xc4\xb0");                                  // İ stays
  maps(false, "\xc3\x89TH", "\xc3\x89th");                              // É stays upper case
  maps(true, "\xc3\xa9th", "\xc3\xa9TH");                               // é stays lower case
  maps(false, "\xce\xa3\xce\x91\xce\xa3", "\xce\xa3\xce\x91\xce\xa3");  // Greek is kept
  maps(true, "\xf0\x9f\x9a\x80moon", "\xf0\x9f\x9a\x80MOON");           // beyond the BMP

  char out[64];
  size_t used = 0;
  // Invalid UTF-8 is refused: a lone surrogate, a truncated sequence, an
  // overlong form, a stray continuation byte.
  check(!fortis::codec::AsciiToLowerCase("\xed\xa0\x80", 3, out, sizeof(out), &used), "surrogate refused");
  check(!fortis::codec::AsciiToLowerCase("\xc3", 1, out, sizeof(out), &used), "truncated sequence refused");
  check(!fortis::codec::AsciiToUpperCase("\xc0\xaf", 2, out, sizeof(out), &used), "overlong form refused");
  check(!fortis::codec::AsciiToUpperCase("a\x80", 2, out, sizeof(out), &used), "stray continuation refused");
  // The output needs the input's length plus the NUL.
  check(!fortis::codec::AsciiToUpperCase("abc", 3, out, 3, &used), "short output refused");
  check(fortis::codec::AsciiToUpperCase("abc", 3, out, 4, &used) && used == 3 && strcmp(out, "ABC") == 0,
        "exact capacity accepted");
  // The length may be omitted, and a NUL inside the input is content.
  check(fortis::codec::AsciiToLowerCase("AB", 2, out, sizeof(out), nullptr) && strcmp(out, "ab") == 0,
        "output length is optional");
  check(fortis::codec::AsciiToLowerCase("A\0B", 3, out, sizeof(out), &used) && used == 3 && memcmp(out, "a\0b", 4) == 0,
        "an embedded NUL is copied");
  // In place.
  char buffer[8] = "MiXeD";
  check(fortis::codec::AsciiToLowerCase(buffer, 5, buffer, sizeof(buffer), &used) && strcmp(buffer, "mixed") == 0,
        "in-place mapping");
  if (failures) return 1;
  puts("ascii case: ok");
  return 0;
}
