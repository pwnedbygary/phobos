#include <memory>

Screen::Screen(string name, u32 width, u32 height) : Video(name) {
  _canvasWidth  = width;
  _canvasHeight = height;
  _dirtyWidth   = width;
  _dirtyHeight  = height;
  _prevDirtyWidth  = width;
  _prevDirtyHeight = height;

  if(width && height) {
    _inputA = std::shared_ptr<u32[]>(new u32[width * height]());
    _inputB = std::shared_ptr<u32[]>(new u32[width * height]());
    _output = std::shared_ptr<u32[]>(new u32[width * height]());
    _rotate = std::shared_ptr<u32[]>(new u32[width * height]());
    _lineOverrideActive.resize(width * height, false);
    _lineOverride.resize(width * height, nullptr);

    if constexpr(ares::Video::Threaded) {
      _thread = nall::thread::create(std::bind_front(&Screen::main, this));
    }
  }
}

Screen::~Screen() {
  if constexpr(ares::Video::Threaded) {
    if(_canvasWidth && _canvasHeight) {
      _kill = true;
      _frameCondition.notify_all();
      _thread.join();
    }
  }
}

auto Screen::main(uintptr_t) -> void {
  thread::setName("dev.ares.screen");
  while(!_kill) {
    {
      unique_lock<mutex> lock(_frameMutex);
      auto timeout = std::chrono::milliseconds(10);
      if(!_frameCondition.wait_for(lock, timeout, [&] { return _frame.load() || _kill.load(); })) continue;
    }
    if(_kill) break;
    refresh();
  }
}

auto Screen::quit() -> void {
  _kill = true;
  _frameCondition.notify_all();
  _thread.join();
  _sprites.clear();
}

auto Screen::power() -> void {
  lock_guard<recursive_mutex> lock(_mutex);
  memory::fill<u32>(_inputA.get(), _canvasWidth * _canvasHeight, _fillColor);
  memory::fill<u32>(_inputB.get(), _canvasWidth * _canvasHeight, _fillColor);
  memory::fill<u32>(_output.get(), _canvasWidth * _canvasHeight, _fillColor);
  memory::fill<u32>(_rotate.get(), _canvasWidth * _canvasHeight, _fillColor);
  memory::fill<n1>(_lineOverrideActive.data(), _canvasWidth * _canvasHeight, false);
  memory::fill<const u32*>(_lineOverride.data(), _canvasWidth * _canvasHeight, nullptr);
  _phosphorHistoryValid = false;
  _deinterlaceHistoryValid = false;
  _interframeHistoryValid = false;
}

auto Screen::pixels(bool frame) -> std::span<u32> {
  if(frame == 0) return {_inputA.get(), _canvasWidth * _canvasHeight};
  if(frame == 1) return {_inputB.get(), _canvasWidth * _canvasHeight};
  return {};
}

auto Screen::resetPalette() -> void {
  lock_guard<recursive_mutex> lock(_mutex);
  _palette.reset();
  refreshPalette();
  _phosphorHistoryValid = false;
  _deinterlaceHistoryValid = false;
  _interframeHistoryValid = false;
}

auto Screen::resetSprites() -> void {
  lock_guard<recursive_mutex> lock(_mutex);
  _sprites.clear();
}

auto Screen::setRefresh(std::function<void ()> refresh) -> void {
  lock_guard<recursive_mutex> lock(_mutex);
  _refresh = refresh;
}

auto Screen::refreshRateHint(double pixelFrequency, int dotsPerLine, int linesPerFrame) -> void {
  refreshRateHint(1.0f / ((double)(dotsPerLine * linesPerFrame) / pixelFrequency));
}

auto Screen::refreshRateHint(double refreshRate) -> void {
  lock_guard<recursive_mutex> lock(_mutex);
  platform->refreshRateHint(refreshRate);
}

auto Screen::setViewport(u32 x, u32 y, u32 width, u32 height) -> void {
  lock_guard<recursive_mutex> lock(_mutex);
  if(_viewportX != x || _viewportY != y || _viewportWidth != width || _viewportHeight != height) {
    _deinterlaceHistoryValid = false;
    _interframeHistoryValid = false;
  }
  _viewportX = x;
  _viewportY = y;
  _viewportWidth  = width;
  _viewportHeight = height;
}

