alwaysinline auto GPU::Scanout::readRGB24(u32 sourceX) -> u32 {
  auto* row = self.vram.data + sourceBase;
  if(likely(sourceX <= 2044)) return nall::memory::readl<4, u32>(row + sourceX) & 0x00ff'ffff;
  return row[sourceX] | row[(sourceX + 1) & 2047] << 8 | row[(sourceX + 2) & 2047] << 16;
}

auto GPU::Scanout::queue() -> void {
  self.refreshed = true;

  self.renderer.synchronize();

  if(self.io.interlace)
    self.screen->refreshRateHint(system.gpuFrequency() * self.htotalDenominator() * 2, self.htotalNumerator(), self.io.videoMode ? 625 : 525);
  else
    self.screen->refreshRateHint(system.gpuFrequency() * self.htotalDenominator(), self.htotalNumerator(), self.vtotal());

  dotclock = self.display.dotclock;
  rangeY1 = self.io.displayRangeY1;
  rangeY2 = self.io.displayRangeY2;
  interlace = self.io.interlace;
  interleaved = self.io.verticalResolution && self.io.interlace;
  pal = self.io.videoMode;

  bool field = self.io.field;

  u32 activeX1 = 488;
  u32 activeY1 = pal ? 20 : 16;
  u32 activeX2 = pal ? 3300 : 3288;
  u32 activeY2 = pal ? 308 : 256;
  u32 viewX1 = self.screen->overscan() ? activeX1 : 608;
  u32 viewX2 = self.screen->overscan() ? activeX2 : 3168;
  u32 viewY1 = self.screen->overscan() ? activeY1 : (pal ? 31 : 24);
  u32 viewY2 = self.screen->overscan() ? activeY2 : (pal ? 295 : 248);
  u32 activeWidth = activeX2 - activeX1;
  u32 activeHeight = (activeY2 - activeY1) * LineScale;
  bool useCompact = compactEligible && compactDivider != 0;
  u32 lineScale = (useCompact && !interlace) ? 1 : LineScale;
  u32 viewWidth = useCompact ? (viewX2 - viewX1) / compactDivider : (viewX2 - viewX1);
  u32 viewHeight = (viewY2 - viewY1) * lineScale;
  u32 viewportX = useCompact ? (viewX1 - activeX1) / compactDivider : (viewX1 - activeX1);
  u32 viewportY = (viewY1 - activeY1) * lineScale;
  u32 dirtyWidth = useCompact ? (activeWidth + compactDivider - 1) / compactDivider : activeWidth;
  u32 dirtyHeight = (activeY2 - activeY1) * lineScale;

  if(interlace) self.screen->setInterlace(field);
  else self.screen->setProgressive(useCompact ? 0 : 1);
  self.screen->setScale(0.25 * (useCompact ? compactDivider : 1), (useCompact && !interlace) ? 2.0 : 1.0);
  self.screen->setAspect(16.0 * activeHeight, 3.0 * activeWidth);
  self.screen->setSize(viewWidth, viewHeight);
  self.screen->setViewport(viewportX, viewportY, viewWidth, viewHeight);
  self.screen->setDirtyBounds(dirtyWidth, dirtyHeight);
  self.screen->frame();

  compactEligible = !self.pixelAccuracySetting->value() && (!pal || !self.screen->overscan());
  compactDivider = 0;
  compactMaxY = 0;
  scheduler.exit(Event::Frame);
}

