// The node's date parser (src/codec/date_parse.h), written as its
// specification: the forms it reads, the forms it refuses, the boundaries and
// the calendar rules. docs/compat-decisions.md#date-parse
#include "date_parse.h"

#include <stdio.h>
#include <string_view>

namespace {

int failures = 0;
size_t checks = 0;

constexpr double kMinute = 60000.0;
constexpr double kHour = 3600000.0;
constexpr double kDay = 86400000.0;
// 2026-01-02T03:04:05Z
constexpr double kBase = 1767323045000.0;

void accepts(std::string_view text, double expected) {
  ++checks;
  double actual = -1;
  if (!fortis::codec::ParseDate(text.data(), text.size(), &actual)) {
    fprintf(stderr, "FAIL: \"%.*s\" should be a date\n", static_cast<int>(text.size()), text.data());
    ++failures;
  } else if (actual != expected) {
    fprintf(stderr, "FAIL: \"%.*s\" is %.0f, expected %.0f\n", static_cast<int>(text.size()), text.data(), actual,
            expected);
    ++failures;
  }
}

void refuses(std::string_view text) {
  ++checks;
  constexpr double unchanged = 42;
  double actual = unchanged;
  if (fortis::codec::ParseDate(text.data(), text.size(), &actual) || actual != unchanged) {
    fprintf(stderr, "FAIL: \"%.*s\" should not be a date (got %.0f)\n", static_cast<int>(text.size()), text.data(),
            actual);
    ++failures;
  }
}

void IsoAccepted() {
  // A date alone is midnight UTC.
  accepts("2026-01-02", kBase - 3 * kHour - 4 * kMinute - 5000);
  accepts("1970-01-01", 0);
  // Date and time; no zone means UTC.
  accepts("2026-01-02T03:04", kBase - 5000);
  accepts("2026-01-02T03:04:05", kBase);
  accepts("2026-01-02T03:04:05Z", kBase);
  accepts("2026-01-02T03:04Z", kBase - 5000);
  // The separator is T, t or one space; the UTC mark is Z or z.
  accepts("2026-01-02t03:04:05z", kBase);
  accepts("2026-01-02 03:04:05", kBase);
  accepts("2026-01-02 03:04:05Z", kBase);
  accepts("2026-01-02 03:04", kBase - 5000);
  // One to nine fraction digits; below a millisecond is dropped, not rounded.
  accepts("2026-01-02T03:04:05.1Z", kBase + 100);
  accepts("2026-01-02T03:04:05.12Z", kBase + 120);
  accepts("2026-01-02T03:04:05.123Z", kBase + 123);
  accepts("2026-01-02T03:04:05.000Z", kBase);
  accepts("2026-01-02T03:04:05.123456Z", kBase + 123);
  accepts("2026-01-02T03:04:05.123999999Z", kBase + 123);
  accepts("2026-01-02T03:04:05.999999999", kBase + 999);
  // Offsets: ±HH:MM and ±HHMM. East of UTC is earlier in UTC.
  accepts("2026-01-02T03:04:05+01:00", kBase - kHour);
  accepts("2026-01-02T03:04:05-01:00", kBase + kHour);
  accepts("2026-01-02T03:04:05+0100", kBase - kHour);
  accepts("2026-01-02T03:04:05-0330", kBase + 3.5 * kHour);
  accepts("2026-01-02T03:04:05.5+05:30", kBase + 500 - 5.5 * kHour);
  accepts("2026-01-02T03:04+01:00", kBase - 5000 - kHour);
  accepts("2026-01-02 03:04:05+01:00", kBase - kHour);
  accepts("2026-01-02T03:04:05+00:00", kBase);
  accepts("2026-01-02T03:04:05-00:00", kBase);
  accepts("2026-01-02T03:04:05+23:59", kBase - 23 * kHour - 59 * kMinute);
  accepts("2026-01-02T03:04:05-23:59", kBase + 23 * kHour + 59 * kMinute);
}

void IsoRefused() {
  refuses("");
  refuses("2026");
  refuses("2026-01");
  refuses("2026-01-02T");
  refuses("2026-01-02T03");
  refuses("2026-01-02T03:");
  refuses("2026-01-02T03:04:");
  refuses("2026-01-02T03:04:05.");
  // Field widths are fixed.
  refuses("26-01-02");
  refuses("2026-1-02");
  refuses("2026-01-2");
  refuses("2026-01-02T3:04:05Z");
  refuses("2026-01-02T03:4:05Z");
  refuses("2026-01-02T03:04:5Z");
  refuses("20260102");
  refuses("20260102T030405Z");
  refuses("2026-01-02T0304Z");
  // No signed or six-digit years.
  refuses("+002026-01-02T03:04:05Z");
  refuses("-000001-01-01T00:00:00Z");
  refuses("-2026-01-02");
  refuses("02026-01-02");
  // A fraction needs seconds, a full stop and one to nine digits.
  refuses("2026-01-02T03:04.5Z");
  refuses("2026-01-02T03:04:05,5Z");
  refuses("2026-01-02T03:04:05.1234567890Z");
  // The separator is one character.
  refuses("2026-01-02  03:04:05");
  refuses("2026-01-02_03:04:05");
  refuses("2026-01-02\t03:04:05");
  // Zones: only Z, z and numeric offsets, directly after the time.
  refuses("2026-01-02T03:04:05 Z");
  refuses("2026-01-02T03:04:05UTC");
  refuses("2026-01-02T03:04:05 UTC");
  refuses("2026-01-02T03:04:05GMT");
  refuses("2026-01-02T03:04:05+01");
  refuses("2026-01-02T03:04:05+1:00");
  refuses("2026-01-02T03:04:05+01:0");
  refuses("2026-01-02T03:04:05+010");
  refuses("2026-01-02T03:04:05+24:00");
  refuses("2026-01-02T03:04:05+01:60");
  refuses("2026-01-02T03:04:05ZZ");
  refuses("2026-01-02T03:04:05Z+01:00");
  // A date alone takes no zone.
  refuses("2026-01-02Z");
  refuses("2026-01-02+01:00");
  // Nothing before or after.
  refuses(" 2026-01-02T03:04:05Z");
  refuses("2026-01-02T03:04:05Z ");
  refuses("2026-01-02 ");
  refuses("2026-01-02T03:04:05Z\n");
  refuses(std::string_view("2026-01-02\0", 11));
  refuses("2026-01-02\xc2\xa0");
  refuses("2026-01-02T03:04:05Z (UTC)");
  // Only ASCII digits are digits.
  refuses("\357\274\222026-01-02");
}

void Rfc822Accepted() {
  accepts("Fri, 02 Jan 2026 03:04:05 GMT", kBase);
  accepts("02 Jan 2026 03:04:05 GMT", kBase);
  accepts("Fri, 2 Jan 2026 03:04:05 GMT", kBase);
  accepts("2 Jan 2026 03:04:05 GMT", kBase);
  accepts("Fri, 02 Jan 2026 03:04 GMT", kBase - 5000);
  // Names in any letter case.
  accepts("fri, 02 jan 2026 03:04:05 GMT", kBase);
  accepts("FRI, 02 JAN 2026 03:04:05 GMT", kBase);
  // The day name must be a day name, but need not be the right one.
  accepts("Mon, 02 Jan 2026 03:04:05 GMT", kBase);
  // Zones.
  accepts("Fri, 02 Jan 2026 03:04:05 UT", kBase);
  accepts("Fri, 02 Jan 2026 03:04:05 UTC", kBase);
  accepts("Fri, 02 Jan 2026 03:04:05 Z", kBase);
  accepts("Fri, 02 Jan 2026 03:04:05 +0000", kBase);
  accepts("Fri, 02 Jan 2026 03:04:05 -0000", kBase);
  accepts("Fri, 02 Jan 2026 03:04:05 +0100", kBase - kHour);
  accepts("Fri, 02 Jan 2026 03:04:05 -0800", kBase + 8 * kHour);
  accepts("Fri, 02 Jan 2026 03:04:05 +0530", kBase - 5.5 * kHour);
  accepts("Fri, 02 Jan 2026 03:04:05 EST", kBase + 5 * kHour);
  accepts("Fri, 02 Jan 2026 03:04:05 EDT", kBase + 4 * kHour);
  accepts("Fri, 02 Jan 2026 03:04:05 CST", kBase + 6 * kHour);
  accepts("Fri, 02 Jan 2026 03:04:05 CDT", kBase + 5 * kHour);
  accepts("Fri, 02 Jan 2026 03:04:05 MST", kBase + 7 * kHour);
  accepts("Fri, 02 Jan 2026 03:04:05 MDT", kBase + 6 * kHour);
  accepts("Fri, 02 Jan 2026 03:04:05 PST", kBase + 8 * kHour);
  accepts("Fri, 02 Jan 2026 03:04:05 PDT", kBase + 7 * kHour);
  // Every month.
  accepts("01 Jan 1970 00:00:00 GMT", 0);
  accepts("01 Feb 1970 00:00:00 GMT", 31 * kDay);
  accepts("01 Mar 1970 00:00:00 GMT", 59 * kDay);
  accepts("01 Apr 1970 00:00:00 GMT", 90 * kDay);
  accepts("01 May 1970 00:00:00 GMT", 120 * kDay);
  accepts("01 Jun 1970 00:00:00 GMT", 151 * kDay);
  accepts("01 Jul 1970 00:00:00 GMT", 181 * kDay);
  accepts("01 Aug 1970 00:00:00 GMT", 212 * kDay);
  accepts("01 Sep 1970 00:00:00 GMT", 243 * kDay);
  accepts("01 Oct 1970 00:00:00 GMT", 273 * kDay);
  accepts("01 Nov 1970 00:00:00 GMT", 304 * kDay);
  accepts("01 Dec 1970 00:00:00 GMT", 334 * kDay);
  // Two-digit years: 00 to 49 are 2000 to 2049, 50 to 99 are 1950 to 1999.
  accepts("02 Jan 26 03:04:05 GMT", kBase);
  accepts("01 Jan 70 00:00:00 GMT", 0);
  accepts("01 Jan 00 00:00:00 GMT", 946684800000.0);
  accepts("31 Dec 49 23:59:59 GMT", 2524607999000.0);
  accepts("01 Jan 50 00:00:00 GMT", -631152000000.0);
  accepts("31 Dec 99 23:59:59 GMT", 946684799000.0);
  // More than one space between fields.
  accepts("Fri,  2 Jan 2026  03:04:05  GMT", kBase);
}

void Rfc822Refused() {
  // The zone is required.
  refuses("Fri, 02 Jan 2026 03:04:05");
  refuses("Fri, 02 Jan 2026 03:04:05 ");
  // Zones the node does not read.
  refuses("Fri, 02 Jan 2026 03:04:05 gmt");
  refuses("Fri, 02 Jan 2026 03:04:05 CET");
  refuses("Fri, 02 Jan 2026 03:04:05 A");
  refuses("Fri, 02 Jan 2026 03:04:05 +01:00");
  refuses("Fri, 02 Jan 2026 03:04:05 +01");
  refuses("Fri, 02 Jan 2026 03:04:05 +2400");
  refuses("Fri, 02 Jan 2026 03:04:05 +0160");
  refuses("Fri, 02 Jan 2026 03:04:05 GMT+1");
  refuses("Fri, 02 Jan 2026 03:04:05 GMT+0100");
  refuses("Fri, 02 Jan 2026 03:04:05 GMT (UTC)");
  refuses("Fri, 02 Jan 2026 03:04:05GMT");
  // Names are the English three-letter ones.
  refuses("Friday, 02 Jan 2026 03:04:05 GMT");
  refuses("Fri, 02 January 2026 03:04:05 GMT");
  refuses("Fre, 02 Jan 2026 03:04:05 GMT");
  refuses("Fri, 02 Ene 2026 03:04:05 GMT");
  refuses("Fri 02 Jan 2026 03:04:05 GMT");
  refuses("Fri,02 Jan 2026 03:04:05 GMT");
  // Field widths.
  refuses("Fri, 002 Jan 2026 03:04:05 GMT");
  refuses("Fri, 02 Jan 026 03:04:05 GMT");
  refuses("Fri, 02 Jan 02026 03:04:05 GMT");
  refuses("Fri, 02 Jan 2026 3:04:05 GMT");
  refuses("Fri, 02 Jan 2026 03:04:05.123 GMT");
  // Other orders and free forms.
  refuses("Jan 2, 2026");
  refuses("Jan 2 2026 03:04:05 GMT");
  refuses("January 2, 2026 03:04:05");
  refuses("Fri Jan 02 2026 03:04:05 GMT+0000 (Coordinated Universal Time)");
  refuses("Fri Jan  2 03:04:05 2026");
  refuses("Friday, 02-Jan-26 03:04:05 GMT");
  refuses("02-Jan-2026 03:04:05 GMT");
  refuses("1/2/2026");
  refuses("01/02/2026 03:04:05");
  refuses("2026/01/02");
  refuses("1767323045");
  refuses("1767323045000");
  refuses("now");
  // Nothing before or after.
  refuses(" Fri, 02 Jan 2026 03:04:05 GMT");
  refuses("Fri, 02 Jan 2026 03:04:05 GMT ");
  refuses("Fri, 02 Jan 2026\t03:04:05 GMT");
}

void Calendar() {
  // Month and day must exist.
  refuses("2026-00-10");
  refuses("2026-13-10");
  refuses("2026-01-00");
  refuses("2026-01-32");
  refuses("2026-02-30");
  refuses("2026-04-31");
  refuses("2026-06-31");
  refuses("2026-09-31");
  refuses("2026-11-31");
  accepts("2026-01-31", 1769817600000.0);
  accepts("2026-04-30", 1777507200000.0);
  refuses("31 Apr 2026 00:00:00 GMT");
  refuses("00 Jan 2026 00:00:00 GMT");
  refuses("30 Feb 2026 00:00:00 GMT");
  // Leap years: divisible by 4, except centuries not divisible by 400.
  accepts("2024-02-29", 1709164800000.0);
  refuses("2026-02-29");
  refuses("2025-02-29");
  accepts("2000-02-29", 951782400000.0);
  refuses("1900-02-29");
  refuses("2100-02-29");
  accepts("2400-02-29", 13574563200000.0);
  accepts("29 Feb 2024 00:00:00 GMT", 1709164800000.0);
  refuses("29 Feb 2026 00:00:00 GMT");
  // Hour 0 to 23, minute and second 0 to 59; no 24:00 and no leap second.
  accepts("2026-01-02T00:00:00Z", kBase - 3 * kHour - 4 * kMinute - 5000);
  accepts("2026-01-02T23:59:59Z", kBase + 20 * kHour + 55 * kMinute + 54000);
  refuses("2026-01-02T24:00:00Z");
  refuses("2026-01-02T24:00");
  refuses("2026-01-02T03:60:00Z");
  refuses("2026-01-02T03:04:60Z");
  refuses("2026-01-02T23:59:60Z");
  refuses("2016-12-31T23:59:60Z");
  refuses("2026-01-02T23:59:60.999+01:00");
  refuses("Fri, 02 Jan 2026 24:00:00 GMT");
  refuses("Fri, 02 Jan 2026 03:60:00 GMT");
  refuses("Sat, 31 Dec 2016 23:59:60 GMT");
  // An offset can move the time into the neighbouring day, month or year.
  accepts("2026-01-01T00:30:00+01:00", 1767223800000.0);  // 2025-12-31T23:30:00Z
  accepts("2025-12-31T23:30:00-01:00", 1767227400000.0);  // 2026-01-01T00:30:00Z
}

void Boundaries() {
  // Years 0000 to 9999.
  accepts("0000-01-01", -62167219200000.0);
  accepts("0000-01-01T00:00:00.000Z", -62167219200000.0);
  accepts("0000-02-29", -62162121600000.0);  // year 0 is a leap year
  accepts("0001-01-01T00:00:00Z", -62135596800000.0);
  accepts("1969-12-31T23:59:59.999Z", -1.0);
  accepts("1970-01-01T00:00:00.000Z", 0.0);
  accepts("9999-12-31T23:59:59.999Z", 253402300799999.0);
  accepts("9999-12-31", 253402214400000.0);
  refuses("10000-01-01");
  refuses("10000-01-01T00:00:00Z");
  // The extreme results come from the extreme offsets.
  accepts("0000-01-01T00:00+23:59", -62167305540000.0);
  accepts("9999-12-31T23:59:59.999-23:59", 253402387139999.0);
  accepts("01 Jan 0000 00:00:00 GMT", -62167219200000.0);
  accepts("31 Dec 9999 23:59:59 GMT", 253402300799000.0);
  // Bad arguments.
  double value = 42;
  ++checks;
  if (fortis::codec::ParseDate(nullptr, 0, &value) || fortis::codec::ParseDate("2026-01-02", 10, nullptr) ||
      value != 42) {
    fprintf(stderr, "FAIL: null arguments are refused\n");
    ++failures;
  }
  // Only the given range is read: no terminator is needed.
  ++checks;
  const char unterminated[] = {'2', '0', '2', '6', '-', '0', '1', '-', '0', '2', 'T', '0', '3'};
  if (!fortis::codec::ParseDate(unterminated, 10, &value) || value != kBase - 3 * kHour - 4 * kMinute - 5000) {
    fprintf(stderr, "FAIL: a length-bounded date is read\n");
    ++failures;
  }
}

}  // namespace

int main() {
  IsoAccepted();
  IsoRefused();
  Rfc822Accepted();
  Rfc822Refused();
  Calendar();
  Boundaries();
  if (failures) {
    fprintf(stderr, "%d of %zu date parser checks failed\n", failures, checks);
    return 1;
  }
  printf("date parser: %zu checks ok\n", checks);
  return 0;
}