auto Screen::setOverscan(bool overscan) -> void {
  lock_guard<recursive_mutex> lock(_mutex);
  _overscan = overscan;
}

auto Screen::setDirtyBounds(u32 width, u32 height) -> void {
  lock_guard<recursive_mutex> lock(_mutex);
  _dirtyWidth = min(width, _canvasWidth);
  _dirtyHeight = min(height, _canvasHeight);
}

auto Screen::setSize(u32 width, u32 height) -> void {
  lock_guard<recursive_mutex> lock(_mutex);
  if(_width != width || _height != height) {
    _deinterlaceHistoryValid = false;
    _interframeHistoryValid = false;
  }
  _width  = width;
  _height = height;
  _phosphorHistoryValid = false;
}

auto Screen::setScale(f64 scaleX, f64 scaleY) -> void {
  lock_guard<recursive_mutex> lock(_mutex);
  _scaleX.store(scaleX, std::memory_order_relaxed);
  _scaleY.store(scaleY, std::memory_order_relaxed);
}

auto Screen::setCanvasGeometry(u32 canvasWidth, u32 canvasHeight, u32 width, u32 height, f64 scaleX, f64 scaleY) -> void {
  lock_guard<recursive_mutex> lock(_mutex);
  if(_canvasWidth == canvasWidth && _canvasHeight == canvasHeight && _width == width && _height == height &&
     _scaleX.load(std::memory_order_relaxed) == scaleX && _scaleY.load(std::memory_order_relaxed) == scaleY)
    return;
  if(_canvasWidth != canvasWidth || _canvasHeight != canvasHeight) {
    std::shared_ptr<u32[]> inputA, inputB, output, rotate;
    if(canvasWidth && canvasHeight) {
      const u64 pixels = (u64)canvasWidth * canvasHeight;
      inputA = std::shared_ptr<u32[]>(new u32[pixels]());
      inputB = std::shared_ptr<u32[]>(new u32[pixels]());
      output = std::shared_ptr<u32[]>(new u32[pixels]());
      rotate = std::shared_ptr<u32[]>(new u32[pixels]());
      memory::fill<u32>(inputA.get(), (u32)pixels, _fillColor);
      memory::fill<u32>(inputB.get(), (u32)pixels, _fillColor);
      memory::fill<u32>(output.get(), (u32)pixels, _fillColor);
      memory::fill<u32>(rotate.get(), (u32)pixels, _fillColor);
    }
    _canvasWidth  = canvasWidth;
    _canvasHeight = canvasHeight;
    _inputA = std::move(inputA);
    _inputB = std::move(inputB);
    _output = std::move(output);
    _rotate = std::move(rotate);
    _lineOverrideActive.assign((size_t)canvasWidth * canvasHeight, false);
    _lineOverride.assign((size_t)canvasWidth * canvasHeight, nullptr);
    _dirtyWidth = _prevDirtyWidth = canvasWidth;
    _dirtyHeight = _prevDirtyHeight = canvasHeight;
    _deinterlaceHistory.reset();
    _deinterlaceHistoryValid = false;
    _interframeHistory.reset();
    _interframeHistoryValid = false;
    _phosphorHistoryValid = false;
  }
  if(_width != width || _height != height) {
    _deinterlaceHistoryValid = false;
    _interframeHistoryValid = false;
  }
  _width  = width;
  _height = height;
  _scaleX.store(scaleX, std::memory_order_relaxed);
  _scaleY.store(scaleY, std::memory_order_relaxed);
  _viewportX = 0;
  _viewportY = 0;
  _viewportWidth = width;
  _viewportHeight = height;
}

auto Screen::setAspect(f64 aspectX, f64 aspectY) -> void {
  lock_guard<recursive_mutex> lock(_mutex);
  _aspectX = aspectX;
  _aspectY = aspectY;
}

auto Screen::setSaturation(f64 saturation) -> void {
  lock_guard<recursive_mutex> lock(_mutex);
  _saturation = saturation;
  _palette.reset();
  refreshPalette();
  _phosphorHistoryValid = false;
  _interframeHistoryValid = false;
}

