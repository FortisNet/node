#pragma once

#include <stddef.h>

// The node's date parser: the one place that turns a date string from a
// client, a provider or a news feed into a time. It reads two families of
// forms and nothing else (docs/compat-decisions.md#date-parse).
//
// 1. ISO 8601 / RFC 3339
//      YYYY-MM-DD
//      YYYY-MM-DD<sep>HH:MM[:SS[.fraction]][zone]
//    <sep> is `T`, `t` or exactly one space. The fraction has one to nine
//    digits; digits after the third (below a millisecond) are dropped, not
//    rounded. The zone is `Z`, `z`, `±HH:MM` or `±HHMM`. A date-time without
//    a zone is read as UTC, and a date alone is midnight UTC. The year has
//    exactly four digits (0000 to 9999); month, day, hour, minute and second
//    have exactly two.
//
// 2. RFC 822 / RFC 1123 / RFC 2822, as news feeds and HTTP write it
//      [Day, ]D Mon YYYY HH:MM[:SS] ZONE
//    `Day` and `Mon` are the English three-letter names in any letter case.
//    The day has one or two digits. The year has four digits, or two as
//    RFC 822 allows: 00 to 49 mean 2000 to 2049 and 50 to 99 mean 1950 to
//    1999. ZONE is required: `GMT`, `UT`, `UTC`, `Z`, `±HHMM`, or one of the
//    RFC 822 North American names EST EDT CST CDT MST MDT PST PDT (upper
//    case). Fields are separated by one or more spaces. The day name is
//    checked to be a day name, but not to be the weekday of the date: feeds
//    get it wrong, and the date is what counts.
//
// In both families the date must exist in the proleptic Gregorian calendar
// (2026-02-30 and 29 February of a common year are refused), the hour is 0
// to 23 (24:00 is refused), minute and second are 0 to 59 (a leap second
// `:60` is refused), and a zone offset is at most 23:59.
//
// Everything else is "no date": leading or trailing whitespace, a signed or
// six-digit year, `YYYY-MM`, month-name free forms ("Jan 2, 2026"), a `GMT+1`
// suffix, a parenthesised comment, a comma as the fraction mark, more than
// nine fraction digits, a numeric offset on a date without a time, military
// one-letter zones other than `Z`, and every locale form. The input is
// bytes: any non-ASCII byte or NUL makes it "no date".
//
// Ownership: reads `text[0, length)` during the call only; it need not be
// NUL-terminated. Failure: returns false and leaves `*epoch_ms` unchanged.
// Limits: no allocation, no locale, no clock, no time-zone database; runs in
// time linear in `length`. The result is whole milliseconds since
// 1970-01-01T00:00:00Z, between -62,167,305,540,000 (0000-01-01T00:00 at
// +23:59) and 253,402,387,139,999 (9999-12-31T23:59:59.999 at -23:59), all
// exactly representable in a double. Guest-safe and thread-safe.
namespace fortis::codec {

bool ParseDate(const char* text, size_t length, double* epoch_ms);

}  // namespace fortis::codec
