  static std::atomic<s32> dualShockSensitivitySetting{133};
  static std::atomic<s32> dualShockDeadzoneSetting{0};
  static std::atomic<bool> dualShockAnalogInDigitalSetting{true};

  std::atomic<void(*)()> dualShockPollHook{nullptr};

  auto configureDualShock(s32 sensitivityPercent, s32 deadzonePercent, bool analogInDigitalMode) -> void {
    dualShockSensitivitySetting.store(std::clamp(sensitivityPercent, 100, 150), std::memory_order_relaxed);
    dualShockDeadzoneSetting.store(std::clamp(deadzonePercent, 0, 30), std::memory_order_relaxed);
    dualShockAnalogInDigitalSetting.store(analogInDigitalMode, std::memory_order_relaxed);
  }

  auto dualShockSensitivity() -> s32 {
    return dualShockSensitivitySetting.load(std::memory_order_relaxed);
  }

  auto dualShockDeadzone() -> s32 {
    return dualShockDeadzoneSetting.load(std::memory_order_relaxed);
  }

  auto dualShockAnalogInDigitalMode() -> bool {
    return dualShockAnalogInDigitalSetting.load(std::memory_order_relaxed);
  }

  auto dualShockAxisNormalized(s64 raw, s32 sensitivityPercent, s32 deadzonePercent) -> f64 {
    f64 value = (f64)raw / 32767.0;
    value = std::clamp(value, -1.0, 1.0);
    const f64 deadzone = (f64)std::clamp(deadzonePercent, 0, 30) / 100.0;
    if(deadzone > 0.0) {
      const f64 magnitude = std::abs(value);
      if(magnitude <= deadzone) value = 0.0;
      else value = std::copysign((magnitude - deadzone) / (1.0 - deadzone), value);
    }
    const f64 sensitivity = (f64)std::clamp(sensitivityPercent, 100, 150) / 100.0;
    return std::clamp(value * sensitivity, -1.0, 1.0);
  }

  auto dualShockAxisByte(s64 raw, s32 sensitivityPercent, s32 deadzonePercent) -> u8 {
    const f64 value = dualShockAxisNormalized(raw, sensitivityPercent, deadzonePercent);
    const s64 byte = (s64)::llround(value * 127.5 + 127.5);
    return (u8)std::clamp<s64>(byte, 0, 255);
  }

DualShock::DualShock(Node::Port parent) {
  node = parent->append<Node::Peripheral>("DualShock");

  axis = node->append<Node::Input::Axis>("Axis");

  lx       = node->append<Node::Input::Axis  >("L-Stick X");
  ly       = node->append<Node::Input::Axis  >("L-Stick Y");
  rx       = node->append<Node::Input::Axis  >("R-Stick X");
  ry       = node->append<Node::Input::Axis  >("R-Stick Y");
  up       = node->append<Node::Input::Button>("Up");
  down     = node->append<Node::Input::Button>("Down");
  left     = node->append<Node::Input::Button>("Left");
  right    = node->append<Node::Input::Button>("Right");
  cross    = node->append<Node::Input::Button>("Cross");
  circle   = node->append<Node::Input::Button>("Circle");
  square   = node->append<Node::Input::Button>("Square");
  triangle = node->append<Node::Input::Button>("Triangle");
  l1       = node->append<Node::Input::Button>("L1");
  l2       = node->append<Node::Input::Button>("L2");
  l3       = node->append<Node::Input::Button>("L3");
  r1       = node->append<Node::Input::Button>("R1");
  r2       = node->append<Node::Input::Button>("R2");
  r3       = node->append<Node::Input::Button>("R3");
  select   = node->append<Node::Input::Button>("Select");
  start    = node->append<Node::Input::Button>("Start");
  mode     = node->append<Node::Input::Button>("Mode");
  rumble   = node->append<Node::Input::Rumble>("Rumble");

  power(false);
}

auto DualShock::power(bool reset) -> void {
  if(reset) return;
  this->reset();
  analogMode = 0;
  newRumbleMode = 0;
  configMode = 0;
  modeLocked = modePressed = false;
  watchdogEnabled = false;
  watchdogRemaining = 0;
  statusByte = 0x5a;
  command = commandStep = 0;
  for(auto& value : rumbleConfig) value = 0xff;
  inputData.clear();
  rumble->setValues(0, 0);
}