auto Screen::setGamma(f64 gamma) -> void {
  lock_guard<recursive_mutex> lock(_mutex);
  _gamma = gamma;
  _palette.reset();
  refreshPalette();
  _phosphorHistoryValid = false;
  _interframeHistoryValid = false;
}

auto Screen::setLuminance(f64 luminance) -> void {
  lock_guard<recursive_mutex> lock(_mutex);
  _luminance = luminance;
  _palette.reset();
  refreshPalette();
  _phosphorHistoryValid = false;
  _interframeHistoryValid = false;
}

auto Screen::setFillColor(u32 fillColor) -> void {
  lock_guard<recursive_mutex> lock(_mutex);
  _fillColor = fillColor;
  _phosphorHistoryValid = false;
  _interframeHistoryValid = false;
}

auto Screen::setColorBleed(bool colorBleed) -> void {
  lock_guard<recursive_mutex> lock(_mutex);
  _colorBleed = colorBleed;
}

auto Screen::setColorBleedWidth(u32 width) -> void {
  lock_guard<recursive_mutex> lock(_mutex);
  _colorBleedWidth = width;
}

auto Screen::setPhosphor(bool phosphor) -> void {
  lock_guard<recursive_mutex> lock(_mutex);
  _phosphor = phosphor;
  _phosphorHistoryValid = false;
}

auto Screen::setInterframeBlending(bool interframeBlending) -> void {
  lock_guard<recursive_mutex> lock(_mutex);
  _interframeBlending = interframeBlending;
  if(!interframeBlending) _interframeHistory.reset();
  _interframeHistoryValid = false;
}

auto Screen::setRotation(u32 rotation) -> void {
  lock_guard<recursive_mutex> lock(_mutex);
  _rotation = rotation;
}

auto Screen::setProgressive(bool progressiveDouble) -> void {
  lock_guard<recursive_mutex> lock(_mutex);
  _interlace = false;
  _progressive = true;
  _progressiveDouble = progressiveDouble;
  _deinterlaceHistoryValid = false;
}

auto Screen::setDeinterlace(string deinterlace) -> void {
  lock_guard<recursive_mutex> lock(_mutex);
  if(deinterlace != "Weave" && deinterlace != "Bob"
  && deinterlace != "Blend" && deinterlace != "Phosphor") deinterlace = "Weave";
  _deinterlace = deinterlace;
  _deinterlaceHistory.reset();
  _deinterlaceHistoryValid = false;
  if(_output) memory::fill<u32>(_output.get(), _canvasWidth * _canvasHeight, 0);
}

auto Screen::setInterlace(bool interlaceField) -> void {
  lock_guard<recursive_mutex> lock(_mutex);
  _progressive = false;
  _interlace = true;
  _interlaceField = interlaceField;
}

auto Screen::setPassthrough(bool passthrough) -> void {
  lock_guard<recursive_mutex> lock(_mutex);
  _passthrough = passthrough;
}

auto Screen::setSyncPresent(bool syncPresent) -> void {
  if(syncPresent) {
    // Drop any frame a previously asynchronous handoff left pending before frames go synchronous.
    lock_guard<mutex> frameLock(_frameMutex);
    _frame = false;
  }
  _syncPresent.store(syncPresent, std::memory_order_relaxed);
}

auto Screen::attach(Node::Video::Sprite sprite) -> void {
  lock_guard<recursive_mutex> lock(_mutex);
  if(std::ranges::find(_sprites, sprite) != _sprites.end()) return;
  _sprites.push_back(sprite);
}

auto Screen::detach(Node::Video::Sprite sprite) -> void {
  lock_guard<recursive_mutex> lock(_mutex);
  if(std::ranges::find(_sprites, sprite) == _sprites.end()) return;
  std::erase(_sprites, sprite);
}

auto Screen::colors(u32 colors, std::function<n64 (n32)> color) -> void {
  lock_guard<recursive_mutex> lock(_mutex);
  _colors = colors;
  _color = color;
  _palette.reset();
  refreshPalette();
  _phosphorHistoryValid = false;
  _interframeHistoryValid = false;
}

