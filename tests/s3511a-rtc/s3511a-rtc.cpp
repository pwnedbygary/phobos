// tests/s3511a-rtc: the GBA's S-3511A real-time clock's date arithmetic and save self-healing
// (ares/component/rtc/s3511a/s3511a.cpp), and the WonderSwan cartridge's copy of the same
// algorithm (ares/ws/cartridge/rtc.cpp), against independent Gregorian calendar math.
//
// The S-3511A's month counter is BCD 0x01..0x12 (one-based), its year is BCD 0x00..0x99, and
// its hour register carries the 12-hour AM/PM flag in bit 7 (datasheet: 0 = AM, 1 = PM; the
// flag carries no meaning in 24-hour mode). The old tickSecond() indexed a 12-element
// days-in-month table by month() directly -- off by one for January..September, and reading
// past the end of the array for October (0x10), November (0x11) and December (0x12) -- and
// tested `year() && !(year() & 3)` on the BCD year byte, which excluded 2000 (a leap year)
// and misjudged 2010/2012/2018/2022/2030. Pokemon Unbound's time.rtc on the RP6 counted up
// to October 81, 2026 ("26 10 81 ..."), tripping the game's RTC error; that exact 18-byte
// save is a fixture below, and load() must now re-seed such corrupted clocks to host time.
//
// Expected dates/weekdays come from Howard Hinnant's civil-date algorithms (days from
// 1970-01-01, and back) and the full Gregorian leap rule -- nothing shared with s3511a.cpp's
// BCD arithmetic. The 1970-01-01 anchor is Thursday, tm_wday-style (Sunday = 0).
//
// usage: s3511a-rtc
#include <ares/ares.hpp>
#include <component/rtc/s3511a/s3511a.hpp>
#include <ws/ws.hpp>

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <ctime>

namespace ares {
  //node.cpp's PlatformAttach/PlatformLog reference this global; these tests never attach anything
  Platform* platform = nullptr;
}

