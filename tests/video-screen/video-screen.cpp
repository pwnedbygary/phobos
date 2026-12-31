//The shared screen's interframe blending (ares/ares/node/video/screen.cpp's Screen::refresh, as the desktop
//program builds and links it: phobos_core's objects; CMakeLists.txt's target video-screen, which ctest runs).
//Blending averages each frame's pixels against the frame before them, for the LCD translucency effects the
//systems fake with translucent overlays. Two bugs left 4-5 frame exponential smear trails and stepped vertical
//ghost lines along scrolling tile edges: the average read the already-blended _output back (auto a = *target),
//so every frame averaged the last average with the new frame — 50% + 25% + 12.5% + ... of every earlier frame,
//and the first frame blended against the fill color instead of showing raw; and (a + b - ((a ^ b) & mask)) >> 1
//overflowed 32 bits once both pixels were opaque, wrapping the alpha to 0x7f. The fix keeps the previous
//frame's own pixels in _interframeHistory — invalidated wherever the history stops meaning anything: power,
//palette, viewport, size, canvas, the toggles — and averages with the deinterlace "Blend" SWAR average,
//(current & previous) + (((current ^ previous) & 0xfefefefe) >> 1), which carries nothing between channels
//and keeps alpha at 0xff. These cases drive the screen through the platform's video() — which copies the
//presented frame under a mutex and wakes the test, so the test reads exactly the frame the video thread
//presented, whether ares::Video::Threaded is true or false — and check the presented pixels exactly: the
//first frame raw, cold and after power(); a white impulse to exact black in two frames with no tail; 30 Hz
//flicker locked to the exact 50/50 average; opaque alpha across the SWAR boundary channels; the toggle off
//and on, power, resize and palette reset starting clean; and a tile scrolling one pixel a frame lighting
//only the current and one-frame-ago pixels.
//usage: video-screen
#include <ares/ares.hpp>

#include <algorithm>
#include <condition_variable>
#include <cstdio>
#include <limits>
#include <mutex>
#include <string>
#include <vector>

namespace ares {
  //what the program's platform gives the core (android/app/src/main/cpp/PhobosRunner.cpp), minus the program:
  //the presented frame is copied out under a mutex and handed to the test thread by condition variable.
  struct TestPlatform : Platform {
    std::mutex mutex;
    std::condition_variable condition;
    bool presented = false;
    std::vector<u32> frame;

    auto video(Node::Video::Screen, const u32* data, u32 pitch, u32 width, u32 height) -> void override {
      std::lock_guard<std::mutex> lock(mutex);
      const u32 stride = pitch / sizeof(u32);
      frame.assign((size_t)width * height, 0);
      for(u32 y = 0; y < height; y++) {
        std::copy_n(data + (size_t)y * stride, width, frame.data() + (size_t)y * width);
      }
      presented = true;
      condition.notify_all();
    }
  };
  static TestPlatform testPlatform;
  Platform* platform = &testPlatform;
}

namespace {

u32 checks = 0;
u32 failures = 0;

auto check(bool ok, const std::string& what) -> void {
  checks++;
  printf("  %s: %s\n", ok ? "ok" : "FAILED", what.c_str());
  if(!ok) failures++;
}

//The palette the test's frames index into: black, white, and the colors the cases below need exactly.
const std::vector<u32> palette = {
  0xff000000,  //0: black
  0xffffffff,  //1: white
  0xffc08040,  //2: the first frame's color
  0xffc86432,  //3: the flicker's lit color
  0xffff0000,  //4: red
  0xfffe01ff,  //5, 6, 7: the SWAR boundary cases
  0xff01fe00,
  0xfffeffff,
};

//A native color as ares's cores give it (ares/gba/ppu/color.cpp): 16 bits per channel, R at bits 32-47,
//G at 16-31, B at 0-15. Screen::refreshPalette() shifts each channel right by 8, so an 8-bit channel c
//must appear as c * 257 to come back as c.
auto native(u32 argb) -> n64 {
  const u32 r = argb >> 16 & 0xff, g = argb >> 8 & 0xff, b = argb & 0xff;
  return (n64)(r * 257) << 32 | (n64)(g * 257) << 16 | (n64)(b * 257);
}

auto filled(u32 color, u32 count) -> std::vector<u32> { return std::vector<u32>(count, color); }

auto checkFrame(const std::vector<u32>& frame, const std::vector<u32>& expected, const std::string& what) -> void {
  checks++;
  size_t wrong = (size_t)-1;
  for(size_t i = 0; i < std::min(frame.size(), expected.size()); i++) {
    if(frame[i] != expected[i]) { wrong = i; break; }
  }
  if(wrong == (size_t)-1 && frame.size() == expected.size()) {
    printf("  ok: %s\n", what.c_str());
    return;
  }
  failures++;
  char text[256];
  if(wrong != (size_t)-1) {
    snprintf(text, sizeof text, "%s: pixel %zu is %08x, expected %08x", what.c_str(), wrong, frame[wrong], expected[wrong]);
  } else {
    snprintf(text, sizeof text, "%s: %zu pixels presented, %zu expected", what.c_str(), frame.size(), expected.size());
  }
  printf("  FAILED: %s\n", text);
}

//A screen of the test's own, with the palette above and the whole canvas as its viewport, so platform->video
//receives every pixel. Interframe blending on, as the Android settings keep it.
struct Harness {
  ares::Node::Video::Screen screen;
  u32 width, height;