auto Screen::frame() -> void {
  if(runAhead()) return;
  if(_syncPresent.load(std::memory_order_relaxed)) {
    {
      lock_guard<recursive_mutex> lock(_mutex);
      _inputA.swap(_inputB);
      _frame = false;
    }
    // refresh() takes _mutex itself and releases it before platform->video(), so the window
    // lock (windowMutex in the runner) is acquired without holding _mutex and no lock order
    // cycle is introduced.
    refresh();
    return;
  }
  lock_guard<recursive_mutex> lock(_mutex);
  _inputA.swap(_inputB);
  if constexpr(!ares::Video::Threaded) {
    refresh();
    _frame = false;
  } else {
    // Hand over without waiting for the video thread, which presents the newest
    // frame when it is free. A frame it never claimed is dropped; its buffer is
    // the emulator's again after the swap, so clear it the way refresh() clears
    // a presented one (passthrough frames never read these buffers).
    {
      lock_guard<mutex> frameLock(_frameMutex);
      if(_frame && !_passthrough) {
        u32 clearW = min(_canvasWidth, max(_dirtyWidth, _prevDirtyWidth));
        u32 clearH = min(_canvasHeight, max(_dirtyHeight, _prevDirtyHeight));
        if(clearW >= _canvasWidth && clearH >= _canvasHeight) {
          memory::fill<u32>(_inputA.get(), _canvasWidth * _canvasHeight, _fillColor);
        } else {
          for(u32 y : range(clearH)) {
            memory::fill<u32>(_inputA.get() + y * _canvasWidth, clearW, _fillColor);
          }
        }
      }
      _frame = true;
    }
    _frameCondition.notify_all();
  }
}