auto DualShock::toggleMode() -> void {
  if(modeLocked) return;
  if(newRumbleMode) statusByte = 0;
  analogMode ^= 1;
  configMode = 0;
  for(auto& value : rumbleConfig) value = 0xff;
  rumble->setValues(0, 0);
  platform->input(rumble);
}

auto DualShock::pollMode() -> void {
  platform->input(mode);
  bool pressed = mode->value();
  if(pressed && !modePressed) toggleMode();
  modePressed = pressed;
}

auto DualShock::selectChanged(bool selected) -> void {
  reset();
  if(selected && watchdogEnabled) watchdogRemaining = system.frequency() * 5 / 2;
}

auto DualShock::step(u32 clocks) -> void {
  if(!watchdogRemaining) return;
  watchdogRemaining -= min(watchdogRemaining, clocks);
  if(watchdogRemaining) return;
  bool pressed = modePressed;
  power(false);
  modePressed = pressed;
  newRumbleMode = 1;
  platform->input(rumble);
}

auto DualShock::reset() -> void {
  state = State::Idle;
  _active = false;
  outputData.clear();
  analogMode = 1;
  configMode = 0;
  inputData.clear();
  command = commandStep = 0;
}

auto DualShock::serialize(serializer& s) -> void {
  s(state);
  s(analogMode);
  s(newRumbleMode);
  s(configMode);
  s(modeLocked);
  s(modePressed);
  s(watchdogEnabled);
  s(watchdogRemaining);
  s(statusByte);
  s(command);
  s(commandStep);
  s(rumbleConfig);
  s(_active);
  auto queue = [&](auto& values) {
    u8 count = values.size();
    s(count);
    if(s.reading()) values.clear();
    for(u32 index : range(8)) {
      u8 value = s.writing() && index < values.size() ? (u8)values[index] : 0;
      s(value);
      if(s.reading() && index < count) values.push_back(value);
    }
  };
  queue(outputData);
  queue(inputData);
}

auto DualShock::acknowledge() -> u32 {
  return state != State::Idle ? 338 : 0;
}

auto DualShock::toggleAnalogMode() -> bool {
  setAnalogMode(!analogMode);
  return true;
}

// Serve the next queued response byte without requiring a host byte first.
// Ape Escape sends only `01 42` per poll and reads the full 8-byte response
// from SIO RX via Peripheral::receive(); popping here hands the queued bytes
// straight to the game (the bus() select-path never drains them).
auto DualShock::popResponse() -> s32 {
  if(outputData.empty()) return -1;
  u8 out = outputData.front();
  outputData.erase(outputData.begin());
  commandStep++;
  if(outputData.empty()) {
    commandStep = 0;
    state = State::Idle;
  }
  return out;
}

auto DualShock::active() -> bool {
  return _active || state != State::Idle;
}