  Harness(u32 width, u32 height, bool interframeBlending = true) : width(width), height(height) {
    screen = std::make_shared<ares::Core::Video::Screen>("Video Screen Test", width, height);
    screen->setViewport(0, 0, width, height);
    screen->colors(u32(palette.size()), [](n32 index) -> n64 {
      return index < palette.size() ? native(palette[index]) : native(palette[0]);
    });
    screen->setInterframeBlending(interframeBlending);
  }

  ~Harness() { screen->quit(); }

  //Waits for the frame the video thread presents, however it is scheduled: the platform's video() has
  //already copied it by the time this returns.
  auto present() -> std::vector<u32> {
    std::unique_lock<std::mutex> lock(ares::testPlatform.mutex);
    if(!ares::testPlatform.condition.wait_for(lock, std::chrono::seconds(10), [] { return ares::testPlatform.presented; })) {
      printf("  FAILED: no frame was presented within 10 s\n");
      failures++;
      std::_Exit(1);
    }
    ares::testPlatform.presented = false;
    return ares::testPlatform.frame;
  }

  //Pushes one frame of palette indices and returns the frame the platform was given.
  auto push(std::span<const u32> indices) -> std::vector<u32> {
    auto buffer = screen->pixels(0);
    std::copy_n(indices.data(), indices.size(), buffer.begin());
    screen->frame();
    return present();
  }