auto Screen::refresh() -> void {
  unique_lock<recursive_mutex> lock(_mutex);
  // Claim the handed-over frame under the same lock frame() swaps it with.
  if constexpr(ares::Video::Threaded) _frame = false;
  if(runAhead()) return;

  refreshPalette();
  if(_refresh) _refresh();

  auto viewX = _viewportX;
  auto viewY = _viewportY;
  auto viewWidth  = _viewportWidth;
  auto viewHeight = _viewportHeight;

  auto pitch  = _canvasWidth;
  auto width  = _canvasWidth;
  auto height = _canvasHeight;
  // Keep the backing buffers alive until platform->video() is done presenting them,
  // even if another thread resizes the canvas after the lock is dropped.
  auto inputBuffer = _inputB;
  auto outputBuffer = _output;
  auto rotateBuffer = _rotate;
  auto input  = inputBuffer.get();
  auto output = outputBuffer.get();

  if(_passthrough) {
    // The frontend presents this frame itself; hand over the viewport only.
    _interframeHistoryValid = false;
    lock.unlock();
    platform->video(std::static_pointer_cast<Core::Video::Screen>(shared_from_this()), output + viewX + viewY * width, width * sizeof(u32), viewWidth, viewHeight);
    return;
  }

  auto phosphor = [](u32 current, u32 previous) -> u32 {
    u32 color = current & 0xff000000;
    for(u32 shift : {0, 8, 16}) {
      auto rise = current >> shift & 0xff;
      auto decay = (previous >> shift & 0xff) >> 1;
      color |= max(rise, decay) << shift;
    }
    return color;
  };

  if(_interlace && _deinterlace == "Blend" && !_deinterlaceHistory) {
    _deinterlaceHistory = std::make_unique<u32[]>(width * height);
  }

  //Interframe blending blends each pixel against the pixel the frame before showed at
  //the same place, kept in its own history buffer rather than read back from the
  //presented _output (which already holds the last blend, turning the average into an
  //exponential-decay smear). It applies only where none of the other effects take the
  //row: interlace, progressive double, phosphor.
  auto useInterframeBlending = _interframeBlending && !_interlace && !(_progressive && _progressiveDouble) && !_phosphor;
  if(useInterframeBlending && width && height && !_interframeHistory) {
    _interframeHistory = std::make_unique<u32[]>(width * height);
  }

  bool viewportOnly = !_colorBleed && !_phosphor && !_interframeBlending && _sprites.empty()
    && _rotation == 0 && !(_interlace && _deinterlace != "Weave")
    && viewWidth > 0 && viewHeight > 0 && viewX + viewWidth <= width && viewY + viewHeight <= height;
  u32 yBegin = viewportOnly ? viewY : 0;
  u32 yEnd   = viewportOnly ? viewY + viewHeight : height;
  u32 xBegin = viewportOnly ? viewX : 0;
  u32 xEnd   = viewportOnly ? viewX + viewWidth : width;
  u32 rowSpan = xEnd - xBegin;

  for(u32 y = yBegin; y < yEnd; y++) {
    auto source = input  + y * pitch + xBegin;
    auto target = output + y * width + xBegin;

    if (_lineOverrideActive[y]) {
      auto source = _lineOverride[y] + xBegin;
      //Record the override's own pixels in the history too, so that once the override
      //lifts, the next blended frame blends against what this row was showing, not
      //against the frame the override replaced.
      auto history = useInterframeBlending && _interframeHistory ? _interframeHistory.get() + y * width + xBegin : nullptr;
      for(u32 x = xBegin; x < xEnd; x++) {
        auto color = *source++;
        *target++ = color;
        if(history) *history++ = color;
      }
    } else if(_interlace) {
      if(_deinterlace == "Phosphor") {
        for(u32 x = xBegin; x < xEnd; x++) {
          auto current = (y & 1) == u32(_interlaceField) ? _palette[*source++] : 0xff000000;
          *target = phosphor(current, *target);
          target++;
        }
      } else if(_deinterlace != "Weave") {
        u32 sourceY = y, nextY = y;
        if((y & 1) != u32(_interlaceField)) {
          sourceY = y ? y - 1 : min(1u, height - 1);
          nextY = y + 1 < height ? y + 1 : sourceY;
        }
        source = input + sourceY * pitch + xBegin;
        auto next = input + nextY * pitch + xBegin;
        for(u32 x = xBegin; x < xEnd; x++) {
          auto color = _palette[*source++];
          if(sourceY != nextY) {
            auto other = _palette[*next++];
            color = (color & other) + (((color ^ other) & 0xfefefefe) >> 1);
          }
          if(_deinterlace == "Blend") {
            auto& previous = _deinterlaceHistory[y * width + x];
            auto current = color;
            if(_deinterlaceHistoryValid) color = (color & previous) + (((color ^ previous) & 0xfefefefe) >> 1);
            previous = current;
          }
          *target++ = color;
        }
      } else if((_interlaceField & 1) == (y & 1)) {
        for(u32 x = xBegin; x < xEnd; x++) {
          auto color = _palette[*source++];
          *target++ = color;
        }
      }
    } else if(_progressive && _progressiveDouble) {
      if((y & 1) && y > yBegin && !_lineOverrideActive[y - 1]) {
        memory::copy<u32>(target, output + (y - 1) * width + xBegin, rowSpan);
      } else {
        source = input + (y & ~1) * pitch + xBegin;
        for(u32 x = xBegin; x < xEnd; x++) {
          auto color = _palette[*source++];
          *target++ = color;
        }
      }
    } else if(_phosphor) {
      for(u32 x = xBegin; x < xEnd; x++) {
        auto current = _palette[*source++];
        if(!_phosphorHistoryValid) {
          *target++ = current;
          continue;
        }

        *target = phosphor(current, *target);
        target++;
      }
    } else if(_interframeBlending) {
      //Reached only with useInterframeBlending, which allocated the history above.
      //A true two-frame average: the current pixel against the previous frame's,
      //the average of two 8-bit channels without carrying between them, the way
      //the deinterlace "Blend" averages two fields. Reading the blend back from
      //the presented _output instead averaged the last blend with this frame, an
      //exponential decay of every earlier frame, and its (a + b) overflowed 32
      //bits once both alphas were 0xff, turning opaque pixels translucent.
      auto history = _interframeHistory.get() + y * width + xBegin;
      for(u32 x = xBegin; x < xEnd; x++) {
        auto current = _palette[*source++];
        auto previous = *history;
        *history++ = current;
        *target++ = _interframeHistoryValid
          ? (current & previous) + (((current ^ previous) & 0xfefefefe) >> 1)
          : current;
      }
    } else {
      for(u32 x = xBegin; x < xEnd; x++) {
        auto color = _palette[*source++];
        *target++ = color;
      }
    }
  }

  if(_phosphor) _phosphorHistoryValid = true;
  if(_interlace && _deinterlace == "Blend") _deinterlaceHistoryValid = true;
  if(useInterframeBlending) _interframeHistoryValid = true;
  else _interframeHistoryValid = false;

  if (_colorBleed) {
    n32 mask = 1 << 24 | 1 << 16 | 1 << 8 | 1 << 0;
    for (u32 y : range(height)) {
      auto target = output + y * width;
      for (u32 x : range(0, width, _colorBleedWidth)) {
        for (u32 offset = 0; offset < _colorBleedWidth && (x + offset) < width; ++offset) {
          u32 next = x + _colorBleedWidth;
          if (next + offset >= width) next = x;
          auto a = target[x + offset];
          auto b = target[next + offset];
          target[x + offset] = (a + b - ((a ^ b) & mask)) >> 1;
        }
      }
    }
  }

  for(auto& sprite : _sprites) {
    if(!sprite->visible()) continue;

    n32 alpha = 255u << 24;
    for(int y : range(sprite->height())) {
      s32 pixelY = sprite->y() + y;
      if(pixelY < 0 || pixelY >= height) continue;

      auto source = sprite->image().data() + y * sprite->width();
      auto target = &output[pixelY * width];
      for(s32 x : range(sprite->width())) {
        s32 pixelX = sprite->x() + x;
        if(pixelX < 0 || pixelX >= width) continue;

        auto pixel = source[x];
        if(pixel >> 24) target[pixelX] = alpha | pixel;
      }
    }
  }

  if(_rotation == 90) {
    //rotate left
    for(u32 y : range(height)) {
      auto source = output + y * width;
      for(u32 x : range(width)) {
        auto target = rotateBuffer.get() + (width - 1 - x) * height + y;
        *target = *source++;
      }
    }
    output = rotateBuffer.get();
    auto x = viewX;
    viewX = viewY;
    viewY = width - x - viewWidth;
    swap(width, height);
    swap(viewWidth, viewHeight);
  }

  if(_rotation == 180) {
    //rotate upside down
    for(u32 y : range(height)) {
      auto source = output + y * width;
      for(u32 x : range(width)) {
        auto target = rotateBuffer.get() + (height - 1 - y) * width + (width - 1 - x);
        *target = *source++;
      }
    }
    output = rotateBuffer.get();
    viewX = width - viewX - viewWidth;
    viewY = height - viewY - viewHeight;
  }

  if(_rotation == 270) {
    //rotate right
    for(u32 y : range(height)) {
      auto source = output + y * width;
      for(u32 x : range(width)) {
        auto target = rotateBuffer.get() + x * height + (height - 1 - y);
        *target = *source++;
      }
    }
    output = rotateBuffer.get();
    auto y = viewY;
    viewY = viewX;
    viewX = height - y - viewHeight;
    swap(width, height);
    swap(viewWidth, viewHeight);
  }

  u32 clearW = min(_canvasWidth, max(_dirtyWidth, _prevDirtyWidth));
  u32 clearH = min(_canvasHeight, max(_dirtyHeight, _prevDirtyHeight));
  if(clearW >= _canvasWidth && clearH >= _canvasHeight) {
    memory::fill<u32>(_inputB.get(), _canvasWidth * _canvasHeight, _fillColor);
  } else {
    for(u32 y : range(clearH)) {
      memory::fill<u32>(_inputB.get() + y * _canvasWidth, clearW, _fillColor);
    }
  }
  _prevDirtyWidth = _dirtyWidth;
  _prevDirtyHeight = _dirtyHeight;
  // Present outside the lock: the platform may block for a free window buffer
  // (vsync), and frame() on the emulation thread must not wait for that.
  lock.unlock();
  platform->video(std::static_pointer_cast<Core::Video::Screen>(shared_from_this()), output + viewX + viewY * width, width * sizeof(u32), viewWidth, viewHeight);
}