auto DualShock::bus(u8 data) -> u8 {
  n8 input  = data;
  n8 output = 0xff;

  //old rumble mode
  if(!newRumbleMode && command == 0x42) {
    switch(commandStep) {
      case 1: inputData.clear(); inputData.push_back(input); break;
      case 2: rumble->setValues(0, inputData[0].bit(6, 7) == 1 && input.bit(0) == 1 ? 0xffff : 0); break;
    }
    platform->input(rumble);
  }

  //new rumble mode
  if(newRumbleMode && command == 0x42 && commandStep > 0) {
    auto index = commandStep - 1;
    if(rumbleConfig[index] == 0x00) rumble->setWeak(input.bit(0) ? 0xffff : 0); // small motor
    if(rumbleConfig[index] == 0x01) rumble->setStrong(input * 65535 / 255);     // large motor
    platform->input(rumble);
  }

  //config Mode Enable/Disable
  if(command == 0x43 && commandStep == 1 && input <= 1) {
    configMode = input != 0;
    newRumbleMode = 1;
    if(input == 1) {
      statusByte = 0x5a;
      watchdogEnabled = true;
      watchdogRemaining = system.frequency() * 5 / 2;
    }
  }

  //set led state / analog mode
  if(command == 0x44 && commandStep == 1) {
    if(input <= 1) {
      analogMode = input;
      for(auto n : range(6)) rumbleConfig[n] = 0xff;
    } else if(outputData.size() > 2) {
      outputData[2] = 0xff;
    }
  }
  if(command == 0x44 && commandStep == 2) modeLocked = (input & 3) == 3;

  //variable response A
  if(command == 0x46 && commandStep == 1) {
    if(input == 0x00)      { outputData.insert(outputData.end(), {0x01,0x02,0x00,0x0a}); }
    else if(input == 0x01) { outputData.insert(outputData.end(), {0x01,0x01,0x01,0x14}); }
    else                   { outputData.insert(outputData.end(), {0x00,0x00,0x00,0x00}); }
  }

  //variable response B
  if(command == 0x4c && commandStep == 0) {
    u8 value = 0x00;
    if(input == 0x00) value = 0x04;
    if(input == 0x01) value = 0x07;
    outputData.insert(outputData.end(), {value,0x00,0x00});
  }

  if(command == 0x4d && commandStep >= 1) {
    rumbleConfig[commandStep - 1] = input;
    if(commandStep == 6 && inputData.size() == 6) {
      bool query = true;
      for(auto value : rumbleConfig) query &= value == 0xff;
      if(query) for(u32 index : range(6)) rumbleConfig[index] = inputData[index];
    }
  }

  //if there is data in the output queue, return that
  // Ape Escape sends `01 42` and does NOT clock out the response bytes (it
  // reads them from SIO RX instead). The next `01` select must NOT pop a stale
  // response byte (that shifts every poll by one); it starts a fresh transfer
  // below (Idle clears the leftover queue).
  if(outputData.size() > 0 && input != 0x01) {
    output = outputData.front();
    outputData.erase(outputData.begin());
    commandStep++;
    if(outputData.size() == 0) {
      commandStep = 0;
      state = State::Idle;
    }
    return output;
  }

  switch(state) {

  case State::Idle: {
    command = 0;
    // Fresh select: discard any leftover response from a poll the game didn't
    // fully clock out, so the byte stream stays aligned.
    outputData.clear();
    commandStep = 0;
    if(input != 0x01) {
      _active = false;
      break;
    }

    pollMode();
    output = 0xff;
    state = State::IDLower;
    _active = true;
    break;
  }

  case State::IDLower: {
    command = input;

    if(configMode) output = 0xf3;
    else output = analogMode ? 0x73 : 0x41;
    outputData.push_back(statusByte);

    //Global commands: these work during any operation mode
    switch(input) {
      case 0x42: {
        auto v = readPad();
        outputData.insert(outputData.end(), v.begin(), v.end());
      } break;
      case 0x43: {
        if(configMode) { outputData.insert(outputData.end(), {0x00,0x00,0x00,0x00,0x00,0x00}); }
        else {
          auto v = readPad();
          outputData.insert(outputData.end(), v.begin(), v.end());
        } break;
      default:
        if(configMode) {
          switch(input) {
            case 0x44: { outputData.insert(outputData.end(), {0x00,0x00,0x00,0x00,0x00,0x00}); } break;
            case 0x45: { outputData.insert(outputData.end(), {0x01,0x02,(u8)analogMode,0x02,0x01,0x00}); } break;
            case 0x46: { outputData.insert(outputData.end(), {0x00,0x00}); } break; // Partial response, will be completed on step 1
            case 0x47: { outputData.insert(outputData.end(), {0x00,0x00,0x02,0x00,0x01,0x00}); } break;
            case 0x48: { outputData.insert(outputData.end(), {0x00,0x00,0x00,0x00,0x01,0x00}); } break;
            case 0x4c: { outputData.insert(outputData.end(), {0x00,0x00,0x00}); } break; // Partial response, will be completed on step 1
            case 0x4d:
              inputData.clear();
              for(auto n : range(6)) {
                outputData.push_back(rumbleConfig[n]);
                inputData.push_back(rumbleConfig[n]);
              }
              break;
            default:
              if(input >= 0x40 && input <= 0x4f) {
                outputData.insert(outputData.end(), {0x00,0x00,0x00,0x00,0x00,0x00});
              } else {
                outputData.clear();
                invalid(input);
              }
              break;
          }
          break;
        }

        outputData.clear();
        invalid(input);
        break;
      }
    }
    break;
  }

  }

  return output;
}