  auto push(u32 index) -> std::vector<u32> {
    return push(std::span<const u32>(filled(index, width * height).data(), (size_t)width * height));
  }
};

//1. The first frame shows its own color raw, cold and after power(): the old code blended it against the
//fill color the output buffer was cleared to, so the first frame came out half-lit instead of the frame's color.
auto firstFrame() -> void {
  printf("the first frame shows its own color raw, cold and after power()\n");
  Harness harness(8, 8);
  check(harness.screen->interframeBlending(), "blending on");
  checkFrame(harness.push(2), filled(palette[2], 64), "frame 0 is 0xffc08040 everywhere, not blended against the fill color");
  harness.screen->power();
  checkFrame(harness.push(2), filled(palette[2], 64), "the frame after power() is 0xffc08040 everywhere");
}

//2. A white impulse decays to exact black in two frames, with no tail: the old code averaged the last
//average with each new frame, so a white pixel left 25%, 12.5%, 6.25% ... ghosts for four or five frames,
//and its 32-bit addition wrapped the alpha to 0x7f on the way down.
auto impulse() -> void {
  printf("a white impulse blends to an exact 50/50 average, then to exact black, with no tail\n");
  Harness harness(8, 2);
  checkFrame(harness.push(1), filled(0xffffffff, 16), "frame 0, white raw");
  checkFrame(harness.push(0), filled(0xff7f7f7f, 16), "frame 1, the exact 50/50 blend, alpha 0xff");
  checkFrame(harness.push(0), filled(0xff000000, 16), "frame 2, exact black: no 25%, 12.5% or 6.25% ghost");
}

//3. 30 Hz flicker locks to the exact 50/50 average: alternating the lit and black frames, the old code's
//read-back oscillated the blend between 67% and 33% of the lit color instead of settling at half.
auto flicker() -> void {
  printf("alternating frames lock to the exact 50/50 average, with no 67%%/33%% oscillation\n");
  Harness harness(8, 2);
  checkFrame(harness.push(3), filled(0xffc86432, 16), "frame 0, 0xffc86432 raw");
  for(u32 frame = 1; frame <= 5; frame++) {
    char text[96];
    snprintf(text, sizeof text, "frame %u, the exact 50/50 average of 0xffc86432 and black", frame);
    checkFrame(harness.push(frame & 1 ? 0 : 3), filled(0xff643219, 16), text);
  }
}

//4. Opaque alpha survives the average, and the channels average without carrying between them: the SWAR
//average's boundary cases, each against the exact per-channel floor((a + b) / 2).
auto alphaAndChannels() -> void {
  printf("alpha stays 0xff and the channels average without carrying between them\n");
  Harness harness(8, 2);
  checkFrame(harness.push(1), filled(0xffffffff, 16), "frame 0, white raw");
  checkFrame(harness.push(1), filled(0xffffffff, 16), "frame 1, white over white: alpha stays 0xff (the old 32-bit addition wrapped it to 0x7f)");
  checkFrame(harness.push(5), filled(0xfffe80ff, 16), "frame 2, 0xfffe01ff over white: each channel the floor of its average");
  checkFrame(harness.push(6), filled(0xff7f7f7f, 16), "frame 3, 0xff01fe00 over 0xfffe01ff: 0xff7f7f7f, alpha 0xff");
  checkFrame(harness.push(1), filled(0xff80fe7f, 16), "frame 4, white over 0xff01fe00: 0xff80fe7f");
  checkFrame(harness.push(7), filled(0xfffeffff, 16), "frame 5, 0xfffeffff over white: 0xfffeffff, no channel carry or borrow");
}

//5. Toggling blending off and on again starts from a clean history: the frame with blending off is raw, and
//the next frame with blending on is raw too, not blended against the old frame or a stale history.
auto toggle() -> void {
  printf("blending toggled off and on again starts from a clean history\n");
  Harness harness(8, 2);
  checkFrame(harness.push(1), filled(0xffffffff, 16), "frame 0, white raw");
  harness.screen->setInterframeBlending(false);
  checkFrame(harness.push(0), filled(0xff000000, 16), "with blending off, black raw");
  harness.screen->setInterframeBlending(true);
  checkFrame(harness.push(4), filled(0xffff0000, 16), "with blending on again, red raw: not blended against the old white or a stale history");
}

//6. power(), a size change, a canvas change and a palette reset all start blending from a clean history:
//the next frame is raw, with no ghost of the frame before the reset, and nothing reads past a resized canvas.
auto resets() -> void {
  printf("power, a size change, a canvas change and a palette reset all start blending from a clean history\n");
  {
    Harness harness(8, 2);
    checkFrame(harness.push(1), filled(0xffffffff, 16), "frame 0, white raw");
    harness.screen->power();
    checkFrame(harness.push(4), filled(0xffff0000, 16), "after power(), red raw with no ghost of the white frame");
  }
  {
    Harness harness(8, 2);
    checkFrame(harness.push(1), filled(0xffffffff, 16), "frame 0, white raw");
    harness.screen->setSize(16, 2);
    checkFrame(harness.push(4), filled(0xffff0000, 16), "after setSize, red raw");
  }
  {
    Harness harness(8, 2);
    checkFrame(harness.push(1), filled(0xffffffff, 16), "frame 0, white raw");
    harness.width = 16;
    harness.screen->setCanvasGeometry(16, 2, 16, 2, 1.0, 1.0);
    checkFrame(harness.push(4), filled(0xffff0000, 32), "after setCanvasGeometry to 16x2, red raw over the whole new canvas");
  }
  {
    Harness harness(8, 2);
    checkFrame(harness.push(1), filled(0xffffffff, 16), "frame 0, white raw");
    harness.screen->resetPalette();
    checkFrame(harness.push(4), filled(0xffff0000, 16), "after resetPalette, red raw");
  }
}

//7. A tile scrolling one pixel a frame — the RP6 GBA case: only the current and the one-frame-ago pixels are
//lit; the pixels two or more frames behind (x0 and x1 by the last frame, lit by the tile at frames 0 and 1)
//stay black, where the old read-back decay left them lit for four or five frames.
auto scrollingTile() -> void {
  printf("a tile scrolling one pixel a frame lights only the current and the one-frame-ago pixels\n");
  Harness harness(8, 1);
  const std::vector<u32> expected[] = {
    {0xffffffff, 0xffffffff, 0xffffffff, 0xffffffff, 0xff000000, 0xff000000, 0xff000000, 0xff000000},
    {0xff7f7f7f, 0xffffffff, 0xffffffff, 0xffffffff, 0xff7f7f7f, 0xff000000, 0xff000000, 0xff000000},
    {0xff000000, 0xff7f7f7f, 0xffffffff, 0xffffffff, 0xffffffff, 0xff7f7f7f, 0xff000000, 0xff000000},
    {0xff000000, 0xff000000, 0xff7f7f7f, 0xffffffff, 0xffffffff, 0xffffffff, 0xff7f7f7f, 0xff000000},
  };
  for(u32 frame = 0; frame < 4; frame++) {
    std::vector<u32> indices(8, 0);
    for(u32 x = frame; x < frame + 4; x++) indices[x] = 1;
    char text[96];
    snprintf(text, sizeof text, "frame %u, the tile at x=%u-%u with half-lit edges only at the step", frame, frame, frame + 3);
    checkFrame(harness.push(indices), expected[frame], text);
  }
}

}

int main() {
  firstFrame();
  impulse();
  flicker();
  alphaAndChannels();
  toggle();
  resets();
  scrollingTile();
  printf("video-screen: %u checks, %u failed\n", checks, failures);
  return failures ? 1 : 0;
}