auto GPU::Scanout::lineStart() -> void {
  accurate = self.pixelAccuracySetting->value();
  if(accurate && compactEligible) {
    expandCompactToFull();
  }
  u32 signalY = self.io.vcounter;
  u32 activeY1 = pal ? 20 : 16;
  u32 activeY2 = pal ? 308 : 256;

  lineVisible = signalY < 512 && signalY >= rangeY1 && signalY < rangeY2 && signalY >= activeY1 && signalY < activeY2;

  if(!lineVisible) return;

  depth = self.io.colorDepth;
  u32 row = signalY - rangeY1;

  bool displayField = self.io.field;
  u32 lineScale = (compactEligible && !interlace) ? 1 : LineScale;
  targetY = (signalY - activeY1) * lineScale + (interlace ? (u32)displayField : 0);

  bool sourceField = self.io.displayField;
  u32 lineStartY = self.io.displayStartY;
  u32 sourceY = (lineStartY + (interleaved ? row * 2 + sourceField : row)) & 511;
  sourceBase = sourceY * 2048;
  sourceStartX = self.io.displayStartX;

  outputPtr = self.screen->pixels(0).data() + targetY * OutputPitch;
  srcPixelX = 0;
  hasPrevPixel = false;

  u32 rangeX1 = self.io.displayRangeX1;
  u32 rangeX2 = self.io.displayRangeX2;
  displayCountLatched = false;
  displayOutputActive = false;
  displayPixelsRemaining = 0;

  if(rangeX1 == 0 && rangeX2 > rangeX1) {
    displayCountLatched = true;
    displayPixelsRemaining = (((rangeX2 - rangeX1) / self.dotclockDivider()) + 2) & ~3u;
    displayOutputActive = displayPixelsRemaining != 0;
    if(!accurate) {
      this->rangeX1 = rangeX1;
      divider = self.dotclockDivider();
      disabled = self.io.displayDisable;
    }
  }

  if(accurate && rangeX1 < rangeX2) {
    u32 lineStartX = sourceStartX;
    u32 sourceX = (lineStartX * 2 + srcPixelX * (depth == 0 ? 2 : 3)) & 2047;
    if(depth == 0) {
      prevPixelColor = 1 << 24 | (self.vram.readByte(sourceBase + sourceX)
                     | self.vram.readByte(sourceBase + ((sourceX + 1) & 2047)) << 8) & 0x7fff;
    } else {
      prevPixelColor = readRGB24(sourceX);
    }
    srcPixelX++;
    prevPixelStart = 0;
    hasPrevPixel = true;
  }
}

auto GPU::Scanout::clock(u32 hclock) -> void {
  if(!lineVisible || displayCountLatched) return;

  u32 rangeX1 = self.io.displayRangeX1;
  u32 rangeX2 = self.io.displayRangeX2;
  if(hclock < rangeX1) return;

  sourceStartX = self.io.displayStartX;
  srcPixelX = 0;
  hasPrevPixel = false;
  displayCountLatched = true;
  displayPixelsRemaining = rangeX2 > rangeX1 ? (((rangeX2 - rangeX1) / self.dotclockDivider()) + 2) & ~3u : 0;
  displayOutputActive = displayPixelsRemaining != 0;
  if(!accurate) {
    this->rangeX1 = rangeX1;
    divider = self.dotclockDivider();
    disabled = self.io.displayDisable;
    return;
  }
  if(self.io.dotcounter != (s32)self.dotclockDivider()) pixel(hclock);
}

auto GPU::Scanout::expandCompactToFull() -> void {
  if(!compactDivider) {
    compactEligible = false;
    return;
  }
  u32* base = self.screen->pixels(0).data();
  u32 activeWidth = pal ? (3300 - 488) : (3288 - 488);
  u32 compactWidth = activeWidth / compactDivider;
  u32 div = compactDivider;
  if(interlace) {
    for(s32 y = (s32)compactMaxY; y >= 0; y -= 2) {
      u32* row = base + (u32)y * OutputPitch;
      for(s32 x = (s32)compactWidth - 1; x >= 0; x--) {
        u32 c = row[x];
        u32* dst = row + (u32)x * div;
        for(u32 i = 0; i < div; i++) dst[i] = c;
      }
    }
  } else {
    for(s32 y = (s32)compactMaxY; y >= 0; y--) {
      u32* srcRow = base + (u32)y * OutputPitch;
      u32 dstY = (u32)y * LineScale;
      if(dstY >= OutputHeight) continue;
      u32* dstRow0 = base + dstY * OutputPitch;
      for(s32 x = (s32)compactWidth - 1; x >= 0; x--) {
        u32 c = srcRow[x];
        u32* dst = dstRow0 + (u32)x * div;
        for(u32 i = 0; i < div; i++) dst[i] = c;
      }
      if(dstY + 1 < OutputHeight) {
        std::memcpy(dstRow0 + OutputPitch, dstRow0, activeWidth * sizeof(u32));
      }
    }
  }
  compactEligible = false;
  compactDivider = 0;
  compactMaxY = 0;
}