auto DualShock::readPad() -> std::vector<u8> {
  if(auto hook = dualShockPollHook.load(std::memory_order_relaxed)) hook();

  std::vector<u8> result;
  n8 output;

  platform->input(select);
  platform->input(l3);
  platform->input(r3);
  platform->input(start);
  platform->input(up);
  platform->input(right);
  platform->input(down);
  platform->input(left);
  platform->input(lx);
  platform->input(ly);

  const s32 sensitivity = dualShockSensitivitySetting.load(std::memory_order_relaxed);
  const s32 deadzone = dualShockDeadzoneSetting.load(std::memory_order_relaxed);
  const bool analogInDigital = dualShockAnalogInDigitalSetting.load(std::memory_order_relaxed);
  const s64 rawLx = lx->value();
  const s64 rawLy = ly->value();
  const f64 normalizedLx = dualShockAxisNormalized(rawLx, sensitivity, deadzone);
  const f64 normalizedLy = dualShockAxisNormalized(rawLy, sensitivity, deadzone);

  // Digital mode: let the left stick act as the D-pad when enabled (DuckStation's default).
  // Analog mode never injects D-pad bits from the stick (no ghost D-pad in games like Ape Escape).
  bool stickUp = false, stickDown = false, stickLeft = false, stickRight = false;
  if(!analogMode && !configMode && analogInDigital) {
    constexpr f64 threshold = 0.5;
    stickUp = normalizedLy <= -threshold;
    stickDown = normalizedLy >= threshold;
    stickLeft = normalizedLx <= -threshold;
    stickRight = normalizedLx >= threshold;
  }
  const bool upPressed = up->value() || stickUp;
  const bool downPressed = down->value() || stickDown;
  const bool leftPressed = left->value() || stickLeft;
  const bool rightPressed = right->value() || stickRight;

  output.bit(0) = !select->value();
  output.bit(1) = analogMode || configMode ? !l3->value() : 1;
  output.bit(2) = analogMode || configMode ? !r3->value() : 1;
  output.bit(3) = !start->value();
  output.bit(4) = !(upPressed & !downPressed);
  output.bit(5) = !(rightPressed & !leftPressed);
  output.bit(6) = !(downPressed & !upPressed);
  output.bit(7) = !(leftPressed & !rightPressed);
  result.push_back(output);

  platform->input(l2);
  platform->input(r2);
  platform->input(l1);
  platform->input(r1);
  platform->input(triangle);
  platform->input(circle);
  platform->input(cross);
  platform->input(square);

  output.bit(0) = !l2->value();
  output.bit(1) = !r2->value();
  output.bit(2) = !l1->value();
  output.bit(3) = !r1->value();
  output.bit(4) = !triangle->value();
  output.bit(5) = !circle->value();
  output.bit(6) = !cross->value();
  output.bit(7) = !square->value();
  result.push_back(output);

  if(!analogMode && !configMode) return result;

  // Per-axis response (DuckStation parity): optional smooth deadzone, then sensitivity (default
  // 133%, so a circular handheld stick reaches full 0..255 travel at ~75% deflection). No circular
  // clamping keeps the PS1's square-gate corners reachable; every axis is clamped to 0..255.
  platform->input(rx);
  platform->input(ry);
  u8 bRX = dualShockAxisByte(rx->value(), sensitivity, deadzone);
  u8 bRY = dualShockAxisByte(ry->value(), sensitivity, deadzone);
  result.push_back(bRX);
  result.push_back(bRY);

  u8 bLX = dualShockAxisByte(rawLx, sensitivity, deadzone);
  u8 bLY = dualShockAxisByte(rawLy, sensitivity, deadzone);

  result.push_back(bLX);
  result.push_back(bLY);

  return result;
}

auto DualShock::invalid(u8 data) -> void {
  debug(unusual, "[DualShock] Invalid command byte ", hex(data));
  _active = false;
  state = State::Idle;
}
