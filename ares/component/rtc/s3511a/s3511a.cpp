#include <android/log.h>
#include <ares/ares.hpp>
#include "s3511a.hpp"

namespace ares {

#include "serialization.cpp"

namespace {

// [Phobos] Days in `month` (1..12) of BCD `year`. The S-3511A's auto calendar is exact through
// 2099 (datasheet: the year data "links together with the auto calender feature till 2,099"),
// and the only century year in the BCD year range 00..99 is 2000, itself a leap year (divisible
// by 400), so "decoded year divisible by 4" is exactly the leap-year rule for every year this
// chip can hold. The old tickSecond() tested `year() && !(year() & 3)` on the BCD byte itself:
// it excluded 0x00 (2000, a leap year), counted 0x10 (2010), 0x18 (2018) and 0x30 (2030) as
// leap years, and missed 0x12 (2012) and 0x22 (2022).
auto daysInMonth(n8 year, n8 month) -> u8 {
  static const u8 days[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  u8 daysOfMonth = days[month - 1];
  if(month == 2 && (BCD::decode(year) % 4) == 0) daysOfMonth = 29;
  return daysOfMonth;
}

// [Phobos] True when every date/time register holds a value the S-3511A itself could have
// produced: valid BCD nibbles in year/month/day/minute/second, an hour valid for the clock
// mode (bit 7 of the hour register is the 12-hour AM/PM flag -- datasheet: 0 = AM, 1 = PM --
// and carries no meaning in 24-hour mode), month 1..12, day within that month's length, and
// weekday 0..6 (a septenary counter, binary not BCD). Existing time.rtc files can hold
// anything -- the off-by-one month bug in tickSecond() counted Pokemon Unbound's clock up to
// October 81, 2026 on the RP6 -- so load() re-seeds an invalid clock to the host time instead
// of ticking a date that cannot be trusted.
auto isValidDateTime(S3511A& rtc) -> bool {
  if(!BCD::valid(rtc.year())) return false;

  u8 monthNumber = BCD::decode(rtc.month());
  if(!BCD::valid(rtc.month()) || monthNumber < 1 || monthNumber > 12) return false;

  u8 dayNumber = BCD::decode(rtc.day());
  if(!BCD::valid(rtc.day()) || dayNumber < 1 || dayNumber > daysInMonth(rtc.year(), monthNumber)) return false;

  if(rtc.weekday() > 6) return false;

  //bit 7: the AM/PM flag in 12-hour mode, no meaning in 24-hour mode
  u8 hourByte = rtc.hour() & 0x7F;
  if(!BCD::valid(hourByte)) return false;
  u8 hourNumber = BCD::decode(hourByte);
  if(rtc.status() & 0x40) {
    if(hourNumber > 23) return false;  //24-hour: 00..23
  } else {
    if(hourNumber > 11) return false;  //12-hour: 00..11 (00 is 12 o'clock)
  }

  if(!BCD::valid(rtc.minute()) || BCD::decode(rtc.minute()) > 59) return false;
  if(!BCD::valid(rtc.second()) || BCD::decode(rtc.second()) > 59) return false;

  return true;
}

}

//calculate time between last play of game and current time;
//increment RTC by said amount of seconds
auto S3511A::load() -> void {
  n64 timestamp = 0;
  for(auto n : range(8)) timestamp.byte(n) = data[8 + n];
  if(!timestamp || !(timestamp + 1)) return seedCurrentTime();  //new save file

  if(status() & 0x15) {
    //these status bits are always 0; reset state on invalid status.
    initRegs(false);
    return;
  }

  // [Phobos] Self-heal a corrupted clock before ticking it: saves written by the old
  // off-by-one month bug in tickSecond() (or by a damaged file) can hold fields no real clock
  // could produce -- Pokemon Unbound's time.rtc on the RP6 counted up to October 81, 2026.
  // Re-seed those to the host time (save.flash is untouched; only the RTC registers and the
  // stored timestamp change).
  if(!isValidDateTime(*this)) return seedCurrentTime();

  time_t now = time(0);
  time_t saved = (time_t)timestamp;
  if(now > saved) {
    // [Phobos] Bound the catch-up: the 8 timestamp bytes are raw save data, so a damaged save
    // can claim centuries of elapsed time -- or, its top bit set, a negative "saved" time whose
    // elapsed count would spin ~2^64 ticks (tickSecond() measures ~2 ns, so even 50 years of
    // ticks is seconds; 9e18 seconds is not). No legitimate GBA save is more than ~26 years old
    // (the system launched in 2001); one claiming more is re-seeded to the host time instead of
    // ticked second by second -- a consistent save inside the bound ticks to exactly the host
    // time either way, and the re-seed check below replaces any clock left behind the host year.
    static constexpr time_t maxCatchup = time_t(60) * 60 * 24 * 365 * 27;
    if(saved < now - maxCatchup) return seedCurrentTime();
    timestamp = now - saved;
    while(timestamp--) tickSecond();
  }

  // [Phobos] Legacy saves created before host-seeding (fe5714eec) tick forward
  // from the 2000 epoch (initRegs year=0) and never reach the host year, so the
  // in-game clock stays stuck in the past. If the RTC year is BEHIND the host
  // year, re-seed to the current host time (a future-dated clock is the game's
  // deliberate choice — left alone). seedCurrentTime() also updates the stored
  // timestamp so the re-seed sticks on the next boot.
  struct tm* lt = localtime(&now);
  if(lt && BCD::decode(year()) < BCD::decode(BCD::encode(u8(lt->tm_year % 100)))) {
    seedCurrentTime();
  }
}

// [Phobos] Seed a fresh GBA RTC with the current host wall-clock time in BCD.
// On real hardware the S3511A ships pre-set from the factory; ares' initRegs()
// starts it at the 2000 epoch (year=0, 01/01 00:00:00), so time-based games
// (Pokemon R/S/E/Unbound berries, clock) read 01/01/2000 and never match the
// host. Only called for a brand-new save (no timestamp); existing saves keep
// their clock (load() ticks it forward by the elapsed real time). The seed
// timestamp is written to data[8..15] so the NEXT load()'s elapsed-time tick
// works (a zero timestamp would re-enter the new-save branch and reset again).
auto S3511A::seedCurrentTime() -> void {
  time_t t = time(0);
  struct tm* lt = localtime(&t);
  if(!lt) return initRegs(false);
  year()     = BCD::encode(u8(lt->tm_year % 100));  //year (0-99)
  month()    = BCD::encode(u8(lt->tm_mon + 1));     //month (1-12)
  day()      = BCD::encode(u8(lt->tm_mday));        //day (1-31)
  weekday()  = lt->tm_wday;                          //0-6, binary (matches tickSecond)
  hour()     = BCD::encode(u8(lt->tm_hour));        //hour (0-23, 24h mode)
  minute()   = BCD::encode(u8(lt->tm_min));         //minute (0-59)
  second()   = BCD::encode(u8(lt->tm_sec));         //second (0-59)
  // Status 0x40 = 24-hour clock, HALT CLEARED (running). initRegs() uses 0x82
  // (HALT set) for a game-visible "chip reset", and Pokemon's SII driver
  // treats a halted RTC as unset — it then WRITES 2000-01-01 00:00:00 into the
  // DATETIME registers and clears HALT, wiping any seed (observed on-device:
  // status 0x40 + 2000-era clock after boot). A running, valid clock is read,
  // not overwritten, so the host time survives.
  status()   = 0x40;
  alarmHour()   = 0x00;
  alarmMinute() = 0x80; //match initRegs(false)
  n64 timestamp = (n64)t;
  for(auto n : range(8)) data[8 + n] = timestamp.byte(n);
  __android_log_print(ANDROID_LOG_WARN, "PhobosRTC",
    "S3511A seed: %02x %02x %02x %02x %02x %02x | ts=%08llx",
    year(), month(), day(), hour(), minute(), second(), (unsigned long long)timestamp);
}

//save time when game is unloaded
auto S3511A::save() -> void {
  n64 timestamp = time(0);
  for(auto n : range(8)) data[8 + n] = timestamp.byte(n);
}

auto S3511A::power() -> void {
  cs = 0;
  sio = 0;
  sck = 0;
  inBuffer = 0;
  outBuffer = 0;
  shift = 0;
  index = 0;
  rwSelect = 0;
  regSelect = 0;
  cmdLatched = 0;
  counter = 0;
}

auto S3511A::tickSecond() -> void {
  static auto bcdIncrement = [](n8& data) -> n8 {
    if ((data & 0x0F) >= 0x09) {
      data = (data & 0xF0) + 0x10;
    } else {
      data++;
    }
    return data;
  };

  if(bcdIncrement(second()) < 0x60) return;
  second() = 0;

  if(bcdIncrement(minute()) < 0x60) return;
  minute() = 0;

  if(status() & 0x40) {
    //24-hour clock
    if((bcdIncrement(hour()) & 0x7F) < 0x24) return;
    hour().bit(0,5) = 0;
  } else {
    //12-hour clock
    if((bcdIncrement(hour()) & 0x7F) < 0x12) return;
    hour().bit(0,5) = 0;
    hour().bit(7) ^= 1;
    // [Phobos] The hour counter wraps at both the noon and the midnight 12-hour boundary, but
    // the calendar advances only at midnight (PM -> AM, bit 7 clearing to 0): noon (AM -> PM)
    // must not advance the day. The old code aged the date at both, running a 12-hour clock
    // twice as fast through the calendar.
    if(hour().bit(7)) return;
  }

  weekday() += 1;
  weekday() %= 7;

  // [Phobos] month() is BCD 0x01..0x12 -- one-based, not a zero-based index: decode it before
  // indexing the days-in-month table. The old code indexed bcdDaysInMonth[month()] directly,
  // which was off by one for January..September (January cut to February's 28 days, February
  // run to March's 31, ...) and read past the end of the 12-element array for October
  // (month() == 0x10 == 16), November (0x11) and December (0x12) -- Pokemon Unbound's time.rtc
  // on the RP6 counted up to October 81, 2026. A month outside 0x01..0x12 (a corrupted save)
  // falls back to 31 days; its next rollover resets it to January. daysInMonth() is decimal,
  // so the incremented BCD day is decoded for the comparison.
  u8 monthNumber = BCD::decode(month());
  u8 daysOfMonth = (monthNumber >= 1 && monthNumber <= 12) ? daysInMonth(year(), monthNumber) : 31;

  if(BCD::decode(bcdIncrement(day())) <= daysOfMonth) return;
  day() = 1;

  if(bcdIncrement(month()) <= 0x12) return;
  month() = 1;

  // [Phobos] Wrap the BCD year past 0x99 (the chip's calendar runs 2000..2099, as the uPD4990A's
  // does); the old code left 0xA0, an invalid BCD byte.
  if(bcdIncrement(year()) > 0x99) year() = 0;
}

auto S3511A::checkAlarm() -> void {
  //todo: a lot of this is vaguely informed guesswork.
  if(status() & 0x08) {
    //per-minute edge/steady
    if(counter < 256) irqLevel(1);
    if(status() & 0x02 && second() == 0x30 && counter == 0) irqLevel(0);
  } else if(status() & 0x02) {
    //selected frequency steady
    n16 duty = (counter << 1) ^ 0xFFFF;
    n16 mask = (alarmHour() | (alarmMinute() << 8));
    irqLevel((duty & mask) != 0);
  } else if(status() & 0x20) {
    //alarm
    if(status() & 0x40) {
      //24-hour clock
      irqLevel((hour() & 0x3F) == (alarmHour() & 0x3F) && (minute() & 0x7F) == (alarmMinute() & 0x7F));
    } else {
      //12-hour clock
      irqLevel((hour() & 0xBF) == (alarmHour() & 0xBF) && (minute() & 0x7F) == (alarmMinute() & 0x7F));
    }
  } else {
    irqLevel(0);
  }
}

auto S3511A::readSIO() -> n1 {
  return sio | ~rwSelect | ~cs;
}

auto S3511A::writeCS(n1 data) -> void {
  n1 csPrev = cs;
  cs = data;

  //clear command status on falling edge
  if(csPrev == 1 && cs == 0) {
    inBuffer = 0x00;
    shift = 0;
    index = 0;
    rwSelect = 0;
    cmdLatched = 0;
  }
}

auto S3511A::writeSIO(n1 data) -> void {
  sio = data;
}

auto S3511A::writeSCK(n1 data) -> void {
  n1 sckPrev = sck | ~cs;
  sck = data;

  //only read SIO data if CS is raised
  if(!cs) return;

  //process command and output data on falling edge of SCK
  if(sckPrev == 1 && sck == 0) {
    if(!cmdLatched && shift == 0) writeCommand();
    if(cmdLatched && rwSelect == 1 && shift == 0) readRegister();
    sio = outBuffer.bit(shift);
  }

  //sample RTC command data on rising edge of SCK
  if(sckPrev == 0 && sck == 1) {
    //add bit into input buffer
    inBuffer.bit(shift) = sio;
    shift++;
    if(cmdLatched && rwSelect == 0 && shift == 0) writeRegister();
  }
}

auto S3511A::writeCommand() -> void {
  n4 magic = inBuffer >> 4;
  n4 cmd = inBuffer;
  if(magic != 0b0110) {
    //flip bit order of command
    magic = cmd;
    cmd.bit(0) = inBuffer.bit(7);
    cmd.bit(1) = inBuffer.bit(6);
    cmd.bit(2) = inBuffer.bit(5);
    cmd.bit(3) = inBuffer.bit(4);
  }
  if(magic != 0b0110) return;  //invalid command
  rwSelect = cmd;
  regSelect = cmd >> 1;
  cmdLatched = 1;

  //process any registers that have an effect on write without a payload
  if(rwSelect == 1) return;
  switch(regSelect) {
  case 0:
    //RESET
    initRegs(true);
    break;
  default:
    break;
  }
}

auto S3511A::readRegister() -> void {
  switch(regSelect) {
  case 1:
    //STATUS
    outBuffer = status();
    break;
  case 2: {
    //DATETIME
    switch(index) {
    case 0:  outBuffer = year();    index++; break;
    case 1:  outBuffer = month();   index++; break;
    case 2:  outBuffer = day();     index++; break;
    case 3:  outBuffer = weekday(); index++; break;
    case 4:  outBuffer = hour();    index++; break;
    case 5:  outBuffer = minute();  index++; break;
    default: outBuffer = second();           break;
    }
    break;
  }
  case 3: {
    //TIME
    switch(index) {
    case 0:  outBuffer = hour();   index++; break;
    case 1:  outBuffer = minute(); index++; break;
    default: outBuffer = second();          break;
    }
    break;
  }
  case 4: {
    //ALARM
    switch(index) {
    case 0:  outBuffer = alarmHour();   index++; break;
    default: outBuffer = alarmMinute();          break;
    }
  }
  default:
    outBuffer = 0xff;
    break;
  }
}

auto S3511A::writeRegister() -> void {
  switch(regSelect) {
  case 1:
    //STATUS
    status().bit(1)  = inBuffer.bit(1);
    status().bit(3)  = inBuffer.bit(3);
    status().bit(5)  = inBuffer.bit(5);
    status().bit(6)  = inBuffer.bit(6);
    status().bit(7) &= inBuffer.bit(7);
    break;
  case 2: {
    //DATETIME
    switch(index) {
    case 0:  year()             = inBuffer; index++; break;
    case 1:  month()            = inBuffer; index++; break;
    case 2:  day()              = inBuffer; index++; break;
    case 3:  weekday()          = inBuffer; index++; break;
    case 4:  hour()             = inBuffer; index++; break;
    case 5:  minute()           = inBuffer; index++; break;
    default: second().bit(0,6)  = inBuffer.bit(0,6); break;
    }
    break;
  }
  case 3: {
    //TIME
    switch(index) {
    case 0:  hour()             = inBuffer; index++; break;
    case 1:  minute()           = inBuffer; index++; break;
    default: second().bit(0,6)  = inBuffer.bit(0,6); break;
    }
    break;
  }
  case 4: {
    //ALARM
    switch(index) {
    case 0:  alarmHour()   = inBuffer; index++; break;
    default: alarmMinute() = inBuffer;          break;
    }
  }
  default:
    break;
  }
}

auto S3511A::initRegs(bool reset) -> void {
  year() = 0;
  month() = 1;
  day() = 1;
  weekday() = 0;
  hour() = 0;
  minute() = 0;
  second() = 0;
  status() = reset ? 0x00 : 0x82;
  alarmHour() = 0x00;
  alarmMinute() = reset ? 0x00 : 0x80;
}

}