auto GPU::Scanout::renderLine() -> void {
  if(!displayCountLatched || !displayOutputActive || targetY >= OutputHeight) return;

  u32 first = max(rangeX1, 488u);
  u32 last = pal ? 3300 : 3288;
  if(first >= last || !divider) return;

  u32 firstX = first - 488;
  u32 lastX = last - 488;
  u32 hclock = first;
  if(hclock < rangeX1) {
    firstX++;
    ++hclock;
  }
  if(firstX >= lastX) return;

  u32 startPixel = rangeX1 / divider;
  u32 sourcePixel = hclock / divider - startPixel;
  u32 phase = hclock % divider;
  u32 pixelBytes = depth == 0 ? 2 : 3;
  u32 sourceX = (sourceStartX * 2 + sourcePixel * pixelBytes) & 2047;
  u32 blank = depth == 0 ? 1u << 24 : 0u;

  if(compactEligible) {
    if(disabled) {
      if(compactDivider) {
        compactMaxY = max(compactMaxY, targetY);
        u32* row0 = outputPtr;
        u32 outX = firstX / compactDivider;
        u32 outEnd = lastX / compactDivider;
        while(outX < outEnd && sourcePixel < displayPixelsRemaining) {
          row0[outX++] = blank;
          sourcePixel++;
        }
      }
      return;
    }
    bool canCompact = (divider == 4 || divider == 5 || divider == 7 || divider == 8 || divider == 10)
      && (!compactDivider || divider == compactDivider);
    if(canCompact) {
      compactDivider = divider;
      compactMaxY = max(compactMaxY, targetY);
      u32* row0 = outputPtr;
      u32 outX = firstX / divider;
      u32 outEnd = lastX / divider;
      while(outX < outEnd && sourcePixel < displayPixelsRemaining) {
        u32 color = disabled ? blank : depth == 0
          ? 1u << 24 | (self.vram2D[sourceBase >> 11][sourceX >> 1] & 0x7fff)
          : readRGB24(sourceX);
        row0[outX++] = color;
        sourcePixel++;
        sourceX = (sourceX + pixelBytes) & 2047;
      }
      return;
    }
    expandCompactToFull();
    u32 activeY1 = pal ? 20 : 16;
    targetY = (self.io.vcounter - activeY1) * LineScale + (interlace ? (u32)self.io.field : 0);
    if(targetY >= OutputHeight) return;
    outputPtr = self.screen->pixels(0).data() + targetY * OutputPitch;
  }
  bool duplicate = !interlace && targetY + 1 < OutputHeight;
  u32* row0 = outputPtr;
  u32* row1 = outputPtr + OutputPitch;
  u32 x = firstX;
  while(x < lastX && sourcePixel < displayPixelsRemaining) {
    u32 color = disabled ? blank : depth == 0
      ? 1u << 24 | (self.vram2D[sourceBase >> 11][sourceX >> 1] & 0x7fff)
      : readRGB24(sourceX);
    u32* out = row0 + x;
    if(phase == 0 && x + divider <= lastX) {
      switch(divider) {
      case 4: for(u32 i = 0; i < 4; i++) out[i] = color; break;
      case 5: for(u32 i = 0; i < 5; i++) out[i] = color; break;
      case 7: for(u32 i = 0; i < 7; i++) out[i] = color; break;
      case 8: for(u32 i = 0; i < 8; i++) out[i] = color; break;
      case 10: for(u32 i = 0; i < 10; i++) out[i] = color; break;
      default: for(u32 i = 0; i < divider; i++) out[i] = color; break;
      }
      x += divider;
      sourcePixel++;
      sourceX = (sourceX + pixelBytes) & 2047;
      continue;
    }
    u32 run = min(divider - phase, lastX - x);
    for(u32 i = 0; i < run; i++) out[i] = color;
    x += run;
    phase += run;
    if(phase >= divider) {
      phase -= divider;
      sourcePixel++;
      sourceX = (sourceX + pixelBytes) & 2047;
    }
  }
  if(duplicate && x > firstX) memcpy(row1 + firstX, row0 + firstX, (x - firstX) * sizeof(u32));
}

