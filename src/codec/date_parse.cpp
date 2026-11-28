#include "date_parse.h"

#include <stdint.h>

namespace fortis::codec {
namespace {

struct Cursor {
  const char* text;
  size_t length;
  size_t position = 0;

  bool AtEnd() const { return position == length; }
  char Peek() const { return position < length ? text[position] : '\0'; }
  bool Take(char expected) {
    if (position == length || text[position] != expected) return false;
    ++position;
    return true;
  }
  // Exactly `count` decimal digits.
  bool Digits(size_t count, int* value) {
    if (length - position < count) return false;
    int result = 0;
    for (size_t i = 0; i < count; ++i) {
      const char c = text[position + i];
      if (c < '0' || c > '9') return false;
      result = result * 10 + (c - '0');
    }
    position += count;
    *value = result;
    return true;
  }
  // How many decimal digits follow.
  size_t DigitRun() const {
    size_t end = position;
    while (end < length && text[end] >= '0' && text[end] <= '9') ++end;
    return end - position;
  }
  // One or more spaces.
  bool Spaces() {
    if (!Take(' ')) return false;
    while (Take(' ')) {}
    return true;
  }
  // Three letters matching one entry of `names` (each three lower-case
  // letters), in any letter case. Returns the entry's index, or -1.
  int Name(const char* names, int count) {
    if (length - position < 3) return -1;
    char lowered[3];
    for (size_t i = 0; i < 3; ++i) {
      const char c = text[position + i];
      if (c >= 'A' && c <= 'Z') lowered[i] = static_cast<char>(c + 0x20);
      else if (c >= 'a' && c <= 'z') lowered[i] = c;
      else return -1;
    }
    for (int index = 0; index < count; ++index) {
      const char* name = names + index * 3;
      if (name[0] == lowered[0] && name[1] == lowered[1] && name[2] == lowered[2]) {
        position += 3;
        return index;
      }
    }
    return -1;
  }
};

struct Fields {
  int year = 0, month = 1, day = 1;
  int hour = 0, minute = 0, second = 0, millisecond = 0;
  int offset_minutes = 0;  // east of UTC
};

bool leap_year(int year) { return year % 4 == 0 && (year % 100 != 0 || year % 400 == 0); }

int days_in_month(int year, int month) {
  static constexpr int kDays[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  return month == 2 && leap_year(year) ? 29 : kDays[month - 1];
}

// Days from 1970-01-01 to a proleptic Gregorian date (year >= 0).
int64_t days_from_civil(int year, int month, int day) {
  const int64_t y = month <= 2 ? year - 1 : year;
  const int64_t era = (y >= 0 ? y : y - 399) / 400;
  const int64_t year_of_era = y - era * 400;
  const int64_t day_of_year = (153 * (month > 2 ? month - 3 : month + 9) + 2) / 5 + day - 1;
  const int64_t day_of_era = year_of_era * 365 + year_of_era / 4 - year_of_era / 100 + day_of_year;
  return era * 146097 + day_of_era - 719468;
}

bool to_epoch_ms(const Fields& f, double* epoch_ms) {
  if (f.month < 1 || f.month > 12 || f.day < 1 || f.day > days_in_month(f.year, f.month)) return false;
  if (f.hour > 23 || f.minute > 59 || f.second > 59) return false;
  const int64_t seconds = days_from_civil(f.year, f.month, f.day) * 86400 + f.hour * 3600 + f.minute * 60 + f.second -
                          static_cast<int64_t>(f.offset_minutes) * 60;
  *epoch_ms = static_cast<double>(seconds * 1000 + f.millisecond);
  return true;
}

// HH:MM[:SS], and [.fraction] when `fraction` is allowed.
bool clock_time(Cursor* c, Fields* f, bool fraction) {
  if (!c->Digits(2, &f->hour) || !c->Take(':') || !c->Digits(2, &f->minute)) return false;
  if (!c->Take(':')) return true;
  if (!c->Digits(2, &f->second)) return false;
  if (!fraction || !c->Take('.')) return true;
  const size_t digits = c->DigitRun();
  if (digits < 1 || digits > 9) return false;
  int scale = 100;
  for (size_t i = 0; i < digits; ++i, scale /= 10) f->millisecond += (c->text[c->position + i] - '0') * scale;
  c->position += digits;
  return true;
}

// ±HH:MM or ±HHMM (`colon` says whether the first form is allowed too).
bool numeric_offset(Cursor* c, Fields* f, bool colon) {
  const char sign = c->Peek();
  if (sign != '+' && sign != '-') return false;
  ++c->position;
  int hours = 0, minutes = 0;
  if (!c->Digits(2, &hours)) return false;
  if (colon) c->Take(':');
  if (!c->Digits(2, &minutes) || hours > 23 || minutes > 59) return false;
  f->offset_minutes = (sign == '-' ? -1 : 1) * (hours * 60 + minutes);
  return true;
}

bool iso_8601(Cursor c, double* epoch_ms) {
  Fields f;
  if (!c.Digits(4, &f.year) || !c.Take('-') || !c.Digits(2, &f.month) || !c.Take('-') || !c.Digits(2, &f.day))
    return false;
  if (c.AtEnd()) return to_epoch_ms(f, epoch_ms);
  if (!c.Take('T') && !c.Take('t') && !c.Take(' ')) return false;
  if (!clock_time(&c, &f, true)) return false;
  if (!c.AtEnd() && !c.Take('Z') && !c.Take('z') && !numeric_offset(&c, &f, true)) return false;
  return c.AtEnd() && to_epoch_ms(f, epoch_ms);
}

bool rfc_822(Cursor c, double* epoch_ms) {
  Fields f;
  if (c.Peek() < '0' || c.Peek() > '9') {
    if (c.Name("sunmontuewedthufrisat", 7) < 0 || !c.Take(',') || !c.Spaces()) return false;
  }
  const size_t day_digits = c.DigitRun();
  if (day_digits < 1 || day_digits > 2 || !c.Digits(day_digits, &f.day) || !c.Spaces()) return false;
  const int month = c.Name("janfebmaraprmayjunjulaugsepoctnovdec", 12);
  if (month < 0 || !c.Spaces()) return false;
  f.month = month + 1;
  const size_t year_digits = c.DigitRun();
  if ((year_digits != 2 && year_digits != 4) || !c.Digits(year_digits, &f.year) || !c.Spaces()) return false;
  if (year_digits == 2) f.year += f.year < 50 ? 2000 : 1900;
  if (!clock_time(&c, &f, false) || !c.Spaces()) return false;
  struct Zone {
    const char* name;
    size_t length;
    int offset_minutes;
  };
  static constexpr Zone kZones[] = {
      {"GMT", 3, 0},    {"UTC", 3, 0},    {"UT", 2, 0},     {"Z", 1, 0},      {"EST", 3, -300}, {"EDT", 3, -240},
      {"CST", 3, -360}, {"CDT", 3, -300}, {"MST", 3, -420}, {"MDT", 3, -360}, {"PST", 3, -480}, {"PDT", 3, -420},
  };
  if (c.Peek() == '+' || c.Peek() == '-') {
    if (!numeric_offset(&c, &f, false)) return false;
  } else {
    const size_t rest = c.length - c.position;
    bool found = false;
    for (const Zone& zone : kZones) {
      if (zone.length != rest) continue;
      found = true;
      for (size_t i = 0; i < rest; ++i) found = found && c.text[c.position + i] == zone.name[i];
      if (!found) continue;
      f.offset_minutes = zone.offset_minutes;
      c.position = c.length;
      break;
    }
    if (!found) return false;
  }
  return c.AtEnd() && to_epoch_ms(f, epoch_ms);
}

}  // namespace

bool ParseDate(const char* text, size_t length, double* epoch_ms) {
  if (!text || !epoch_ms || length == 0) return false;
  double result = 0;
  if (!iso_8601(Cursor{text, length}, &result) && !rfc_822(Cursor{text, length}, &result)) return false;
  *epoch_ms = result;
  return true;
}

}  // namespace fortis::codec
