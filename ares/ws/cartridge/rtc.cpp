//calculate time between last play of game and current time;
//increment RTC by said amount of seconds
auto Cartridge::RTC::load() -> void {
  n64 timestamp = 0;
  for(auto n : range(8)) timestamp.byte(n) = ram.read(8 + n);
  if(!timestamp || !(timestamp + 1)) {  //new save file
    time_t t = time(0);
    struct tm tmm = *localtime(&t);
    year()        = BCD::encode(tmm.tm_year % 100);
    month()       = BCD::encode(tmm.tm_mon + 1);
    day()         = BCD::encode(tmm.tm_mday);
    weekday()     = tmm.tm_wday;
    hour()        = BCD::encode(tmm.tm_hour);
    minute()      = BCD::encode(tmm.tm_min);
    second()      = BCD::encode(tmm.tm_sec);
    status()      = 0x82;
    alarmHour()   = 0x00;
    alarmMinute() = 0x80;
    return;
  }

  if(status() & 0x15) {
    // These status bits are always 0; reset state on invalid status.
    initRegs(false);
    return;
  }

  time_t now = time(0);
  time_t saved = (time_t)timestamp;
  if(now > saved) {
    // [Phobos] Bound the catch-up, as the GBA's S3511A::load() does: the 8 timestamp bytes are
    // raw save data, so a negative or ancient "saved" time would spin ~2^64 ticks (effectively
    // forever). No legitimate WonderSwan save is more than ~30 years old (the system launched in
    // 1996); one claiming more is left at its saved date rather than ticked second by second.
    static constexpr time_t maxCatchup = time_t(60) * 60 * 24 * 365 * 31;
    if(saved < now - maxCatchup) return;
    timestamp = now - saved;
    while(timestamp--) tickSecond();
  }
}

//save time when game is unloaded
auto Cartridge::RTC::save() -> void {
  n64 timestamp = time(0);
  for(auto n : range(8)) ram.write(8 + n, timestamp.byte(n));
}