alwaysinline auto GPU::Scanout::flushPixel(u32 hclock) -> void {
  if(!lineVisible || !hasPrevPixel || !displayOutputActive) return;
  u32 activeX1 = 488;
  u32 activeX2 = pal ? 3300 : 3288;
  u32 start = max(prevPixelStart, (u32)self.io.displayRangeX1);
  start = max(start, activeX1);
  u32 end = min(hclock, activeX2);
  if(end > start && targetY < OutputHeight) {
    u32 first = start - activeX1;
    u32 last = end - activeX1;
    u32 color = self.io.displayDisable ? (depth == 0 ? 1u << 24 : 0u) : prevPixelColor;
    if(last > first) {
      if(!interlace && targetY + 1 < OutputHeight) {
        for(u32 x = first; x < last; x++) {
          outputPtr[x] = color;
          outputPtr[OutputPitch + x] = color;
        }
      } else {
        memory::fill<u32>(outputPtr + first, last - first, color);
      }
    }
  }
  prevPixelStart = hclock;
}

alwaysinline auto GPU::Scanout::pixel(u32 hclock) -> void {
  u32 rangeX1 = self.io.displayRangeX1;
  if(hclock < rangeX1) {
    if(hasPrevPixel) prevPixelStart = hclock;
    return;
  }
  if(!displayOutputActive) return;

  bool consume = hasPrevPixel && hclock > prevPixelStart;
  flushPixel(hclock);
  if(consume) {
    if(displayPixelsRemaining) --displayPixelsRemaining;
    if(!displayPixelsRemaining) displayOutputActive = false;
  }
  if(!displayOutputActive) return;

  u32 lineStartX = sourceStartX;
  u32 sourceX = (lineStartX * 2 + srcPixelX * (depth == 0 ? 2 : 3)) & 2047;
  if(depth == 0) {
    prevPixelColor = 1 << 24 | (self.vram2D[sourceBase >> 11][sourceX >> 1] & 0x7fff);
  } else {
    prevPixelColor = readRGB24(sourceX);
  }

  prevPixelStart = hclock;
  hasPrevPixel = true;
  srcPixelX++;
}

auto GPU::Scanout::lineEnd() -> void {
  if(!lineVisible) return;
  if(accurate) flushPixel(pal ? 3300 : 3288);
  else renderLine();

  hasPrevPixel = false;
  displayOutputActive = false;
  displayPixelsRemaining = 0;
}

auto GPU::Scanout::power() -> void {
  depth = 0;
  dotclock = 10;
  rangeY1 = 16;
  rangeY2 = 256;
  interlace = false;
  interleaved = false;
  pal = false;
  accurate = false;
  disabled = true;
  rangeX1 = 0;
  divider = 10;
  lineVisible = false;
  targetY = 0;
  sourceBase = 0;
  sourceStartX = 0;
  srcPixelX = 0;
  outputPtr = nullptr;
  displayCountLatched = false;
  displayOutputActive = false;
  displayPixelsRemaining = 0;
  hasPrevPixel = false;
  prevPixelStart = 0;
  prevPixelColor = 0;
  compactEligible = !self.pixelAccuracySetting->value();
  compactDivider = 0;
  compactMaxY = 0;
}
