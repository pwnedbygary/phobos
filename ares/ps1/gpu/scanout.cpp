static alwaysinline auto loadRGB24Row(const u8* row, u32 sourceX) -> u32 {
  if(likely(sourceX <= 2044)) {
    u32 value;
    memcpy(&value, row + sourceX, sizeof(value));
    return value & 0x00ff'ffff;
  }
  return row[sourceX] | row[(sourceX + 1) & 2047] << 8 | row[(sourceX + 2) & 2047] << 16;
}

static alwaysinline auto fillColorRun(u32* destination, u32 color, u32 count) -> void {
#if defined(__aarch64__)
  uint32x4_t lanes = vdupq_n_u32(color);
  u32 index = 0;
  for(; index + 4 <= count; index += 4) vst1q_u32(destination + index, lanes);
  for(; index < count; index++) destination[index] = color;
#else
  for(u32 index = 0; index < count; index++) destination[index] = color;
#endif
}

template<u32 Div>
static alwaysinline auto expandCompactRow(const u32* source, u32* destination, u32 count) -> void {
  for(s32 x = (s32)count - 1; x >= 0; x--) {
    u32 color = source[(u32)x];
    u32* out = destination + (u32)x * Div;
#if defined(__aarch64__)
    uint32x4_t lanes = vdupq_n_u32(color);
    if constexpr(Div == 4) {
      vst1q_u32(out, lanes);
    } else if constexpr(Div == 5) {
      vst1q_u32(out, lanes);
      out[4] = color;
    } else if constexpr(Div == 7) {
      vst1q_u32(out, lanes);
      out[4] = color;
      out[5] = color;
      out[6] = color;
    } else if constexpr(Div == 8) {
      vst1q_u32(out, lanes);
      vst1q_u32(out + 4, lanes);
    } else if constexpr(Div == 10) {
      vst1q_u32(out, lanes);
      vst1q_u32(out + 4, lanes);
      out[8] = color;
      out[9] = color;
    } else {
      for(u32 i = 0; i < Div; i++) out[i] = color;
    }
#else
    for(u32 i = 0; i < Div; i++) out[i] = color;
#endif
  }
}

static alwaysinline auto expandCompactRowDispatch(const u32* source, u32* destination, u32 count, u32 div) -> void {
  switch(div) {
  case 4: expandCompactRow<4>(source, destination, count); break;
  case 5: expandCompactRow<5>(source, destination, count); break;
  case 7: expandCompactRow<7>(source, destination, count); break;
  case 8: expandCompactRow<8>(source, destination, count); break;
  case 10: expandCompactRow<10>(source, destination, count); break;
  default:
    for(s32 x = (s32)count - 1; x >= 0; x--) {
      u32 color = source[(u32)x];
      u32* out = destination + (u32)x * div;
      for(u32 i = 0; i < div; i++) out[i] = color;
    }
    break;
  }
}

alwaysinline auto GPU::Scanout::readRGB24(u32 sourceX) -> u32 {
  auto* row = self.vram.data + sourceBase;
  return loadRGB24Row(row, sourceX);
}

auto GPU::Scanout::queue() -> void {
  self.refreshed = true;
  syncedThisFrame = false;

  const bool directPresent = self.vulkan && !self.pixelAccuracySetting->value() && self.vulkanCanPresent();
  if(directPresent) self.vulkanPresentSynchronize();
  else self.renderer.synchronize();
  if(directPresent) {
    compactEligible = false;
    compactDivider = 0;
    compactMaxY = 0;
  }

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
  bool presentedDirectly = false;
  if(directPresent) presentedDirectly = self.vulkanPresentScanoutFrame();
  //Only tell Screen the frame went straight to the swapchain when presentation actually succeeded; a failed
  //present leaves passthrough false so this frame's CPU scanout is shown instead.
  self.screen->setPassthrough(presentedDirectly);
  self.screen->frame();

  compactEligible = directPresent ? false : (!self.pixelAccuracySetting->value() && (!pal || !self.screen->overscan()));
  compactDivider = 0;
  compactMaxY = 0;
  scheduler.exit(Event::Frame);
}

