#include <ps1/ps1.hpp>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <thread>
#if defined(__aarch64__)
  #include <arm_neon.h>
#endif
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <filesystem>
#include <fstream>
#include <span>
#include <mutex>
#include <string>
#include <vector>
#if !defined(VK_NO_PROTOTYPES)
  #define VK_NO_PROTOTYPES
#endif
#include <vulkan/vulkan.h>
#if defined(__ANDROID__)
  #include <vulkan/vulkan_android.h>
  #include <android/native_window.h>
  #include <android/log.h>
  #include <time.h>
#endif
#include "shaders/shaders.hpp"

namespace ares::PlayStation {

GPU gpu;

GPU::~GPU() {
  shutdownVulkan();
}

auto GPU::Stats::reset() -> void {
  finishWaitCount.store(0, std::memory_order_relaxed);
  finishWaitNs.store(0, std::memory_order_relaxed);
  syncWaitCount.store(0, std::memory_order_relaxed);
  syncWaitNs.store(0, std::memory_order_relaxed);
  syncSpins.store(0, std::memory_order_relaxed);
  syncSleeps.store(0, std::memory_order_relaxed);
  rendererIdleSpins.store(0, std::memory_order_relaxed);
  rendererIdleSleeps.store(0, std::memory_order_relaxed);
  fillActiveClocks.store(0, std::memory_order_relaxed);
  stepFillCalls.store(0, std::memory_order_relaxed);
  mainInnerIterations.store(0, std::memory_order_relaxed);
  threadSyncRounds.store(0, std::memory_order_relaxed);
  dmaCanSkipWaitCalls.store(0, std::memory_order_relaxed);
  queueFullWaits.store(0, std::memory_order_relaxed);
  periodicReports.store(0, std::memory_order_relaxed);
  elapsedClocks = 0;
}

auto GPU::Stats::report(const char* reason) -> void {
  auto get = [](const std::atomic<u64>& counter) -> u64 {
    return counter.load(std::memory_order_relaxed);
  };
  std::fprintf(stderr,
    "PHOBOS_PS1_GPU_STATS%s%s: finishWaits=%llu finishWaitNs=%llu syncWaits=%llu syncWaitNs=%llu "
    "syncSpins=%llu syncSleeps=%llu rendererIdleSpins=%llu rendererSleeps=%llu fillActiveClocks=%llu "
    "stepFillCalls=%llu mainInnerIterations=%llu threadSyncRounds=%llu dmaCanSkipWait=%llu "
    "queueFullWaits=%llu\n",
    reason ? " " : "", reason ? reason : "",
    (unsigned long long)get(finishWaitCount),
    (unsigned long long)get(finishWaitNs),
    (unsigned long long)get(syncWaitCount),
    (unsigned long long)get(syncWaitNs),
    (unsigned long long)get(syncSpins),
    (unsigned long long)get(syncSleeps),
    (unsigned long long)get(rendererIdleSpins),
    (unsigned long long)get(rendererIdleSleeps),
    (unsigned long long)get(fillActiveClocks),
    (unsigned long long)get(stepFillCalls),
    (unsigned long long)get(mainInnerIterations),
    (unsigned long long)get(threadSyncRounds),
    (unsigned long long)get(dmaCanSkipWaitCalls),
    (unsigned long long)get(queueFullWaits));
}

#include "io.cpp"
#include "gp0.cpp"
#include "gp1.cpp"
#include "renderer.cpp"
#include "vulkan.cpp"
#include "scanout.cpp"
#include "debugger.cpp"
#include "serialization.cpp"

auto GPU::load(Node::Object parent) -> void {
  node = parent->append<Node::Object>("GPU");
  pixelAccuracySetting = node->append<Node::Setting::Boolean>("Pixel Accuracy", pixelAccuracy);

  screen = node->append<Node::Video::Screen>("Screen", Scanout::OutputPitch, Scanout::OutputHeight);
  screen->colors((1 << 24) + (1 << 15), [&](n32 color) -> n64 {
    if(color < (1 << 24)) {
      u64 a = 65535;
      u64 r = image::normalize(color >>  0 & 255, 8, 16);
      u64 g = image::normalize(color >>  8 & 255, 8, 16);
      u64 b = image::normalize(color >> 16 & 255, 8, 16);
      return a << 48 | r << 32 | g << 16 | b << 0;
    } else {
      u64 a = 65535;
      u64 r = image::normalize(color >>  0 & 31, 5, 16);
      u64 g = image::normalize(color >>  5 & 31, 5, 16);
      u64 b = image::normalize(color >> 10 & 31, 5, 16);
      return a << 48 | r << 32 | g << 16 | b << 0;
    }
  });
  screen->setSize(Scanout::OutputPitch, Scanout::OutputHeight);

  vram.allocate(1_MiB);
  for(u32 y : range(512)) {
    vram2D[y] = (u16*)&vram.data[y * 2048];
  }

  debugger.load(node);

  rendererRequestVulkan = system.rendererVulkan;
  rendererInitTried = false;

  generateTables();
}

auto GPU::unload() -> void {
  if(stats.enabled.load(std::memory_order_relaxed)) stats.report("final");
  renderer.kill();
  vulkanSetWindow(nullptr);
  shutdownVulkan();
  rendererRequestVulkan = false;
  rendererInitTried = false;
  debugger = {};
  vram.reset();
  node->remove(screen);
  screen.reset();
  pixelAccuracySetting.reset();
  node.reset();
}

auto GPU::main() -> void {
  u32 htotal = nextHtotal();
  u32 timerHblankClock = min(hblankStart(), htotal);
  io.hcounter = 0;

  io.dotcounter = 0;
  io.hblankClock = timerHblankClock;
  io.lineClocks = htotal;
  io.hblankFired = timerHblankClock >= htotal;
  scanout.lineStart();

  step(htotal);
  if(io.hcounter != htotal) return;
  io.hcounter = htotal;
  scanout.lineEnd();
  timer.hsync(0);
  io.hcounter = 0;

  bool frameEnd = ++io.vcounter >= vtotal();
  if(frameEnd) {
    io.vcounter = 0;
    if(io.interlace) io.field = !io.field;
    frame();
  }

  if(io.vcounter == vstart()) {
    timer.vsync(0);
    interrupt.lower(Interrupt::Vblank);
  }

  if(io.vcounter == vend() && !interrupt.vblank.line) {
    io.displayField = io.interlace ? !io.field : false;
    timer.vsync(1);
    interrupt.raise(Interrupt::Vblank);
    scanout.queue();
  }

  if(frameEnd) {
    if(!refreshed) scanout.queue();
    refreshed = false;
  }
}

auto GPU::nextHtotal() -> u32 {
  u32 scale = halfLine() ? 1 : 2;
  u64 numerator = htotalNumerator() * scale + io.htotalRemainder;
  u32 denominator = htotalDenominator() * 2;
  u32 htotal = numerator / denominator;
  io.htotalRemainder = numerator % denominator;
  return htotal;
}

auto GPU::frame() -> void {
  display.dotclock = dotclockDivider();
  display.width = displayWidth();

  if(io.verticalResolution && io.interlace) {
    display.height = io.videoMode ? 512 : 480;
    display.interlace = 1;
  } else {
    display.height = io.videoMode ? 256 : 240;
    display.interlace = 0;
  }
}

auto GPU::statsAdvance(u64 clocks) -> void {
  if(!stats.enabled.load(std::memory_order_relaxed)) return;
  //One real second is one second of GPU dot clocks (~53,693,175 Hz NTSC), not the scheduler's
  //infinite sentinel Thread::Second. Guard a missing/zero frequency with the NTSC nominal clock.
  const u64 gpuFrequency = system.gpuFrequency() ? system.gpuFrequency() : 53'693'175u;
  stats.elapsedClocks += clocks;
  if(stats.elapsedClocks >= gpuFrequency) {
    stats.elapsedClocks -= gpuFrequency;
    stats.periodicReports.fetch_add(1, std::memory_order_relaxed);
    stats.report("periodic");
  }
}

auto GPU::step(u32 clocks) -> void {
  static constexpr u32 SyncQuantum = 128;
  const bool statsEnabled = stats.enabled.load(std::memory_order_relaxed);
  if(unlikely(statsEnabled)) statsAdvance(clocks);

  bool timerDotclock = timer.timers[0].clock == 1;
  const bool needsPixelStepping = timerDotclock || scanout.lineVisible || io.dividerClocks;
  const u64 gpuScalar = scalar();
  const bool lineVisible = scanout.lineVisible;
  const bool scanoutAccurate = scanout.accurate;
  const u32 hblankClock = io.hblankClock;

  auto advanceCounter = [](i32& counter, u32 stepClocks, u32 div) -> void {
    if(div == 0) return;
    if(counter < (s32)div) {
      u32 first = div - counter;
      if(stepClocks < first) {
        counter += stepClocks;
      } else {
        counter = (stepClocks - first) % div;
      }
    } else {
      u32 first = (16 - counter) + div;
      if(stepClocks < first) {
        counter = (counter + stepClocks) & 15;
      } else {
        counter = (stepClocks - first) % div;
      }
    }
  };

  if(needsPixelStepping) {
    u32 syncClocks = 0;
    bool skipDMAWait = false;
    while(clocks) {
      if(unlikely(statsEnabled)) stats.mainInnerIterations.fetch_add(1, std::memory_order_relaxed);
      timerDotclock = timer.timers[0].clock == 1;
      bool stableSpan = lineVisible && !io.dividerClocks
        && (scanout.displayCountLatched || (!scanoutAccurate && !timerDotclock));
      u32 stepClocks = clocks;
      if(lineVisible) {
        if(!syncClocks) {
          skipDMAWait = dma.canSkipWait();
          u64 dmaDeadline = skipDMAWait ? cpu.clock() : dma.clock();
          u64 deadline = min(cpu.clock(), dmaDeadline, spu.clock(), mdec.clock());
          syncClocks = 1;
          if(deadline >= clock()) {
            u64 delta = deadline - clock();
            if(delta >= (u64)clocks * gpuScalar) {
              syncClocks = clocks;
            } else {
              syncClocks = (u32)(delta / gpuScalar) + 1;
            }
          }
        }
        stepClocks = min(stepClocks, syncClocks);
        if(!scanout.displayCountLatched) {
          u32 start = io.displayRangeX1;
          stepClocks = min(stepClocks, start > io.hcounter ? start - io.hcounter : 1u);
        }
      }
      if(io.dividerClocks || (fill.active && lineVisible && scanoutAccurate)
      || (io.pcounter == 0 && (latch.ready || !fifo.empty()))) stepClocks = 1;
      if(io.pcounter > 0) stepClocks = min<u32>(stepClocks, (u32)io.pcounter);
      if(!io.dividerClocks && !stableSpan) {
        u32 div = dotclockDivider();
        if(div == 0) div = 1;
        u32 toMatch = io.timerDotcounter < (s32)div ? div - io.timerDotcounter : (16 - io.timerDotcounter) + div;
        stepClocks = min(stepClocks, toMatch);
        u32 displayMatch = io.dotcounter < (s32)div ? div - io.dotcounter : 16 - io.dotcounter + div;
        stepClocks = min(stepClocks, displayMatch);
      }
      if(!io.hblankFired && io.hcounter < hblankClock) stepClocks = min(stepClocks, hblankClock - io.hcounter);

      clocks -= stepClocks;
      if(stableSpan) {
        u32 div = dotclockDivider();
        if(!div) div = 1;
        if(scanoutAccurate) {
          u32 first = io.dotcounter < (s32)div ? div - io.dotcounter : 16 - io.dotcounter + div;
          u32 end = io.hcounter + stepClocks;
          for(u32 edge = io.hcounter + first; edge <= end; edge += div) scanout.pixel(edge);
        }

        if(timerDotclock) {
          u32 timerFirst = io.timerDotcounter < (s32)div ? div - io.timerDotcounter : 16 - io.timerDotcounter + div;
          if(stepClocks >= timerFirst) timer.timers[0].step(1 + (stepClocks - timerFirst) / div);
        }
        advanceCounter(io.dotcounter, stepClocks, div);
        advanceCounter(io.timerDotcounter, stepClocks, div);
        if(!scanout.displayCountLatched) scanout.clock(io.hcounter + stepClocks);
      } else {
        if(io.dividerClocks) advanceDivider();
        io.dotcounter = (io.dotcounter + stepClocks) & 15;
        io.timerDotcounter = (io.timerDotcounter + stepClocks) & 15;

        if(lineVisible) scanout.clock(io.hcounter + stepClocks);

        u32 displayDiv = dotclockDivider();
        if(displayDiv == 0) displayDiv = 1;

        if(io.dotcounter == (s32)displayDiv) {
          u32 pixelClock = io.hcounter + stepClocks;
          io.dotcounter = 0;
          if(lineVisible && scanoutAccurate) scanout.pixel(pixelClock);
        }

        u32 timerDiv = dotclockDivider();
        if(timerDiv == 0) timerDiv = 1;
        if(io.timerDotcounter == (s32)timerDiv) {
          io.timerDotcounter = 0;
          if(timerDotclock) timer.timers[0].step();
        }

      }

      io.hcounter += stepClocks;

      if(!io.hblankFired && io.hcounter >= io.hblankClock) {
        io.hblankFired = true;
        timer.hsync(1);
      }

      if(unlikely(fill.active)) stepFill(stepClocks);
      Thread::step(stepClocks);

      if(lineVisible) dma.skipBusWait(clock(), skipDMAWait);
      io.pcounter -= stepClocks;
      if(io.pcounter < 0) io.pcounter = 0;
      if(io.pcounter == 0) finishPendingRender();
      if(io.pcounter == 0 && (latch.ready || !fifo.empty())) {
        stepFifo();
        if(lineVisible) syncClocks = stepClocks;
      }
      u32 hcounter = io.hcounter;
      if(lineVisible) {
        syncClocks -= stepClocks;
        if(!syncClocks) {
          if(unlikely(statsEnabled)) stats.threadSyncRounds.fetch_add(1, std::memory_order_relaxed);
          Thread::synchronize();
        }
      } else {
        if(unlikely(statsEnabled)) stats.threadSyncRounds.fetch_add(1, std::memory_order_relaxed);
        Thread::synchronize();
      }
      if(unlikely(io.hcounter != hcounter)) return;
    }
    return;
  }

  u32 dotDiv = dotclockDivider();
  if(!dotDiv) dotDiv = 1;
  while(clocks) {
    if(unlikely(statsEnabled)) stats.mainInnerIterations.fetch_add(1, std::memory_order_relaxed);
    if(io.dividerClocks) { step(clocks); return; }
    u32 stepClocks = min<u32>(clocks, SyncQuantum);
    if(io.pcounter > 0) stepClocks = min<u32>(stepClocks, (u32)io.pcounter);
    if(!io.hblankFired && io.hcounter + stepClocks > hblankClock) stepClocks = hblankClock - io.hcounter;
    clocks -= stepClocks;

    advanceCounter(io.dotcounter, stepClocks, dotDiv);
    advanceCounter(io.timerDotcounter, stepClocks, dotDiv);

    io.hcounter += stepClocks;

    if(!io.hblankFired && io.hcounter >= io.hblankClock) {
      io.hblankFired = true;
      timer.hsync(1);
    }

    if(unlikely(fill.active)) stepFill(stepClocks);
    Thread::step(stepClocks);
    io.pcounter -= stepClocks;
    if(io.pcounter < 0) io.pcounter = 0;
    if(io.pcounter == 0) finishPendingRender();
    if(io.pcounter == 0 && (latch.ready || !fifo.empty())) stepFifo();
    u32 hcounter = io.hcounter;
    if(unlikely(statsEnabled)) stats.threadSyncRounds.fetch_add(1, std::memory_order_relaxed);
    Thread::synchronize();
    if(unlikely(io.hcounter != hcounter)) return;
  }
}

auto GPU::setVulkanPresentDeadlineNs(u64 deadlineNs) -> void {
  vulkanPresentDeadlineNs.store(deadlineNs, std::memory_order_relaxed);
}

auto GPU::power(bool reset) -> void {
  vulkanPresentDeadlineNs.store(0, std::memory_order_relaxed);
  Thread::create(system.gpuFrequency(), std::bind_front(&GPU::main, this));
  screen->power();
  refreshed = false;
  scanoutSyncCount = 0;

  random.array({vram.data, vram.size});
  display.dotclock = 10;
  display.width = 256;
  display.height = 240;
  display.interlace = 0;
  display.previous.x = 0;
  display.previous.y = 0;
  display.previous.width = 0;
  display.previous.height = 0;
  io = {};
  pendingTextureTiming = false;
  pendingTextureSequence = 0;
  fill = {};
  fifo = {};
  ingress = {};
  latch = {};
  queue.gp0 = {};
  queue.gp1 = {};

  frame();
  renderer.power(true);
  if(vulkan) vulkanCaptureCachesBeforeReset();
  invalidateCache();
  scanout.power();
  if(!vulkan && rendererRequestVulkan && !rendererInitTried) initializeVulkan();
  if(vulkan) vulkan->resetFromCpu();
}

auto GPU::advanceDivider() -> void {
  io.dividerPipeline[2] = io.dividerPipeline[1];
  io.dividerPipeline[1] = io.dividerPipeline[0];
  io.dividerPipeline[0] = rawDotclockDivider();
  --io.dividerClocks;
}

}