auto Screen::lookupPalette(u32 index) -> u32 {
  return _palette[index];
}

auto Screen::overrideLineDraw(u32 y, const u32* source) -> void {
  _lineOverride[y] = source;
  _lineOverrideActive[y] = true;
}

auto Screen::clearOverrideLineDraw(u32 y) -> void {
  _lineOverrideActive[y] = false;
  _lineOverride[y] = nullptr;
}

auto Screen::refreshPalette() -> void {
  lock_guard<recursive_mutex> lock(_mutex);
  if(_palette) return;
  _deinterlaceHistoryValid = false;
  _interframeHistoryValid = false;

  //generate the color lookup palettes to convert native colors to ARGB8888
  _palette = std::make_unique<u32[]>(_colors);
  for(u32 index : range(_colors)) {
    n64 color = _color(index);
    n16 b = color.bit( 0,15);
    n16 g = color.bit(16,31);
    n16 r = color.bit(32,47);
    n16 a = 65535;

    if(_saturation != 1.0) {
      n16 grayscale = uclamp<16>((r + g + b) / 3);
      r = uclamp<16>(grayscale + (r - grayscale) * _saturation);
      g = uclamp<16>(grayscale + (g - grayscale) * _saturation);
      b = uclamp<16>(grayscale + (b - grayscale) * _saturation);
    }

    if(_gamma != 1.0) {
      f64 reciprocal = 1.0 / 32767.0;
      r = r > 32767 ? r : n16(32767 * pow(r * reciprocal, _gamma));
      g = g > 32767 ? g : n16(32767 * pow(g * reciprocal, _gamma));
      b = b > 32767 ? b : n16(32767 * pow(b * reciprocal, _gamma));
    }

    if(_luminance != 1.0) {
      r = uclamp<16>(r * _luminance);
      g = uclamp<16>(g * _luminance);
      b = uclamp<16>(b * _luminance);
    }

    a >>= 8;
    r >>= 8;
    g >>= 8;
    b >>= 8;

    _palette[index] = a << 24 | r << 16 | g << 8 | b << 0;
  }
}