auto GPU::Scanout::lineStart() -> void {
  directScanout = self.vulkan && self.rendererVulkanPresenting() && !self.pixelAccuracySetting->value();
  if(directScanout) {
    compactEligible = false;
    compactDivider = 0;
    compactMaxY = 0;
  } else if(self.vulkan && self.rendererVulkanActive() && !syncedThisFrame) {
    //At most one GPU->host sync per frame for the legitimate CPU scanout path (accurate scanout or
    //a fallback); never per scanline. The direct-Vulkan path above never reaches this branch.
    syncedThisFrame = true;
    self.scanoutSyncCount++;
    self.vramSyncToHostIfDirty();
  }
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
      expandCompactRowDispatch(row, row, compactWidth, div);
    }
  } else {
    for(s32 y = (s32)compactMaxY; y >= 0; y--) {
      u32* srcRow = base + (u32)y * OutputPitch;
      u32 dstY = (u32)y * LineScale;
      if(dstY >= OutputHeight) continue;
      u32* dstRow0 = base + dstY * OutputPitch;
      expandCompactRowDispatch(srcRow, dstRow0, compactWidth, div);
      if(dstY + 1 < OutputHeight) {
        memcpy(dstRow0 + OutputPitch, dstRow0, activeWidth * sizeof(u32));
      }
    }
  }
  compactEligible = false;
  compactDivider = 0;
  compactMaxY = 0;
  directScanout = false;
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
        u32 count = outEnd > outX ? outEnd - outX : 0;
        if(sourcePixel >= displayPixelsRemaining) count = 0;
        else count = min(count, displayPixelsRemaining - sourcePixel);
        fillColorRun(row0 + outX, blank, count);
      }
      return;
    }
    bool canCompact = (divider == 4 || divider == 5 || divider == 7 || divider == 8 || divider == 10)
      && (!compactDivider || divider == compactDivider);
    if(canCompact) {
      compactDivider = divider;
      compactMaxY = max(compactMaxY, targetY);
      u32 outX = firstX / divider;
      u32 outEnd = lastX / divider;
      u32 count = outEnd > outX ? outEnd - outX : 0;
      if(sourcePixel >= displayPixelsRemaining) count = 0;
      else count = min(count, displayPixelsRemaining - sourcePixel);
      u32* output = outputPtr + outX;
      if(depth == 0) {
        const u16* vramRow = self.vram2D[sourceBase >> 11];
        u32 sx = sourceX;
        u32 index = 0;
#if defined(__aarch64__)
        const uint16x8_t mask = vdupq_n_u16(0x7fff);
        const uint32x4_t high = vdupq_n_u32(1u << 24);
#endif
        while(index + 8 <= count) {
          u32 halfX = sx >> 1;
          if(halfX + 8 <= 1024) {
#if defined(__aarch64__)
            uint16x8_t raw = vandq_u16(vld1q_u16((const uint16_t*)(vramRow + halfX)), mask);
            uint32x4_t lo = vorrq_u32(vmovl_u16(vget_low_u16(raw)), high);
            uint32x4_t hi = vorrq_u32(vmovl_u16(vget_high_u16(raw)), high);
            vst1q_u32(output + index, lo);
            vst1q_u32(output + index + 4, hi);
#else
            for(u32 k = 0; k < 8; k++) {
              output[index + k] = (1u << 24) | (vramRow[halfX + k] & 0x7fff);
            }
#endif
            index += 8;
            sx = (sx + 16) & 2047;
          } else {
            u32 run = min(count - index, 1024 - halfX);
            for(u32 k = 0; k < run; k++) {
              output[index + k] = (1u << 24) | (vramRow[halfX + k] & 0x7fff);
            }
            index += run;
            sx = (sx + (run << 1)) & 2047;
          }
        }
        for(; index < count; index++) {
          output[index] = (1u << 24) | (vramRow[sx >> 1] & 0x7fff);
          sx = (sx + 2) & 2047;
        }
      } else {
        const u8* vramRow = self.vram.data + sourceBase;
        u32 sx = sourceX;
        u32 index = 0;
        while(index + 8 <= count) {
          if(sx <= 2024) {
            const u8* p = vramRow + sx;
            u32 w0, w1, w2, w3, w4, w5;
            memcpy(&w0, p +  0, sizeof(w0));
            memcpy(&w1, p +  4, sizeof(w1));
            memcpy(&w2, p +  8, sizeof(w2));
            memcpy(&w3, p + 12, sizeof(w3));
            memcpy(&w4, p + 16, sizeof(w4));
            memcpy(&w5, p + 20, sizeof(w5));
            output[index + 0] = w0 & 0x00ff'ffff;
            output[index + 1] = (w0 >> 24) | ((w1 & 0xffff) << 8);
            output[index + 2] = (w1 >> 16) | ((w2 & 0xff) << 16);
            output[index + 3] = (w2 >> 8) & 0x00ff'ffff;
            output[index + 4] = w3 & 0x00ff'ffff;
            output[index + 5] = (w3 >> 24) | ((w4 & 0xffff) << 8);
            output[index + 6] = (w4 >> 16) | ((w5 & 0xff) << 16);
            output[index + 7] = (w5 >> 8) & 0x00ff'ffff;
            index += 8;
            sx = (sx + 24) & 2047;
          } else {
            output[index++] = loadRGB24Row(vramRow, sx);
            sx = (sx + 3) & 2047;
          }
        }
        for(; index < count; index++) {
          output[index] = loadRGB24Row(vramRow, sx);
          sx = (sx + 3) & 2047;
        }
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
  const u16* vramRow15 = self.vram2D[sourceBase >> 11];
  const u8* vramRow24 = self.vram.data + sourceBase;
  u32 x = firstX;
  while(x < lastX && sourcePixel < displayPixelsRemaining) {
    u32 color = disabled ? blank
      : depth == 0 ? (1u << 24) | (vramRow15[sourceX >> 1] & 0x7fff)
      : loadRGB24Row(vramRow24, sourceX);
    u32* out = row0 + x;
    if(phase == 0 && x + divider <= lastX) {
      switch(divider) {
      case 4: fillColorRun(out, color, 4); break;
      case 5: fillColorRun(out, color, 5); break;
      case 7: fillColorRun(out, color, 7); break;
      case 8: fillColorRun(out, color, 8); break;
      case 10: fillColorRun(out, color, 10); break;
      default: fillColorRun(out, color, divider); break;
      }
      x += divider;
      sourcePixel++;
      sourceX = (sourceX + pixelBytes) & 2047;
      continue;
    }
    u32 run = min(divider - phase, lastX - x);
    fillColorRun(out, color, run);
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
  if(directScanout) {
    hasPrevPixel = false;
    displayOutputActive = false;
    displayPixelsRemaining = 0;
    return;
  }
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
  directScanout = false;
  syncedThisFrame = false;
}