namespace {

u32 checks = 0;
u32 failures = 0;

auto check(bool condition, const char* format, ...) -> void {
  checks++;
  if(condition) return;
  failures++;
  printf("  FAIL: ");
  va_list args;
  va_start(args, format);
  vprintf(format, args);
  va_end(args);
  printf("\n");
}

//independent Gregorian calendar math (Howard Hinnant's algorithms); days since 1970-01-01,
//negative before. Not shared with s3511a.cpp's BCD arithmetic.
auto daysFromCivil(u32 y, u32 m, u32 d) -> s64 {
  y -= m <= 2 ? 1 : 0;
  const s64 era = (y >= 0 ? y : y - 399) / 400;
  const u32 yoe = y - era * 400;
  const u32 doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const s64 doe = era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return doe - 719468;
}

struct Civil {
  u32 year, month, day;
};

auto civilFromDays(s64 z) -> Civil {
  z += 719468;
  const s64 era = (z >= 0 ? z : z - 146096) / 146097;
  const u32 doe = u32(z - era * 146097);
  const u32 yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  const u32 y = yoe + era * 400;
  const u32 doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const u32 mp = (5 * doy + 2) / 153;
  const u32 d = doy - (153 * mp + 2) / 5 + 1;
  const u32 m = mp + (mp < 10 ? 3 : -9);
  return {y + (m <= 2 ? 1 : 0), m, d};
}

//1970-01-01 was a Thursday; tm_wday convention: Sunday = 0 .. Saturday = 6
auto weekdayOf(u32 y, u32 m, u32 d) -> u32 {
  const s64 w = 4 + daysFromCivil(y, m, d);
  return u32((w % 7 + 7) % 7);
}

auto isLeap(u32 y) -> bool {
  return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
}

auto daysInMonth(u32 y, u32 m) -> u32 {
  static const u32 days[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  u32 n = days[m - 1];
  if(m == 2 && isLeap(y)) n = 29;
  return n;
}

// ---- fixtures ----

struct TestRTC : ares::S3511A {
  auto irqLevel(bool) -> void {}
};

//sets the clock to a civil date and 24-hour time; the weekday is the true Gregorian one
auto setClock(TestRTC& rtc, u32 y, u32 m, u32 d, u32 hh, u32 mi, u32 ss, u8 status) -> void {
  rtc.year()    = BCD::encode(u8(y % 100));
  rtc.month()   = BCD::encode(u8(m));
  rtc.day()     = BCD::encode(u8(d));
  rtc.weekday() = u8(weekdayOf(y, m, d));
  rtc.hour()    = BCD::encode(u8(hh));
  rtc.minute()  = BCD::encode(u8(mi));
  rtc.second()  = BCD::encode(u8(ss));
  rtc.status()  = status;
}

//12-hour mode: `hh` is 0..11 (0 is 12 o'clock); `pm` sets the hour register's bit 7
//(datasheet: 0 = AM, 1 = PM). Status 0x00: 12-hour mode, bits 0/2/4 (always read 0) clear.
auto setClock12(TestRTC& rtc, u32 y, u32 m, u32 d, u32 hh, bool pm, u32 mi, u32 ss) -> void {
  setClock(rtc, y, m, d, hh, mi, ss, 0x00);
  rtc.hour() = BCD::encode(u8(hh)) | (pm ? 0x80 : 0x00);
}

//writes a time_t into the save's 8 timestamp bytes, little-endian like n64::byte(n)
auto setTimestamp(ares::S3511A& rtc, time_t t) -> void {
  const n64 value = (n64)t;
  for(u32 n = 0; n < 8; n++) rtc.data[8 + n] = u8((value >> (8 * n)) & 0xff);
}

auto timestampOf(const ares::S3511A& rtc) -> n64 {
  n64 timestamp = 0;
  for(u32 n = 0; n < 8; n++) timestamp.byte(n) = rtc.data[8 + n];
  return timestamp;
}

//the date registers match a civil date, weekday included
auto checkDate(TestRTC& rtc, u32 y, u32 m, u32 d, const char* what) -> void {
  check(rtc.year() == BCD::encode(u8(y % 100)) && rtc.month() == BCD::encode(u8(m)) &&
        rtc.day() == BCD::encode(u8(d)) && rtc.weekday() == u8(weekdayOf(y, m, d)),
        "%s: want %04u-%02u-%02u wd %u, got %02x-%02x-%02x wd %u", what, y, m, d, weekdayOf(y, m, d),
        (u8)rtc.year(), (u8)rtc.month(), (u8)rtc.day(), (u8)rtc.weekday());
}

//true when the clock reads civil date/time `t` exactly (all seven registers)
auto clockMatches(ares::S3511A& rtc, const struct tm& t) -> bool {
  return rtc.year() == BCD::encode(u8(t.tm_year % 100)) && rtc.month() == BCD::encode(u8(t.tm_mon + 1))
      && rtc.day() == BCD::encode(u8(t.tm_mday)) && rtc.weekday() == u8(t.tm_wday)
      && rtc.hour() == BCD::encode(u8(t.tm_hour)) && rtc.minute() == BCD::encode(u8(t.tm_min))
      && rtc.second() == BCD::encode(u8(t.tm_sec));
}

// ---- 1. every month boundary of full years, 24-hour mode ----
//
// Ticks a whole year day by day from January 1 00:00:00: the date registers (with the true
// weekday) at every midnight -- so every month boundary, including Jan 28/31 -> Feb 1,
// Sep 30 -> Oct 1 (0x09 -> 0x10), Oct 31 -> Nov 1 (0x10 -> 0x11), Nov 30 -> Dec 1
// (0x11 -> 0x12) and Dec 31 -> Jan 1 (0x12 -> 0x01 with the year increment) -- and the time
// registers at noon, at 23:59:59 and at every midnight. Years chosen to trap the BCD leap
// bugs: 2000 (0x00, a leap year the old `year() &&` excluded), 2010 (0x10, not a leap year
// the old `!(year() & 3)` counted), 2012 (0x12, a leap year the old test missed), 2018
// (0x18, counted although it is not), plus plain leap/non-leap years.
auto sweepYear(u32 year) -> void {
  TestRTC rtc;
  rtc.power();
  setClock(rtc, year, 1, 1, 0, 0, 0, 0x40);
  const u32 days = isLeap(year) ? 366 : 365;
  const s64 day0 = daysFromCivil(year, 1, 1);
  char what[64];
  for(u32 d = 0; d < days; d++) {
    const Civil e = civilFromDays(day0 + s64(d));
    snprintf(what, sizeof what, "sweep %u, day %u", year, d);
    checkDate(rtc, e.year, e.month, e.day, what);
    check(rtc.hour() == 0x00 && rtc.minute() == 0x00 && rtc.second() == 0x00,
          "%s: day starts at %02x:%02x:%02x, want 00:00:00", what,
          (u8)rtc.hour(), (u8)rtc.minute(), (u8)rtc.second());
    for(u32 s = 0; s < 43200; s++) rtc.tickSecond();
    check(rtc.hour() == 0x12 && rtc.minute() == 0x00 && rtc.second() == 0x00,
          "%s: noon reads %02x:%02x:%02x, want 12:00:00", what,
          (u8)rtc.hour(), (u8)rtc.minute(), (u8)rtc.second());
    for(u32 s = 0; s < 43199; s++) rtc.tickSecond();
    check(rtc.hour() == 0x23 && rtc.minute() == 0x59 && rtc.second() == 0x59,
          "%s: 23:59:59 reads %02x:%02x:%02x", what,
          (u8)rtc.hour(), (u8)rtc.minute(), (u8)rtc.second());
    rtc.tickSecond();  //midnight into day d + 1
  }
  //after the last midnight: January 1 of the next year
  const Civil e = civilFromDays(day0 + s64(days));
  snprintf(what, sizeof what, "sweep %u, year end", year);
  checkDate(rtc, e.year, e.month, e.day, what);
}

// ---- 2. February 28 traps, one tick each ----

auto febTrap(u32 year) -> void {
  TestRTC rtc;
  rtc.power();
  setClock(rtc, year, 2, 28, 23, 59, 59, 0x40);
  rtc.tickSecond();
  char what[64];
  snprintf(what, sizeof what, "%u Feb 28 -> ?", year);
  if(isLeap(year)) checkDate(rtc, year, 2, 29, what);
  else             checkDate(rtc, year, 3, 1, what);
}

// ---- 3. year increments, including the BCD wraps ----

auto yearIncrements() -> void {
  TestRTC rtc;
  rtc.power();
  //a nibble carry inside the decade: 0x29 -> 0x30 (2029 -> 2030)
  setClock(rtc, 2029, 12, 31, 23, 59, 59, 0x40);
  rtc.tickSecond();
  checkDate(rtc, 2030, 1, 1, "2029 -> 2030");
  check(rtc.year() == 0x30, "2029 -> 2030: year byte %02x, want 0x30", (u8)rtc.year());
  //the chip's calendar ends at 2099; the BCD year wraps 0x99 -> 0x00 (as the uPD4990A's does)
  setClock(rtc, 2099, 12, 31, 23, 59, 59, 0x40);
  rtc.tickSecond();
  check(rtc.year() == 0x00, "2099 -> 2100: year byte %02x, want 0x00 (wrap)", (u8)rtc.year());
  check(rtc.month() == 0x01 && rtc.day() == 0x01 && rtc.weekday() == u8(weekdayOf(2100, 1, 1)),
        "2099 -> 2100: %02x-%02x-%02x wd %u, want 01-01-%02x wd %u", (u8)rtc.month(), (u8)rtc.day(),
        (u8)rtc.weekday(), weekdayOf(2100, 1, 1), weekdayOf(2100, 1, 1));
}

// ---- 4. 12-hour mode: the date advances at midnight only ----
//
// The hour counter wraps at both the noon and the midnight 12-hour boundary, but the
// calendar must advance only at midnight (PM -> AM, bit 7 clearing): the old code aged the
// date at both, running a 12-hour clock twice as fast through the calendar.
auto twelveHourClock() -> void {
  TestRTC rtc;
  rtc.power();
  //noon: 11:59:59 AM -> 12:00 PM; the date must NOT advance
  setClock12(rtc, 2026, 6, 15, 11, false, 59, 59);
  rtc.tickSecond();
  check(rtc.hour() == 0x80 && rtc.minute() == 0x00 && rtc.second() == 0x00,
        "noon: reads %02x:%02x:%02x, want 80:00:00 (12:00 PM, bit 7 set)",
        (u8)rtc.hour(), (u8)rtc.minute(), (u8)rtc.second());
  checkDate(rtc, 2026, 6, 15, "noon must not advance the date");
  //midnight: 11:59:59 PM -> 12:00 AM; the date must advance
  setClock12(rtc, 2026, 6, 15, 11, true, 59, 59);
  rtc.tickSecond();
  check(rtc.hour() == 0x00 && rtc.minute() == 0x00 && rtc.second() == 0x00,
        "midnight: reads %02x:%02x:%02x, want 00:00:00 (12:00 AM, bit 7 clear)",
        (u8)rtc.hour(), (u8)rtc.minute(), (u8)rtc.second());
  checkDate(rtc, 2026, 6, 16, "midnight must advance the date");
  //a full 24 hours from 12:00 PM: exactly one date advance (the old code advanced two)
  setClock12(rtc, 2026, 6, 15, 0, true, 0, 0);
  for(u32 s = 0; s < 86400; s++) rtc.tickSecond();
  check(rtc.hour() == 0x80 && rtc.minute() == 0x00 && rtc.second() == 0x00,
        "24h in 12-hour mode: reads %02x:%02x:%02x, want 80:00:00 (12:00 PM)",
        (u8)rtc.hour(), (u8)rtc.minute(), (u8)rtc.second());
  checkDate(rtc, 2026, 6, 16, "24h in 12-hour mode: exactly one date advance");
  //Dec 31 11:59:59 PM -> Jan 1 12:00 AM, year incremented
  setClock12(rtc, 2026, 12, 31, 11, true, 59, 59);
  rtc.tickSecond();
  checkDate(rtc, 2027, 1, 1, "Dec 31 -> Jan 1 in 12-hour mode");
  check(rtc.year() == 0x27, "Dec 31 -> Jan 1 in 12-hour mode: year %02x, want 0x27", (u8)rtc.year());
}

// ---- 5. the RP6 regression fixture: Pokemon Unbound's corrupted time.rtc ----
//
// The exact 18 bytes of "Pokemon - Unbound [v2.1.1.1]/time.rtc" from the RP6: month 0x10
// with day 0x81 ("October 81, 2026"), written by the old month-index bug. load() must
// re-seed it to the host's current time instead of ticking the impossible date.
auto rp6Fixture() -> void {
  const u8 corrupted[18] = {
    0x26, 0x10, 0x81, 0x00, 0x21, 0x08, 0x09, 0x40,
    0x36, 0x81, 0x28, 0x6b, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80,
  };
  TestRTC rtc;
  rtc.power();
  memcpy(rtc.data, corrupted, sizeof corrupted);
  const time_t before = time(0);
  rtc.load();
  const time_t after = time(0);
  const struct tm tmBefore = *localtime(&before);
  const struct tm tmAfter = *localtime(&after);
  check(clockMatches(rtc, tmBefore) || clockMatches(rtc, tmAfter),
        "RP6 fixture: clock %02x-%02x-%02x %02x:%02x:%02x wd %u, want the host's %02x-%02x-%02x "
        "%02x:%02x:%02x (or the second either side)",
        (u8)rtc.year(), (u8)rtc.month(), (u8)rtc.day(), (u8)rtc.hour(), (u8)rtc.minute(),
        (u8)rtc.second(), (u8)rtc.weekday(), tmAfter.tm_year % 100, tmAfter.tm_mon + 1, tmAfter.tm_mday,
        tmAfter.tm_hour, tmAfter.tm_min, tmAfter.tm_sec);
  check(rtc.status() == 0x40, "RP6 fixture: status %02x, want 0x40 (24-hour, running)", (u8)rtc.status());
  check(BCD::valid(rtc.month()) && BCD::decode(rtc.month()) >= 1 && BCD::decode(rtc.month()) <= 12,
        "RP6 fixture: month %02x, want 1..12", (u8)rtc.month());
  check(BCD::valid(rtc.day()) && BCD::decode(rtc.day()) >= 1 && BCD::decode(rtc.day()) <= 31,
        "RP6 fixture: day %02x, want 1..31", (u8)rtc.day());
  check(rtc.alarmHour() == 0x00 && rtc.alarmMinute() == 0x80,
        "RP6 fixture: alarm %02x/%02x, want 00/80 (chip defaults, as a fresh seed)",
        (u8)rtc.alarmHour(), (u8)rtc.alarmMinute());
  const n64 timestamp = timestampOf(rtc);
  check(timestamp != 0 && timestamp != (n64)-1 && timestamp >= (n64)before && timestamp <= (n64)after,
        "RP6 fixture: timestamp %lld, want the host time [%lld, %lld]", (long long)timestamp,
        (long long)before, (long long)after);
}

// ---- 6. every invalid register field re-seeds cleanly ----

struct InvalidCase {
  const char* what;
  u8 year, month, day, weekday, hour, minute, second, status;
};

auto invalidFields() -> void {
  static const InvalidCase cases[] = {
    {"month 0x00",          0x26, 0x00, 0x15, 3, 0x12, 0x34, 0x56, 0x40},
    {"month 0x13",          0x26, 0x13, 0x15, 3, 0x12, 0x34, 0x56, 0x40},
    {"day 0x00",            0x26, 0x06, 0x00, 3, 0x12, 0x34, 0x56, 0x40},
    {"day 0x32",            0x26, 0x06, 0x32, 3, 0x12, 0x34, 0x56, 0x40},
    {"Feb 29 in 2026",      0x26, 0x02, 0x29, 3, 0x12, 0x34, 0x56, 0x40},  //2026 is not a leap year
    {"Feb 30 in 2024",      0x24, 0x02, 0x30, 3, 0x12, 0x34, 0x56, 0x40},  //a leap year's Feb ends at 29
    {"day 0x81 (RP6)",      0x26, 0x10, 0x81, 0, 0x21, 0x08, 0x09, 0x40},
    {"weekday 7",           0x26, 0x06, 0x15, 7, 0x12, 0x34, 0x56, 0x40},
    {"hour 0x25 in 24h",    0x26, 0x06, 0x15, 3, 0x25, 0x34, 0x56, 0x40},
    {"hour 0x19 in 12h",    0x26, 0x06, 0x15, 3, 0x19, 0x34, 0x56, 0x00},
    {"minute 0x60",         0x26, 0x06, 0x15, 3, 0x12, 0x60, 0x56, 0x40},
    {"second 0x5F",         0x26, 0x06, 0x15, 3, 0x12, 0x34, 0x5F, 0x40},  //invalid BCD nibble
    {"second 0x85",         0x26, 0x06, 0x15, 3, 0x12, 0x34, 0x85, 0x40},  //decodes past 59
    {"year 0xAF",           0xAF, 0x06, 0x15, 3, 0x12, 0x34, 0x56, 0x40},  //invalid BCD nibble
  };
  for(const InvalidCase& c : cases) {
    TestRTC rtc;
    rtc.power();
    rtc.year() = c.year;   rtc.month() = c.month;  rtc.day() = c.day;
    rtc.weekday() = c.weekday; rtc.hour() = c.hour; rtc.minute() = c.minute;
    rtc.second() = c.second;   rtc.status() = c.status;
    setTimestamp(rtc, 1797865782);  //a recent, plausible timestamp: the date is what's invalid
    //distinctive alarm registers: a re-seed resets them to the chip defaults 0x00/0x80, so
    //their survival proves load() ticked the clock instead of re-seeding it
    rtc.alarmHour() = 0x33;
    rtc.alarmMinute() = 0x44;
    const time_t before = time(0);
    rtc.load();
    const time_t after = time(0);
    const struct tm tmBefore = *localtime(&before);
    const struct tm tmAfter = *localtime(&after);
    check(clockMatches(rtc, tmBefore) || clockMatches(rtc, tmAfter),
          "%s: clock %02x-%02x-%02x %02x:%02x:%02x wd %u, want the host's time re-seeded",
          c.what, (u8)rtc.year(), (u8)rtc.month(), (u8)rtc.day(), (u8)rtc.hour(), (u8)rtc.minute(),
          (u8)rtc.second(), (u8)rtc.weekday());
    check(rtc.status() == 0x40 && rtc.alarmHour() == 0x00 && rtc.alarmMinute() == 0x80,
          "%s: status %02x alarm %02x/%02x, want 0x40 and 00/80", c.what, (u8)rtc.status(),
          (u8)rtc.alarmHour(), (u8)rtc.alarmMinute());
    const n64 timestamp = timestampOf(rtc);
    check(timestamp >= (n64)before && timestamp <= (n64)after,
          "%s: timestamp %lld, want the host time [%lld, %lld]", c.what, (long long)timestamp,
          (long long)before, (long long)after);
  }
}

// ---- 7. a valid save ticks forward; no self-heal clobbers it ----

auto validSaveTicks() -> void {
  //A valid save from 69 days ago (October 15 when run in late December, as on the RP6) ticks
  //forward across the October/November/December boundaries: the alarm registers and the stored
  //timestamp survive (a re-seed would reset the alarms and rewrite the timestamp), and no month
  //read goes out of bounds under ASan. The chip counts BCD seconds over the saved civil time
  //and knows nothing of DST: when the window crosses a DST boundary (as October 15 -> December
  //23 does in a DST-observing zone) the result is civil(loadNow) shifted by the DST offset --
  //exactly what real hardware does -- so the expectation is the saved civil date/time advanced
  //by Δ = loadNow - saved seconds, decomposed with the independent civil arithmetic above and
  //bracketed by the seconds either side of load().
  TestRTC rtc;
  rtc.power();
  const time_t now = time(0);
  const time_t saved = now - 69 * 24 * 3600;
  const struct tm tmSaved = *localtime(&saved);
  setClock(rtc, u32(tmSaved.tm_year + 1900), u32(tmSaved.tm_mon + 1), u32(tmSaved.tm_mday),
          u32(tmSaved.tm_hour), u32(tmSaved.tm_min), u32(tmSaved.tm_sec), 0x40);
  setTimestamp(rtc, saved);
  rtc.alarmHour() = 0x33;
  rtc.alarmMinute() = 0x44;
  const n64 timestampBefore = timestampOf(rtc);
  const time_t before = time(0);
  rtc.load();
  const time_t after = time(0);
  printf("  valid save from %04d-%02d-%02d ticks 69 days forward to the host's time\n",
    tmSaved.tm_year + 1900, tmSaved.tm_mon + 1, tmSaved.tm_mday);
  const s64 savedDays = daysFromCivil(u32(tmSaved.tm_year + 1900), u32(tmSaved.tm_mon + 1),
                                      u32(tmSaved.tm_mday));
  const s64 savedSecs = s64(tmSaved.tm_hour) * 3600 + s64(tmSaved.tm_min) * 60 + tmSaved.tm_sec;
  auto matchesDelta = [&](time_t delta) -> bool {
    const s64 total = savedDays * 86400 + savedSecs + delta;
    s64 days = total / 86400;
    s64 secs = total - days * 86400;
    const Civil end = civilFromDays(days);
    return rtc.year() == BCD::encode(u8(end.year % 100)) && rtc.month() == BCD::encode(u8(end.month))
        && rtc.day() == BCD::encode(u8(end.day))
        && rtc.weekday() == u8(weekdayOf(end.year, end.month, end.day))
        && rtc.hour() == BCD::encode(u8(secs / 3600)) && rtc.minute() == BCD::encode(u8(secs / 60 % 60))
        && rtc.second() == BCD::encode(u8(secs % 60));
  };
  check(matchesDelta(before - saved) || matchesDelta(after - saved) || matchesDelta(before - saved + 1),
        "valid save: clock %02x-%02x-%02x %02x:%02x:%02x wd %u, want the saved civil time advanced "
        "by %lld seconds (host %02x-%02x-%02x)",
        (u8)rtc.year(), (u8)rtc.month(), (u8)rtc.day(), (u8)rtc.hour(), (u8)rtc.minute(),
        (u8)rtc.second(), (u8)rtc.weekday(), (long long)(after - saved),
        u8(localtime(&after)->tm_year % 100), u8(localtime(&after)->tm_mon + 1),
        u8(localtime(&after)->tm_mday));
  check(rtc.alarmHour() == 0x33 && rtc.alarmMinute() == 0x44,
        "valid save: alarm %02x/%02x clobbered, want it kept (a re-seed resets it to 00/80)",
        (u8)rtc.alarmHour(), (u8)rtc.alarmMinute());
  check(timestampOf(rtc) == timestampBefore,
        "valid save: timestamp rewritten to %lld, want it kept at %lld",
        (long long)timestampOf(rtc), (long long)timestampBefore);
  check(rtc.status() == 0x40, "valid save: status %02x, want 0x40 kept", (u8)rtc.status());
}

// ---- 8. an absurd timestamp is bounded, not spun ----

auto absurdTimestamp() -> void {
  //The 8 timestamp bytes are raw save data: a negative "saved" time (its top bit set) made
  //the old load() compute an elapsed count of ~9.2e18 seconds and spin tickSecond() ~2^64
  //times (effectively forever). The bound re-seeds such a clock promptly instead.
  TestRTC rtc;
  rtc.power();
  setClock(rtc, 2026, 10, 15, 12, 0, 0, 0x40);
  const u8 negative[8] = {0x36, 0x81, 0x28, 0x6b, 0x00, 0x00, 0x00, 0x80};  //0x800000006b288136 < 0
  for(u32 n = 0; n < 8; n++) rtc.data[8 + n] = negative[n];
  rtc.alarmHour() = 0x33;
  rtc.alarmMinute() = 0x44;
  const time_t before = time(0);
  rtc.load();  //unbounded before the fix: this spins ~2^64 ticks
  const time_t after = time(0);
  const struct tm tmBefore = *localtime(&before);
  const struct tm tmAfter = *localtime(&after);
  check(clockMatches(rtc, tmBefore) || clockMatches(rtc, tmAfter),
        "negative timestamp: clock %02x-%02x-%02x %02x:%02x:%02x wd %u, want the host's time",
        (u8)rtc.year(), (u8)rtc.month(), (u8)rtc.day(), (u8)rtc.hour(), (u8)rtc.minute(),
        (u8)rtc.second(), (u8)rtc.weekday());
  check(rtc.status() == 0x40 && rtc.alarmHour() == 0x00 && rtc.alarmMinute() == 0x80,
        "negative timestamp: status %02x alarm %02x/%02x, want 0x40 and 00/80",
        (u8)rtc.status(), (u8)rtc.alarmHour(), (u8)rtc.alarmMinute());
}

// ---- 9. the WonderSwan core's copy of the same algorithm ----
//
// ares/ws/cartridge/rtc.cpp carries its own copy of the S-3511A date algorithm (Cartridge::RTC
// over ram[0..17]); the same fixes apply there, so the same traps are checked against it.
auto wonderSwanRtc() -> void {
  using namespace ares::WonderSwan;
  Cartridge ws;
  ws.rtc.ram.allocate(18);

  auto setWsClock = [](Cartridge& ws, u32 y, u32 m, u32 d, u32 hh, bool pm, u32 mi, u32 ss,
                       u8 status) -> void {
    ws.rtc.year()    = BCD::encode(u8(y % 100));
    ws.rtc.month()   = BCD::encode(u8(m));
    ws.rtc.day()     = BCD::encode(u8(d));
    ws.rtc.weekday() = u8(weekdayOf(y, m, d));
    ws.rtc.hour()    = BCD::encode(u8(hh)) | (pm ? 0x80 : 0x00);
    ws.rtc.minute()  = BCD::encode(u8(mi));
    ws.rtc.second()  = BCD::encode(u8(ss));
    ws.rtc.status()  = status;
  };
  auto checkWsDate = [](Cartridge& ws, u32 y, u32 m, u32 d, const char* what) -> void {
    check(ws.rtc.year() == BCD::encode(u8(y % 100)) && ws.rtc.month() == BCD::encode(u8(m))
          && ws.rtc.day() == BCD::encode(u8(d)) && ws.rtc.weekday() == u8(weekdayOf(y, m, d)),
          "%s: want %04u-%02u-%02u wd %u, got %02x-%02x-%02x wd %u", what, y, m, d, weekdayOf(y, m, d),
          (u8)ws.rtc.year(), (u8)ws.rtc.month(), (u8)ws.rtc.day(), (u8)ws.rtc.weekday());
  };

  //24-hour mode: the January, February, October, November and December boundaries, the BCD
  //year wraps, and the leap-year traps
  setWsClock(ws, 2026, 1, 28, 23, false, 59, 59, 0x40);
  ws.rtc.tickSecond();
  checkWsDate(ws, 2026, 1, 29, "WS Jan 28 -> 29");
  setWsClock(ws, 2026, 2, 28, 23, false, 59, 59, 0x40);
  ws.rtc.tickSecond();
  checkWsDate(ws, 2026, 3, 1, "WS Feb 28 -> Mar 1 (2026 not a leap year)");
  setWsClock(ws, 2024, 2, 28, 23, false, 59, 59, 0x40);
  ws.rtc.tickSecond();
  checkWsDate(ws, 2024, 2, 29, "WS Feb 28 -> 29 (2024 a leap year)");
  setWsClock(ws, 2026, 10, 31, 23, false, 59, 59, 0x40);
  ws.rtc.tickSecond();
  checkWsDate(ws, 2026, 11, 1, "WS Oct 31 -> Nov 1 (0x10 -> 0x11)");
  setWsClock(ws, 2026, 11, 30, 23, false, 59, 59, 0x40);
  ws.rtc.tickSecond();
  checkWsDate(ws, 2026, 12, 1, "WS Nov 30 -> Dec 1 (0x11 -> 0x12)");
  setWsClock(ws, 2026, 12, 31, 23, false, 59, 59, 0x40);
  ws.rtc.tickSecond();
  checkWsDate(ws, 2027, 1, 1, "WS Dec 31 -> Jan 1");
  check(ws.rtc.year() == 0x27, "WS Dec 31 -> Jan 1: year %02x, want 0x27", (u8)ws.rtc.year());
  setWsClock(ws, 2099, 12, 31, 23, false, 59, 59, 0x40);
  ws.rtc.tickSecond();
  check(ws.rtc.year() == 0x00, "WS 2099 -> 2100: year %02x, want 0x00 (wrap)", (u8)ws.rtc.year());
  check(ws.rtc.month() == 0x01 && ws.rtc.day() == 0x01, "WS 2099 -> 2100: %02x-%02x, want 01-01",
        (u8)ws.rtc.month(), (u8)ws.rtc.day());
  //12-hour mode: the date advances at midnight only
  setWsClock(ws, 2026, 6, 15, 11, false, 59, 59, 0x00);
  ws.rtc.tickSecond();
  check(ws.rtc.hour() == 0x80 && ws.rtc.day() == 0x15 && ws.rtc.month() == 0x06,
        "WS noon: hour %02x day %02x month %02x, want 0x80 with the date kept",
        (u8)ws.rtc.hour(), (u8)ws.rtc.day(), (u8)ws.rtc.month());
  setWsClock(ws, 2026, 6, 15, 11, true, 59, 59, 0x00);
  ws.rtc.tickSecond();
  check(ws.rtc.hour() == 0x00, "WS midnight: hour %02x, want 0x00", (u8)ws.rtc.hour());
  checkWsDate(ws, 2026, 6, 16, "WS midnight advances the date");
  //an absurd (negative) timestamp: the bounded catch-up must not spin
  setWsClock(ws, 2026, 10, 15, 12, false, 0, 0, 0x40);
  const u8 negative[8] = {0x36, 0x81, 0x28, 0x6b, 0x00, 0x00, 0x00, 0x80};
  for(u32 n = 0; n < 8; n++) ws.rtc.ram.write(8 + n, negative[n]);
  ws.rtc.load();  //unbounded before the fix: this spins ~2^64 ticks
  check(ws.rtc.month() == 0x10 && ws.rtc.day() == 0x15,
        "WS negative timestamp: clock disturbed to %02x-%02x, want it left at 2026-10-15",
        (u8)ws.rtc.month(), (u8)ws.rtc.day());
}

}  //anonymous namespace

auto main() -> int {
  printf("s3511a-rtc: the S-3511A's date arithmetic and save self-healing, and the WonderSwan copy\n");
  printf("full-year month-boundary sweeps, 24-hour mode (2000, 2010, 2012, 2018, 2024, 2025, 2026)\n");
  for(u32 year : {2000u, 2010u, 2012u, 2018u, 2024u, 2025u, 2026u}) sweepYear(year);
  printf("February 28 traps\n");
  for(u32 year : {2000u, 2010u, 2012u, 2018u, 2024u, 2025u, 2026u}) febTrap(year);
  printf("year increments and BCD wraps\n");
  yearIncrements();
  printf("12-hour mode: midnight-only date advance\n");
  twelveHourClock();
  printf("the RP6's corrupted Pokemon Unbound time.rtc\n");
  rp6Fixture();
  printf("invalid register fields re-seed\n");
  invalidFields();
  printf("a valid save ticks forward\n");
  validSaveTicks();
  printf("an absurd timestamp is bounded\n");
  absurdTimestamp();
  printf("the WonderSwan core's copy of the algorithm\n");
  wonderSwanRtc();
  printf("%u checks, %u failures\n", checks, failures);
  return failures != 0;
}
