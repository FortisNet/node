// What the wallet application needs from this node, as a specification.
//
// The wallet (Flutter/Dart) reads the node's answers with Dart's own JSON and
// date parsers. Two of its checks are strict in a way that a change to this
// node's formatting could break silently:
//
//   * `value is int` is false for a JSON number written with a decimal point
//     or an exponent. Every millisecond field the wallet reads must therefore
//     be written as digits alone.
//   * `DateTime.parse` reads the ISO 8601 form this node writes, and the node
//     must read back the form the wallet sends, which is Dart's
//     `toUtc().toIso8601String()` (three or six fraction digits, `Z`).
//
// This test pins both, at the two places every route formats through: the
// number writer (price_history_batch_codec.h) and the date pair
// (provider_text.h, date_parse.h). The shape of protobuf answers is pinned
// separately by proto_wire_golden_test.
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <string>
#include "test_support.h"
#include "price_history_batch_codec.h"
#include "provider_text.h"
#include "date_parse.h"

namespace {

using fortis::codec::history_batch::OutBuffer;

std::string Number(double value) {
  char storage[64] = {};
  OutBuffer out{reinterpret_cast<uint8_t*>(storage), sizeof(storage) - 1, 0, true};
  fortis::codec::history_batch::AppendNumber(out, value);
  assert(out.ok);
  return std::string(storage, out.used);
}

std::string Integer(int64_t value) {
  char storage[64] = {};
  OutBuffer out{reinterpret_cast<uint8_t*>(storage), sizeof(storage) - 1, 0, true};
  fortis::codec::history_batch::AppendInteger(out, value);
  assert(out.ok);
  return std::string(storage, out.used);
}

// What Dart accepts as an `int`: an optional minus sign, then digits only.
bool DartInteger(const std::string& text) {
  size_t at = !text.empty() && text[0] == '-' ? 1 : 0;
  if (at == text.size()) return false;
  for (; at < text.size(); ++at)
    if (text[at] < '0' || text[at] > '9') return false;
  return true;
}

void MillisecondsAreIntegerLiterals() {
  // Every instant the wallet can meet: the epoch, the node's own era, the
  // largest value Dart's int holds exactly in a JSON double, and a negative
  // one. 1e21 and beyond would be written with an exponent, but a timestamp
  // never reaches it: the year 9999 ends at 2.5e14.
  const int64_t instants[] = {0,          1,
                              1767323045000LL,  // 2026-01-02T03:04:05Z
                              253402300799999LL,  // 9999-12-31T23:59:59.999Z
                              9007199254740991LL,  // Number.MAX_SAFE_INTEGER
                              -62135596800000LL};
  for (const int64_t instant : instants) {
    const std::string number = Number(static_cast<double>(instant));
    const std::string integer = Integer(instant);
    assert(DartInteger(number));
    assert(DartInteger(integer));
    assert(number == integer);
    assert(std::strtoll(number.c_str(), nullptr, 10) == instant);
  }
  // A price is a `num`, so a fraction is expected there; it must still be a
  // finite literal Dart can read, never NaN or Infinity text.
  for (const double price : {0.0000001, 1.0, 81382.17, 1e20, 1e21, 5e-324, 1.7976931348623157e308}) {
    const std::string number = Number(price);
    assert(number.find("NaN") == std::string::npos);
    assert(number.find("nfinity") == std::string::npos);
    // strtod, not std::stod: a subnormal result sets ERANGE, which std::stod
    // reports as an exception.
    assert(std::isfinite(std::strtod(number.c_str(), nullptr)));
    assert(std::strtod(number.c_str(), nullptr) == price);  // shortest digits that round-trip
  }
  puts("milliseconds are written as integer literals; prices are finite literals: ok");
}

void DatesRoundTripWithTheWallet() {
  char text[32] = {};
  const int64_t instants[] = {0, 1767323045123LL, 253402300799999LL};
  for (const int64_t instant : instants) {
    assert(fortis::codec::provider_text::IsoString(instant, text));
    assert(std::strlen(text) == 24);
    // YYYY-MM-DDTHH:MM:SS.sssZ, which is what DateTime.parse reads.
    for (size_t at = 0; at < 24; ++at) {
      const char expected = "0000-00-00T00:00:00.000Z"[at];
      if (expected == '0') assert(text[at] >= '0' && text[at] <= '9');
      else assert(text[at] == expected);
    }
    double parsed = 0;
    assert(fortis::codec::ParseDate(text, std::strlen(text), &parsed));
    assert(static_cast<int64_t>(parsed) == instant);
  }
  // Dart's toUtc().toIso8601String() writes three fraction digits, or six
  // when the instant has microseconds. Both must be read, to the millisecond.
  struct Case {
    const char* sent;
    int64_t epoch_ms;
  };
  const Case sent[] = {{"2026-01-02T03:04:05.123Z", 1767323045123LL},
                       {"2026-01-02T03:04:05.123456Z", 1767323045123LL},
                       {"2026-01-02T03:04:05.000Z", 1767323045000LL},
                       {"1970-01-01T00:00:00.000Z", 0}};
  for (const Case& one : sent) {
    double parsed = 0;
    assert(fortis::codec::ParseDate(one.sent, std::strlen(one.sent), &parsed));
    assert(static_cast<int64_t>(parsed) == one.epoch_ms);
  }
  puts("dates out are ISO 8601 to the millisecond, and the wallet's dates are read back: ok");
}

}  // namespace

int main() try {
  MillisecondsAreIntegerLiterals();
  DatesRoundTripWithTheWallet();
  puts("wallet contract passed");
  return 0;
} catch (...) {
  return fortis::test::ReportException();
}
