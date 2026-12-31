#pragma once
struct Screen : Video {
  DeclareClass(Screen, "video.screen")
  using Video::Video;

  Screen(string name = {}, u32 width = 0, u32 height = 0);
  ~Screen();
  auto main(uintptr_t) -> void;
  auto quit() -> void;
  auto power() -> void;

  auto canvasWidth() const -> u32 { return _canvasWidth; }
  auto canvasHeight() const -> u32 { return _canvasHeight; }
  auto viewportX() const -> u32 { return _viewportX; }
  auto viewportY() const -> u32 { return _viewportY; }
  auto viewportWidth() const -> u32 { return _viewportWidth; }
  auto viewportHeight() const -> u32 { return _viewportHeight; }
  auto width() const -> u32 { return _width; }
  auto height() const -> u32 { return _height; }
  auto scaleX() const -> f64 { return _scaleX.load(std::memory_order_relaxed); }
  auto scaleY() const -> f64 { return _scaleY.load(std::memory_order_relaxed); }
  auto aspectX() const -> f64 { return _aspectX; }
  auto aspectY() const -> f64 { return _aspectY; }
  auto overscan() const -> bool { return _overscan; }
  auto colors() const -> u32 { return _colors; }
  auto pixels(bool frame = 0) -> std::span<u32>;

  auto saturation() const -> double { return _saturation; }
  auto gamma() const -> double { return _gamma; }
  auto luminance() const -> double { return _luminance; }

  auto fillColor() const -> u32 { return _fillColor; }
  auto colorBleed() const -> bool { return _colorBleed; }
  auto phosphor() const -> bool { return _phosphor; }
  auto interframeBlending() const -> bool { return _interframeBlending; }
  auto rotation() const -> u32 { return _rotation; }
  auto deinterlace() const -> string { return _deinterlace; }

  auto resetPalette() -> void;
  auto resetSprites() -> void;

  auto setRefresh(std::function<void ()> refresh) -> void;
  auto setViewport(u32 x, u32 y, u32 width, u32 height) -> void;
  auto refreshRateHint(double refreshRate) -> void;
  auto refreshRateHint(double pixelFrequency, int dotsPerLine, int linesPerFrame) -> void;

  auto setSize(u32 width, u32 height) -> void;
  auto setScale(f64 scaleX, f64 scaleY) -> void;
  // [Phobos] Resize the allocated canvas and update the logical geometry/scale together under
  // the screen lock. Refreshes in flight keep the old buffers alive (shared ownership) while
  // platform->video() finishes presenting them, so the N64's live upscale can change its
  // output canvas safely without disturbing other cores.
  auto setCanvasGeometry(u32 canvasWidth, u32 canvasHeight, u32 width, u32 height, f64 scaleX, f64 scaleY) -> void;
  auto setAspect(f64 aspectX, f64 aspectY) -> void;
  auto setOverscan(bool overscan) -> void;
  auto setDirtyBounds(u32 width, u32 height) -> void;

  auto setSaturation(f64 saturation) -> void;
  auto setGamma(f64 gamma) -> void;
  auto setLuminance(f64 luminance) -> void;

  auto setFillColor(u32 fillColor) -> void;
  auto setColorBleed(bool colorBleed) -> void;
  auto setColorBleedWidth(u32 width) -> void;
  auto setPhosphor(bool phosphor) -> void;
  auto setInterframeBlending(bool interframeBlending) -> void;
  auto setRotation(u32 rotation) -> void;

  auto setProgressive(bool progressiveDouble = false) -> void;
  auto setInterlace(bool interlaceField) -> void;
  // [Phobos] Skip the per-pixel conversion for the frame being refreshed: the
  // frontend presents the picture from another source (N64 Vulkan scanout).
  // Set from the refresh callback (the N64's) or before frame() (the PSP's, on
  // the emulation thread, while the video thread may still be refreshing the
  // frame before); platform->video() still receives the viewport.
  auto setPassthrough(bool passthrough) -> void;
  // [Phobos] Opt-in synchronous presentation: frame() converts and presents on the calling (emulation)
  // thread instead of handing off to the screen thread, removing the thread hop and its frame of
  // latency. Default false, so every core that does not ask for it is unchanged.
  auto setSyncPresent(bool syncPresent) -> void;
  auto syncPresent() const -> bool { return _syncPresent.load(std::memory_order_relaxed); }
  auto setDeinterlace(string deinterlace) -> void;

  auto attach(Node::Video::Sprite) -> void;
  auto detach(Node::Video::Sprite) -> void;

  auto colors(u32 colors, std::function<n64 (n32)> color) -> void;
  auto frame() -> void;
  auto refresh() -> void;
  auto lookupPalette(u32 index) -> u32;
  auto overrideLineDraw(u32 y, const u32* source) -> void;
  auto clearOverrideLineDraw(u32 y) -> void;

  auto serialize(string& output, string depth) -> void override;
  auto unserialize(Markup::Node node) -> void override;

private:
  auto refreshPalette() -> void;

protected:
  u32  _canvasWidth = 0;
  u32  _canvasHeight = 0;
  u32  _width = 0;
  u32  _height = 0;
  std::atomic<f64> _scaleX{1.0};
  std::atomic<f64> _scaleY{1.0};
  f64  _aspectX = 1.0;
  f64  _aspectY = 1.0;
  u32  _colors = 0;
  f64  _saturation = 1.0;
  f64  _gamma = 1.0;
  f64  _luminance = 1.0;
  u32  _fillColor = 0;
  bool _colorBleed = false;
  u32  _colorBleedWidth = 1;
  bool _phosphor = false;
  bool _interframeBlending = false;
  bool _overscan = true;
  u32  _rotation = 0;  //counter-clockwise (90 = left, 270 = right)

  std::function<n64 (n32)> _color;
  std::shared_ptr<u32[]> _inputA;
  std::shared_ptr<u32[]> _inputB;
  std::shared_ptr<u32[]> _output;
  std::shared_ptr<u32[]> _rotate;
  std::unique_ptr<u32[]> _palette;
  std::unique_ptr<u32[]> _deinterlaceHistory;
  std::unique_ptr<u32[]> _interframeHistory;
  std::vector<n1> _lineOverrideActive;
  std::vector<const u32*> _lineOverride;
  std::vector<Node::Video::Sprite> _sprites;

//unserialized:
  nall::thread _thread;
  recursive_mutex _mutex;
  mutex _frameMutex;
  condition_variable _frameCondition;
  atomic<bool> _kill = false;
  atomic<bool> _frame = false;
  atomic<bool> _syncPresent = false;
  std::function<void ()> _refresh;
  bool _progressive = false;
  bool _progressiveDouble = false;
  bool _interlace = false;
  bool _interlaceField = false;
  bool _passthrough = false;
  string _deinterlace = "Weave";
  bool _deinterlaceHistoryValid = false;
  bool _interframeHistoryValid = false;
  u32  _viewportX = 0;
  u32  _viewportY = 0;
  u32  _viewportWidth = 0;
  u32  _viewportHeight = 0;
  u32  _dirtyWidth = 0;
  u32  _dirtyHeight = 0;
  u32  _prevDirtyWidth = 0;
  u32  _prevDirtyHeight = 0;
  bool _phosphorHistoryValid = false;
};