auto Cartridge::RTC::tickSecond() -> void {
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
    // 24-hour clock
    if((bcdIncrement(hour()) & 0x7F) < 0x24) return;
    hour().bit(0,5) = 0;
  } else {
    // 12-hour clock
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
  // (month() == 0x10 == 16), November (0x11) and December (0x12) -- the same bug the GBA's
  // S3511A::tickSecond() carried. A month outside 0x01..0x12 (a corrupted save)
  // falls back to 31 days; its next rollover resets it to January.
  // The S-3511A's auto calendar is exact through 2099, and the only century year in the BCD
  // year range 00..99 is 2000, itself a leap year (divisible by 400), so "decoded year
  // divisible by 4" is exactly the leap-year rule for every year this chip can hold; the old
  // `year() && !(year() & 3)` tested the BCD byte itself and misjudged 2000/2010/2012/2018.
  // daysInMonth is decimal, so the incremented BCD day is decoded for the comparison.
  u8 monthNumber = BCD::decode(month());
  u8 daysOfMonth = 31;
  if(monthNumber >= 1 && monthNumber <= 12) {
    static const u8 days[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    daysOfMonth = days[monthNumber - 1];
    if(monthNumber == 2 && (BCD::decode(year()) % 4) == 0) daysOfMonth = 29;
  }

  if(BCD::decode(bcdIncrement(day())) <= daysOfMonth) return;
  day() = 1;

  if(bcdIncrement(month()) <= 0x12) return;
  month() = 1;

  // [Phobos] Wrap the BCD year past 0x99 (the chip's calendar runs 2000..2099, as the uPD4990A's
  // does); the old code left 0xA0, an invalid BCD byte.
  if(bcdIncrement(year()) > 0x99) year() = 0;
}

auto Cartridge::RTC::checkAlarm() -> void {
  // TODO: A lot of this is vaguely informed guesswork.
  if(status() & 0x08) {
    // Per-minute edge/steady
    if(counter < 256) cpu.irqLevel(CPU::Interrupt::Cartridge, 1);
    if(status() & 0x02 && second() == 0x30 && counter == 0) cpu.irqLevel(CPU::Interrupt::Cartridge, 0);
  } else if(status() & 0x02) {
    // Selected frequency steady
    n16 duty = (counter << 1) ^ 0xFFFF;
    n16 mask = (alarmHour() | (alarmMinute() << 8));
    cpu.irqLevel(CPU::Interrupt::Cartridge, (duty & mask) != 0);
  } else if(status() & 0x20) {
    // Alarm
    if(status() & 0x40) {
      // 24-hour clock
      cpu.irqLevel(CPU::Interrupt::Cartridge, (hour() & 0x3F) == (alarmHour() & 0x3F) && (minute() & 0x7F) == (alarmMinute() & 0x7F));
    } else {
      // 12-hour clock
      cpu.irqLevel(CPU::Interrupt::Cartridge, (hour() & 0xBF) == (alarmHour() & 0xBF) && (minute() & 0x7F) == (alarmMinute() & 0x7F));
    }
  } else {
    cpu.irqLevel(CPU::Interrupt::Cartridge, 0);
  }
}

auto Cartridge::RTC::controlRead() -> n8 {
  n8 data = 0;
  data.bit(0,3) = command;
  data.bit(4)   = active;
  data.bit(7)   = ready;
  return data;
}

auto Cartridge::RTC::controlWrite(n5 data) -> void {
  command = data.bit(0,3);
  active = data.bit(4);

  if(active) switch(command & 0x0E) {
    case 0x00: { // RESET
      initRegs(true);
      active = 0;
    } break;
    case 0x02: { // ALARM_FLAG
      index = 0;
    } break;
    case 0x04: { // DATETIME
      index = 0;
    } break;
    case 0x06: { // TIME
      index = 0;
    } break;
    case 0x08: { // ALARM
      index = 0;
    } break;
    case 0x0A: { // no-op
      index = 0;
    } break;
  }

  ready = 1;
  if(active &&  command.bit(0)) fetch();
  if(active && !command.bit(0)) write(fetchedData);
}

auto Cartridge::RTC::fetch() -> void {
  n8 data = 0;

  switch(command & 0x0E) {
    case 0x02: { // STATUS
      data = status();
      status().bit(7) = 0;
      index = 1;
      active = 0;
    } break;
    case 0x04: { // DATETIME
      switch(index) {
      case 0: data = year(); break;
      case 1: data = month(); break;
      case 2: data = day(); break;
      case 3: data = weekday(); break;
      case 4: data = hour(); break;
      case 5: data = minute(); break;
      case 6: data = second(); break;
      }
      if(++index >= 7) active = 0;
    } break;
    case 0x06: { // TIME
      switch(index) {
      case 0: data = hour(); break;
      case 1: data = minute(); break;
      case 2: data = second(); break;
      }
      if(++index >= 3) active = 0;
    } break;
    case 0x08: { // ALARM
      switch(index) {
      case 0: data = alarmHour(); break;
      case 1: data = alarmMinute(); break;
      }
      if(++index >= 2) active = 0;
    } break;
    case 0x0A: { // no-op
      data = 0xFF;
      if(++index >= 2) active = 0;
    } break;
  }

  ready = 1;
  fetchedData = data;
}

auto Cartridge::RTC::read() -> n8 {
  n8 data = fetchedData;

  if(!active) ready = 0;
  if(active && command.bit(0)) fetch();

  return data;
}

auto Cartridge::RTC::write(n8 data) -> void {
  fetchedData = data;

  if(!active) ready = 0;
  if(active && !command.bit(0)) switch(command & 0x0E) {
    case 0x02: { // STATUS
      status().bit(6) = data.bit(6);
      status().bit(5) = data.bit(5);
      status().bit(3) = data.bit(3);
      status().bit(1) = data.bit(1);
      active = 0;
    } break;
    case 0x04: { // DATETIME
      switch(index) {
      case 0: year()            = data; break;
      case 1: month()           = data; break;
      case 2: day()             = data; break;
      case 3: weekday()         = data; break;
      case 4: hour()            = data; break;
      case 5: minute()          = data; break;
      case 6: second().bit(0,6) = data.bit(0,6); break;
      }
      if(++index >= 7) active = 0;
    } break;
    case 0x06: { // TIME
      switch(index) {
      case 0: hour()            = data; break;
      case 1: minute()          = data; break;
      case 2: second().bit(0,6) = data.bit(0,6); break;
      }
      if(++index >= 3) active = 0;
    } break;
    case 0x08: { // ALARM
      switch(index) {
      case 0: alarmHour()   = data; break;
      case 1: alarmMinute() = data; break;
      }
      if(++index >= 2) active = 0;
    } break;
    case 0x0A: { // no-op
      if(++index >= 2) active = 0;
    } break;
    default: {
      active = 0;
    } break;
  }
}

auto Cartridge::RTC::initRegs(bool reset) -> void {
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

auto Cartridge::RTC::power() -> void {
  Thread::create(32'768, std::bind_front(&Cartridge::RTC::main, this));
  
  command = 0;
  active = 0;
  ready = 0;
  index = 0;
  counter = 0;
  fetchedData = 0xFF;
}

auto Cartridge::RTC::reset() -> void {
  Thread::destroy();

  ram.reset();
}

auto Cartridge::RTC::main() -> void {
  if(++counter == 0) tickSecond();
  checkAlarm();
  step(1);
}

auto Cartridge::RTC::step(u32 clocks) -> void {
  Thread::step(clocks);
  synchronize(cpu);
}