auto Screen::serialize(string& output, string depth) -> void {
  Video::serialize(output, depth);
  output.append(depth, "  width: ", _width, "\n");
  output.append(depth, "  height: ", _height, "\n");
  output.append(depth, "  scaleX: ", _scaleX.load(std::memory_order_relaxed), "\n");
  output.append(depth, "  scaleY: ", _scaleY.load(std::memory_order_relaxed), "\n");
  output.append(depth, "  aspectX: ", _aspectX, "\n");
  output.append(depth, "  aspectY: ", _aspectY, "\n");
  output.append(depth, "  colors: ", _colors, "\n");
  output.append(depth, "  saturation: ", _saturation, "\n");
  output.append(depth, "  gamma: ", _gamma, "\n");
  output.append(depth, "  luminance: ", _luminance, "\n");
  output.append(depth, "  fillColor: ", _fillColor, "\n");
  output.append(depth, "  colorBleed: ", _colorBleed, "\n");
  output.append(depth, "  interlace: ", _interlace, "\n");
  output.append(depth, "  deinterlace: ", _deinterlace, "\n");
  output.append(depth, "  phosphor: ", _phosphor, "\n");
  output.append(depth, "  interframeBlending: ", _interframeBlending, "\n");
  output.append(depth, "  rotation: ", _rotation, "\n");
}

auto Screen::unserialize(Markup::Node node) -> void {
  Video::unserialize(node);
  _width = node["width"].natural();
  _height = node["height"].natural();
  _scaleX.store(node["scaleX"].real(), std::memory_order_relaxed);
  _scaleY.store(node["scaleY"].real(), std::memory_order_relaxed);
  _aspectX = node["aspectX"].real();
  _aspectY = node["aspectY"].real();
  _colors = node["colors"].natural();
  _saturation = node["saturation"].real();
  _gamma = node["gamma"].real();
  _luminance = node["luminance"].real();
  _fillColor = node["fillColor"].natural();
  _colorBleed = node["colorBleed"].boolean();
  _interlace = node["interlace"].natural();
  _deinterlace = node["deinterlace"].string();
  _phosphor = node["phosphor"].boolean();
  setInterframeBlending(node["interframeBlending"].boolean());
  _rotation = node["rotation"].natural();
  resetPalette();
  resetSprites();
  setDeinterlace(_deinterlace);
}
