//The PSP as an ares system, as Phobos's front ends meet it (ares/psp/system): the node tree they walk, a homebrew
//program put in the UMD drive and run a frame at a time, the frame it shows and the sound it makes reaching the
//front end, the controls as the system hands them to the kernel, and the memory stick folder.
//
//A front end here is TestPlatform: it hands the core the game's files, keeps the frames the core shows, and says
//which controls are held, as Phobos's Android runner does for real.
//
//The checks that run a program need the test programs (tools/psp-test-programs): PSP_TEST_PROGRAMS names the folder
//holding hello.elf and disc.elf. Without it, those checks are skipped.
#include <psp/psp.hpp>
#include "../disc-formats.hpp"
#include "../encrypt.hpp"
#include "../font-maker.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <mutex>
#include <thread>
#include <fcntl.h>
#include <unistd.h>

namespace ares { Platform* platform = nullptr; }

namespace {

using namespace ares;
using ares::PlayStationPortable::enumerate;
namespace fs = std::filesystem;

auto& psp = ares::PlayStationPortable::system;  //the PSP the tests drive (the core keeps one)

int checks = 0, failures = 0;

auto check(bool passed, const char* file, int line, const std::string& what) -> bool {
  checks++;
  if(!passed) {
    failures++;
    std::printf("  FAIL %s:%d: %s\n", file, line, what.c_str());
  }
  return passed;
}
#define CHECK(condition, what) check(condition, __FILE__, __LINE__, what)

//What a front end does for the core: hands it the game's files, shows its frames, and reports the controls.
struct TestPlatform : ares::Platform {
  std::shared_ptr<vfs::directory> game;  //the disc's pak, or none
  std::map<std::string, s64> held;       //the controls by node name: a button 0 or 1, the stick -32768 to 32767

  std::mutex mutex;                      //frames arrive on the screen's own thread
  std::vector<u32> frame;                //the last one shown, as ARGB
  u32 frameWidth = 0, frameHeight = 0, frames = 0;
  std::vector<s32> sound;                //the sound the stream hands on, left and right, as 16-bit samples

  auto pak(Node::Object node) -> std::shared_ptr<vfs::directory> override {
    if(node->name() == "PlayStation Portable Disc" && game) return game;
    return std::make_shared<vfs::directory>();
  }

  auto video(Node::Video::Screen, const u32* data, u32 pitch, u32 width, u32 height) -> void override {
    std::lock_guard lock{mutex};
    frame.assign(width * height, 0);
    for(u32 y : range(height)) {
      for(u32 x : range(width)) frame[y * width + x] = data[y * (pitch / 4) + x];
    }
    frameWidth = width, frameHeight = height, frames++;
  }

  auto input(Node::Input::Input node) -> void override {
    std::string name = (const char*)node->name();
    if(auto button = node->cast<Node::Input::Button>()) button->setValue(held[name] != 0);
    if(auto axis = node->cast<Node::Input::Axis>()) axis->setValue(held[name]);
  }

  auto audio(Node::Audio::Stream stream) -> void override {
    while(stream->pending()) {
      f64 samples[2];
      stream->read(samples);
      for(f64 sample : samples) sound.push_back(s32(std::lround(sample * 32768.0)));
    }
  }
};

TestPlatform host;
fs::path scratch;  //a folder of the tests' own, for memory sticks

//A pak as mia's PSP medium makes it: the program under the name the core looks for, and where it is on the host.
auto programPak(const fs::path& file, const char* name) -> std::shared_ptr<vfs::directory> {
  auto pak = std::make_shared<vfs::directory>();
  pak->setAttribute("title", "test program");
  pak->setAttribute("location", file.string().c_str());
  pak->append(name, vfs::disk::open(file.string().c_str(), vfs::read));
  return pak;
}

//Loads the PSP, puts the game in its drive and turns it on, as Phobos's runner does.
auto start(Node::System& root) -> bool {
  if(!PlayStationPortable::load(root, "[Sony] PlayStation Portable")) return false;
  auto drive = root->find<Node::Port>("UMD Drive");
  if(!drive) return false;
  drive->allocate();
  drive->connect();
  root->power();
  return true;
}

//Runs frames until the program leaves (or a few seconds of the PSP's time pass), keeping what it prints.
auto runToExit(Node::System& root, std::string& printed) -> void {
  psp.kernel.output = [&](const std::string& text) { printed += text; };
  for(u32 frame = 0; frame < 300 && !psp.kernel.exited; frame++) root->run();
}

//Whether the recompiler compiled any code (it keeps each compiled block in its section of memory).
auto compiledAny() -> bool {
  auto& sections = psp.cpu.recompiler.sections;
  return std::any_of(sections.begin(), sections.end(), [](auto& section) { return (bool)section; });
}

//The path the program was started with (its argv[0]), as the kernel copied it for the first thread.
auto startPath() -> std::string {
  char path[256] = {};
  psp.memory.copyOut(path, ares::PlayStationPortable::Kernel::Trampoline + 0x100, sizeof(path) - 1);
  return path;
}

//What the system reports while something runs: on the host it writes its reports to standard error, which is sent to
//a file for the while.
auto reports(const std::function<void()>& run) -> std::string {
  auto path = scratch / "reports.txt";
  std::fflush(stderr);
  int saved = ::dup(2), file = ::open(path.string().c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
  ::dup2(file, 2);
  ::close(file);
  run();
  std::fflush(stderr);
  ::dup2(saved, 2);
  ::close(saved);
  std::ifstream stream(path);
  return std::string((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
}

auto names() -> void {
  std::printf("the PSP's name, and no other\n");
  auto list = enumerate();
  CHECK(list.size() == 1 && list[0] == "[Sony] PlayStation Portable", "enumerate() lists the PSP alone");
  Node::System root;
  CHECK(!PlayStationPortable::load(root, "[Sony] PlayStation"), "another system's name loads");
}

auto nodeTree() -> void {
  std::printf("the node tree front ends walk\n");
  host.game.reset();
  Node::System root;
  if(!CHECK(PlayStationPortable::load(root, "[Sony] PlayStation Portable"), "the PSP loads")) return;
  CHECK(root->name() == "PlayStation Portable", "the system node's name");
  auto screen = root->find<Node::Video::Screen>("Screen");
  CHECK(screen && screen->width() == 480 && screen->height() == 272, "a 480x272 screen");
  auto stream = root->find<Node::Audio::Stream>("Audio");
  CHECK(stream && stream->channels() == 2 && stream->frequency() == 44'100, "stereo sound at 44.1 kHz");
  //named as the PlayStation's are, so front ends map them the same way
  for(auto name : {"Up", "Down", "Left", "Right", "Triangle", "Circle", "Cross", "Square", "L", "R", "Select",
                    "Start"}) {
    CHECK((bool)root->find<Node::Input::Button>(string{"Controls/", name}), std::string{"a button "} + name);
  }
  //(the right stick no PSP has: kernel/ctrl.cpp's convention)
  for(auto name : {"L-Stick X", "L-Stick Y", "R-Stick X", "R-Stick Y"}) {
    CHECK((bool)root->find<Node::Input::Axis>(string{"Controls/", name}), std::string{"an axis "} + name);
  }
  auto drive = root->find<Node::Port>("UMD Drive");
  CHECK(drive && drive->type() == "Universal Media Disc" && drive->family() == "PlayStation Portable", "a UMD drive");
  if(drive) {
    //front ends give a peripheral whose name ends in "Disc" the game's medium
    auto disc = drive->allocate();
    CHECK(disc && disc->name() == "PlayStation Portable Disc", "the drive takes a disc");
  }
  root->unload();
}

//The shared ares Screen canvas can be resized with its logical geometry/scale together (the N64 live upscale path):
//the backing buffers are reallocated, old pixels cleared, and the reported sizes/scales/spans follow.
auto screenGeometry() -> void {
  std::printf("the screen canvas resized for live output scales\n");
  auto screen = std::make_shared<ares::Core::Video::Screen>("Screen", 640u, 480u);
  CHECK(screen->canvasWidth() == 640 && screen->canvasHeight() == 480, "the initial canvas size");
  CHECK(screen->pixels(0).size() == 640 * 480 && screen->pixels(1).size() == 640 * 480, "the initial spans");
  screen->setCanvasGeometry(1280, 960, 1280, 960, 0.5, 0.5);
  CHECK(screen->canvasWidth() == 1280 && screen->canvasHeight() == 960, "a 2x canvas");
  CHECK(screen->width() == 1280 && screen->height() == 960, "a 2x logical size");
  CHECK(screen->scaleX() == 0.5 && screen->scaleY() == 0.5, "a 2x display scale");
  CHECK(screen->pixels(0).size() == 1280 * 960 && screen->pixels(1).size() == 1280 * 960, "the 2x spans");
  CHECK(screen->viewportWidth() == 1280 && screen->viewportHeight() == 960, "the 2x viewport");
  screen->setCanvasGeometry(640, 576, 640, 480, 1.0, 1.0);
  CHECK(screen->canvasWidth() == 640 && screen->canvasHeight() == 576, "back to a 1x canvas (PAL height bound)");
  CHECK(screen->width() == 640 && screen->height() == 480, "back to the 1x logical size");
  CHECK(screen->scaleX() == 1.0 && screen->scaleY() == 1.0, "back to the 1x display scale");
  CHECK(screen->pixels(0).size() == 640 * 576, "the 1x span");
  screen->setCanvasGeometry(640, 576, 640, 480, 1.0, 1.0);
  CHECK(screen->canvasWidth() == 640 && screen->pixels(0).size() == 640 * 576, "a same-size update is harmless");
}

//(option "File I/O": "PSP" by default, "Fast" taken at the next power on — the kernel's flag follows the option,
//and back — so the app's switch and the runner's flag have a way into the core that is checked on both sides.
//applyFastFileIo() changes it live between frames too.)
auto fileIoOption() -> void {
  std::printf("the option \"File I/O\" at power on and live\n");
  Node::System root;
  if(!CHECK(PlayStationPortable::load(root, "[Sony] PlayStation Portable"), "the PSP loads")) return;
  root->power();  //(the option is taken at the next power on, so the machine is powered between each)
  CHECK(!psp.kernel.fastFileIo, "File I/O PSP by default");
  root->unload();
  PlayStationPortable::option("File I/O", "Fast");
  if(CHECK(PlayStationPortable::load(root, "[Sony] PlayStation Portable"), "the PSP loads with File I/O Fast")) {
    root->power();
    CHECK(psp.kernel.fastFileIo, "File I/O Fast reaches the kernel");
  }
  root->unload();
  PlayStationPortable::option("File I/O", "PSP");
  if(CHECK(PlayStationPortable::load(root, "[Sony] PlayStation Portable"), "the PSP loads with File I/O PSP")) {
    root->power();
    CHECK(!psp.kernel.fastFileIo, "File I/O PSP reaches the kernel");
  }
  root->unload();
  PlayStationPortable::applyFastFileIo(true);
  CHECK(psp.fastFileIo && psp.kernel.fastFileIo, "File I/O Fast applied live");
  PlayStationPortable::applyFastFileIo(false);
  CHECK(!psp.fastFileIo && !psp.kernel.fastFileIo, "File I/O PSP applied live");
}

//A program run from its own folder, which stands for its disc; its picture through to the front end; the controls.
auto program(const fs::path& programs, bool recompile) -> void {
  std::printf("a homebrew program in the drive, run a frame at a time\n");
  auto stick = scratch / "stick";
  PlayStationPortable::option("Memory Stick", stick.string().c_str());
  host.game = programPak(programs / "hello.elf", "program.elf");
  host.held.clear();
  Node::System root;
  if(!CHECK(start(root), "the PSP starts with hello.elf in the drive")) return;
  CHECK(fs::is_directory(stick / "PSP" / "GAME") && fs::is_directory(stick / "PSP" / "SAVEDATA"),
    "the memory stick is formatted as a PSP formats one");
  auto& devices = psp.kernel.devices;
  CHECK(devices.count("ms0") && devices.at("ms0") == stick.string(), "ms0: is the memory stick folder");
  auto folder = (programs / "hello.elf").parent_path().string();
  CHECK(devices.count("disc0") && devices.at("disc0") == folder, "disc0: is the program's folder");
  CHECK(psp.kernel.workingDirectory == "disc0:/", "the program starts in its disc's folder");

  CHECK(startPath() == "disc0:/hello.elf", "argv[0] is the program on its disc");
  std::string printed;
  runToExit(root, printed);
  CHECK(printed.find("hello from a PSP program 42") != std::string::npos, "hello prints its line");
  CHECK(psp.kernel.exited, "hello leaves");
  CHECK(psp.cpu.recompiler.enabled == recompile && compiledAny() == recompile, "it ran on the engine asked for");

  //Its frame stays as it left it, so the frame the front end gets can be compared exactly: the display's frame
  //buffer as kernel.picture() reads it (red in the low byte, then green and blue), through the screen's palette, to
  //the front end's ARGB.
  std::vector<u32> picture;
  psp.kernel.picture(picture);
  u32 shown = 0;
  {
    std::lock_guard lock{host.mutex};
    shown = host.frames;
  }
  for(u32 tries = 0; tries < 200; tries++) {  //the screen's thread presents frames as it gets to them
    root->run();
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    std::lock_guard lock{host.mutex};
    if(host.frames > shown + 1) break;
  }
  {
    std::lock_guard lock{host.mutex};
    bool sized = host.frameWidth == 480 && host.frameHeight == 272 && picture.size() == 480 * 272;
    if(CHECK(sized, "the front end gets 480x272 frames")) {
      u32 differ = 0, lit = 0;
      for(u32 n : range(480 * 272)) {
        u32 p = picture[n];
        u32 argb = 0xff00'0000 | (p & 255) << 16 | (p >> 8 & 255) << 8 | (p >> 16 & 255);
        if(host.frame[n] != argb) differ++;
        if(argb != 0xff00'0000) lit++;
      }
      CHECK(differ == 0, "the frame shown is the display's (" + std::to_string(differ) + " pixels differ)");
      CHECK(lit > 0, "the picture has the program's text in it");
    }
  }

  //The controls: each button as the PSP's controller reports it (pspsdk's PSP_CTRL_* bits), and the stick from the
  //front end's range to the PSP's 0 to 255, with 128 in the middle. The system reads them every frame, even after
  //the program has left.
  struct Button { const char* name; u32 bit; };
  for(auto [name, bit] : {Button{"Select", 0x0001}, {"Start", 0x0008}, {"Up", 0x0010}, {"Right", 0x0020},
                          {"Down", 0x0040}, {"Left", 0x0080}, {"L", 0x0100}, {"R", 0x0200}, {"Triangle", 0x1000},
                          {"Circle", 0x2000}, {"Cross", 0x4000}, {"Square", 0x8000}}) {
    host.held = {{name, 1}};
    root->run();
    CHECK(psp.kernel.controller.buttons == bit, std::string{name} + " is its own bit");
  }
  host.held = {{"L-Stick X", -32768}, {"L-Stick Y", 32767}};
  root->run();
  CHECK(psp.kernel.controller.analogX == 0 && psp.kernel.controller.analogY == 255, "the stick's far corner");
  host.held = {{"L-Stick X", 0}, {"L-Stick Y", -1}};
  root->run();
  CHECK(psp.kernel.controller.analogX == 128 && psp.kernel.controller.analogY == 127, "the stick's middle");
  //the right stick the same way, apart from the left; 128 each way when left alone
  CHECK(psp.kernel.controller.rightX == 128 && psp.kernel.controller.rightY == 128, "the right stick left alone");
  host.held = {{"R-Stick X", 32767}, {"R-Stick Y", -32768}};
  root->run();
  CHECK(psp.kernel.controller.rightX == 255 && psp.kernel.controller.rightY == 0, "the right stick's far corner");
  CHECK(psp.kernel.controller.analogX == 128 && psp.kernel.controller.analogY == 128, "the left stick left alone");
  host.held.clear();
  root->run();
  CHECK(psp.kernel.controller.rightX == 128 && psp.kernel.controller.rightY == 128, "the right stick let go");

  root->unload();
}

//A program already on the memory stick runs from there, as the PSP's menu starts it, with no disc.
auto programOnTheMemoryStick(const fs::path& programs) -> void {
  std::printf("a program on the memory stick runs from ms0:\n");
  auto stick = scratch / "stick2";
  auto folder = stick / "PSP" / "GAME" / "HELLO";
  fs::create_directories(folder);
  fs::copy_file(programs / "hello.elf", folder / "hello.elf", fs::copy_options::overwrite_existing);
  PlayStationPortable::option("Memory Stick", stick.string().c_str());
  host.game = programPak(folder / "hello.elf", "program.elf");
  Node::System root;
  if(!CHECK(start(root), "the PSP starts with the memory stick's program in the drive")) return;
  CHECK(psp.kernel.workingDirectory == "ms0:/PSP/GAME/HELLO", "it starts in its folder on the memory stick");
  CHECK(startPath() == "ms0:/PSP/GAME/HELLO/hello.elf", "argv[0] is the program on the memory stick");
  CHECK(!psp.kernel.devices.count("disc0"), "no disc: the last game's folder is gone");
  std::string printed;
  runToExit(root, printed);
  CHECK(printed.find("hello from a PSP program 42") != std::string::npos, "it runs");
  root->unload();

  //in the memory stick's top folder, its path has no "." in it
  fs::copy_file(programs / "hello.elf", stick / "hello.elf", fs::copy_options::overwrite_existing);
  host.game = programPak(stick / "hello.elf", "program.elf");
  if(!CHECK(start(root), "the PSP starts with a program in the memory stick's top folder")) return;
  CHECK(startPath() == "ms0:/hello.elf", "argv[0] is the program in the memory stick's top folder");
  root->unload();
}

//FNV-1a, the fingerprint the disc program prints of what it read.
auto fingerprint(const std::vector<std::uint8_t>& bytes, size_t offset, size_t size) -> std::string {
  u32 hash = 2166136261u;
  for(size_t n = offset; n < offset + size; n++) hash = (hash ^ bytes[n]) * 16777619u;
  char text[16];
  snprintf(text, sizeof(text), "%08x", hash);
  return text;
}

//A minimal PARAM.SFO with TITLE and DISC_ID: a "\0PSF" head, a key table of two entries (bytes 20-51),
//the key names (bytes 52+), and a value table.
auto makeParamSFO(const std::string& title, const std::string& discId) -> std::vector<std::uint8_t> {
  auto titleLen = u32(title.size()) + 1;
  auto idLen = u32(discId.size()) + 1;
  auto keys = u32(52);
  auto keyNamesSize = u32(6 + 8);
  auto values = u32(52 + keyNamesSize);
  std::vector<std::uint8_t> sfo(values + titleLen + idLen, 0);
  sfo[0] = 0, sfo[1] = 'P', sfo[2] = 'S', sfo[3] = 'F';
  auto put = [&](u32 at, u32 val) { sfo[at] = val & 0xff; sfo[at + 1] = val >> 8; sfo[at + 2] = val >> 16; sfo[at + 3] = val >> 24; };
  put(8, keys);
  put(12, values);
  put(16, 2);
  //entry 0: TITLE (key offset 0, length titleLen, value offset 0)
  sfo[20] = 0, sfo[21] = 0;
  put(24, titleLen);
  put(32, 0);
  //entry 1: DISC_ID (key offset 6, length idLen, value offset titleLen)
  sfo[36] = 6, sfo[37] = 0;
  put(40, idLen);
  put(48, titleLen);
  //key names
  memcpy(&sfo[keys], "TITLE\0DISC_ID\0", keyNamesSize);
  //values
  memcpy(&sfo[values], title.c_str(), titleLen);
  memcpy(&sfo[values + titleLen], discId.c_str(), idLen);
  return sfo;
}

//A disc image in the drive, as an ISO and in each compressed form (CSO, CSO version 2, ZSO, DAX, JSO, and CHD in
//hunks of one sector and of four): its program (tools/psp-test-programs' disc) boots from it and reads it every way
//games do, printing what it found, which must be what the image holds. A CD's CHD, or one holding only its
//differences from another, isn't taken as the disc. The program encrypted, as a shop-bought game's EBOOT.BIN is,
//boots and reads its disc the same, rather than a plain BOOT.BIN beside it; one that can't be decrypted doesn't
//start, saying why, and a plain BOOT.BIN beside it starts instead.
auto discImage(const fs::path& programs) -> void {
  std::printf("a disc image in the drive: its program boots and reads it\n");
  std::ifstream stream(programs / "disc.elf", std::ios::binary);
  std::vector<std::uint8_t> program((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
  if(!CHECK(!program.empty(), "disc.elf is among the test programs")) return;
  std::vector<std::uint8_t> data(3 * 2048 + 1000);
  for(size_t n = 0; n < data.size(); n++) data[n] = u8(n * 7 + n / 251);
  auto image = disc_image::makeIso({
    {"PSP_GAME/PARAM.SFO", std::vector<std::uint8_t>(64, 1)},
    {"PSP_GAME/SYSDIR/EBOOT.BIN", program},
    {"PSP_GAME/USRDIR/DATA.BIN", data},
    {"UMD_DATA.BIN", std::vector<std::uint8_t>(16, 2)},
  });
  std::string expected = "medium 1\nactivate 0\nwait 0\ndrive 32\n"
    "data " + std::to_string(data.size()) + " " + fingerprint(data, 0, data.size()) + "\n"
    "ioctl 0\nstat " + std::to_string(data.size()) + " 216d 1\n"
    "lbn 4096 " + fingerprint(data, 0, 4096) + "\n"
    "umd0 1 " + fingerprint(data, 0, 2048) + "\n"
    "entry PARAM.SFO\nentry SYSDIR/\nentry USRDIR/\n"
    "relative 1\nwrite 8001b004\n";
  struct Format { const char* name; std::vector<std::uint8_t> bytes; };
  std::vector<Format> formats = {
    {"disc.iso", image.bytes},
    {"disc.cso", disc_image::makeCso(image.bytes)},
    {"disc.cso", disc_image::makeCso2(image.bytes)},
    {"disc.zso", disc_image::makeZso(image.bytes)},
    {"disc.dax", disc_image::makeDax(image.bytes, {{0, 1}})},
    {"disc.jso", disc_image::makeJso(image.bytes, 2048, true)},
    {"disc.chd", disc_image::makeChd(image.bytes)},
    {"disc.chd", disc_image::makeChd(image.bytes, 8192)},
  };
  for(auto& [name, bytes] : formats) {
    //from a file on the host, as mia's medium gives it (mapped into memory)
    auto file = scratch / name;
    std::ofstream(file, std::ios::binary).write((const char*)bytes.data(), bytes.size());
    host.game = std::make_shared<vfs::directory>();
    host.game->setAttribute("location", file.string().c_str());
    host.game->append(name, vfs::disk::open(file.string().c_str(), vfs::read));
    Node::System root;
    if(!CHECK(start(root), std::string{"the PSP starts with "} + name + " in the drive")) continue;
    CHECK(psp.kernel.disc != nullptr && !psp.kernel.devices.count("disc0"), "the image is the disc");
    CHECK(psp.kernel.workingDirectory == "disc0:/PSP_GAME/SYSDIR", "it starts in its folder on the disc");
    std::string printed;
    runToExit(root, printed);
    CHECK(psp.kernel.exited, "the disc's program runs to its end");
    if(!CHECK(printed == expected, std::string{"it reads "} + name + " as it is")) {
      std::printf("    printed:\n%s    expected:\n%s", printed.c_str(), expected.c_str());
    }
    root->unload();
  }

  //a CD's CHD (2448-byte units), and a CHD whose parent's SHA-1 is set: neither is the disc
  for(u32 kind : {0u, 1u}) {
    auto bytes = disc_image::makeChd(image.bytes, kind ? 2048 : 2448 * 8, kind ? 2048 : 2448);
    if(kind) bytes[104] = 1;
    host.game = std::make_shared<vfs::directory>();
    host.game->append("disc.chd", vfs::memory::open({bytes.data(), bytes.size()}));
    Node::System root;
    start(root);
    CHECK(psp.kernel.disc == nullptr, kind ? "a CHD needing its parent isn't the disc" : "a CD's isn't the disc");
    root->unload();
  }

  //a truncated image that cuts its program short (here, only padding after it): it still boots
  {
    auto padded = program;
    padded.resize(program.size() + 8192, 0);
    auto bytes = disc_image::makeIso({
      {"PSP_GAME/USRDIR/DATA.BIN", data},
      {"PSP_GAME/SYSDIR/EBOOT.BIN", padded},
    }).bytes;
    bytes.resize(bytes.size() - 4096);
    host.game = std::make_shared<vfs::directory>();
    host.game->append("disc.iso", vfs::memory::open({bytes.data(), bytes.size()}));
    Node::System root;
    if(CHECK(start(root), "the PSP starts with a truncated disc in the drive")) {
      CHECK(!psp.kernel.threads.empty(), "the program cut short starts");
      root->unload();
    }
  }

  //the program encrypted as Sony's tools encrypt a game's (../encrypt.hpp), under a tag with a 144-byte key (type 1)
  //and one with a 16-byte key (type 2), the second packed with gzip, a plain BOOT.BIN beside it: EBOOT.BIN starts
  for(u32 tag : {0xc0cb'167cu, 0xd916'13f0u}) {
    psp_encrypt::Options options;
    options.tag = tag;
    options.gzip = tag == 0xd916'13f0;
    auto bytes = disc_image::makeIso({
      {"PSP_GAME/PARAM.SFO", std::vector<std::uint8_t>(64, 1)},
      {"PSP_GAME/SYSDIR/BOOT.BIN", program},
      {"PSP_GAME/SYSDIR/EBOOT.BIN", psp_encrypt::encrypt(program, options)},
      {"PSP_GAME/USRDIR/DATA.BIN", data},
      {"UMD_DATA.BIN", std::vector<std::uint8_t>(16, 2)},
    }).bytes;
    host.game = std::make_shared<vfs::directory>();
    host.game->append("disc.iso", vfs::memory::open({bytes.data(), bytes.size()}));
    Node::System root;
    if(!CHECK(start(root), "the PSP starts with an encrypted program on its disc")) continue;
    CHECK(startPath() == "disc0:/PSP_GAME/SYSDIR/EBOOT.BIN", "the encrypted EBOOT.BIN starts, not BOOT.BIN");
    std::string printed;
    runToExit(root, printed);
    if(!CHECK(printed == expected, "decrypted, it reads its disc as it is")) {
      std::printf("    printed:\n%s    expected:\n%s", printed.c_str(), expected.c_str());
    }
    root->unload();
  }

  //programs that can't be decrypted: one cut short, one whose tag names no key Phobos has; alone, then with a blank
  //BOOT.BIN beside it, then with a plain one, which starts; each time the reason is reported
  std::vector<std::uint8_t> cutShort(256, 0);
  memcpy(cutShort.data(), "~PSP", 4);
  auto unknownTag = psp_encrypt::encrypt(program);
  psp_encrypt::put32(unknownTag.data() + 0xd0, 0x1234'5678);
  for(auto& [encrypted, why] : {std::pair{cutShort, "cut short in its header"},
                                std::pair{unknownTag, "tag 0x12345678) whose tag names a key Phobos doesn't have"}}) {
    for(u32 kind : {0u, 1u, 2u}) {
      bool boot = kind == 2;
      std::vector<disc_image::File> files = {{"PSP_GAME/SYSDIR/EBOOT.BIN", encrypted}};
      if(kind == 1) files.push_back({"PSP_GAME/SYSDIR/BOOT.BIN", std::vector<std::uint8_t>(4096, 0)});
      if(kind == 2) files.push_back({"PSP_GAME/SYSDIR/BOOT.BIN", program});
      auto bytes = disc_image::makeIso(files).bytes;
      host.game = std::make_shared<vfs::directory>();
      host.game->append("disc.iso", vfs::memory::open({bytes.data(), bytes.size()}));
      Node::System root;
      bool started = false;
      auto reported = reports([&] { started = start(root); });
      if(!CHECK(started, "the PSP starts with an encrypted disc in the drive")) continue;
      CHECK(psp.kernel.threads.empty() != boot, boot ? "BOOT.BIN starts" : "the encrypted program doesn't start");
      if(boot) CHECK(psp.kernel.workingDirectory == "disc0:/PSP_GAME/SYSDIR", "BOOT.BIN starts from its folder");
      CHECK(reported.find("EBOOT.BIN: an encrypted program") != std::string::npos &&
            reported.find(why) != std::string::npos, "why EBOOT.BIN can't start is reported");
      CHECK((reported.find("BOOT.BIN starts instead") != std::string::npos) == boot,
            boot ? "and that BOOT.BIN starts instead" : "and nothing starts instead");
      root->unload();
    }
  }
}

//The disc's title, disc ID, region and icon (ares/psp/kernel/disc-info.cpp) read off a CHD, as this build has CHD
//(ARES_ENABLE_CHD): the CHD's PARAM.SFO and ICON0.PNG, read through libchdr.
auto discInfoChd() -> void {
  std::printf("a disc's info read off a CHD\n");
  auto image = disc_image::makeIso({
    {"PSP_GAME/PARAM.SFO", makeParamSFO("Test Game", "ULUS10025")},
    {"PSP_GAME/ICON0.PNG", std::vector<std::uint8_t>{0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 1, 2, 3, 4}},
    {"PSP_GAME/SYSDIR/EBOOT.BIN", std::vector<std::uint8_t>(2048, 1)},
  });
  auto chd = disc_image::makeChd(image.bytes);
  auto file = scratch / "info.chd";
  std::ofstream(file, std::ios::binary).write((const char*)chd.data(), chd.size());
  auto disk = vfs::disk::open(file.string().c_str(), vfs::read);
  if(!CHECK(bool(disk), "the CHD opens")) return;
  auto read = [disk](u64 offset, void* data, u64 size) -> u64 {
    disk->seek(offset);
    auto* bytes = (std::uint8_t*)data;
    for(u64 n = 0; n < size; n++) bytes[n] = disk->read();
    return size;
  };
  std::string error;
  auto info = ares::PlayStationPortable::readDiscInfo(read, disk->size(), error);
  CHECK(info.title == "Test Game", "the CHD's title");
  CHECK(info.discId == "ULUS10025", "the CHD's disc ID");
  CHECK(info.region == "US", "the CHD's region");
  CHECK(!info.icon.empty(), "the CHD's icon");
}

//nall's vfs::descriptor, which mia's PSP medium reads a disc image through when Android hands it over as an open
//descriptor ("/proc/self/fd/N"): the file's bytes, mapped into memory or read a piece at a time; zeros past the end;
//still readable after the descriptor it was given is closed; nothing for a bad descriptor or a folder. Then a disc
//booted through one, unmapped, so the system reads the image a piece at a time.
auto descriptorFiles(const fs::path& programs) -> void {
  std::printf("files read through a descriptor\n");
  std::vector<std::uint8_t> bytes(10000);
  for(size_t n = 0; n < bytes.size(); n++) bytes[n] = u8(n * 13 + n / 97);
  auto path = scratch / "descriptor.bin";
  std::ofstream(path, std::ios::binary).write((const char*)bytes.data(), bytes.size());
  for(bool map : {true, false}) {
    int given = ::open(path.string().c_str(), O_RDONLY);
    auto file = vfs::descriptor::open(given, map);
    ::close(given);
    if(!CHECK(file && file->size() == bytes.size(), "it opens, its size the file's")) continue;
    CHECK((file->data() != nullptr) == map, map ? "mapped into memory" : "not mapped");
    std::vector<std::uint8_t> out(100);
    file->seek(5000);
    file->read({out.data(), out.size()});
    CHECK(std::equal(out.begin(), out.end(), bytes.begin() + 5000), "it reads the file's bytes");
    file->seek(9990);
    file->read({out.data(), 20});
    bool zeros = std::all_of(out.begin() + 10, out.begin() + 20, [](u8 byte) { return byte == 0; });
    CHECK(std::equal(out.begin(), out.begin() + 10, bytes.begin() + 9990) && zeros, "zeros past the end");
    CHECK(file->offset() == 10010, "the position moves past the end too");
  }
  CHECK(!vfs::descriptor::open(-1), "no file for a bad descriptor");
  int folder = ::open(scratch.string().c_str(), O_RDONLY);
  CHECK(!vfs::descriptor::open(folder), "no file for a folder");
  ::close(folder);

  std::ifstream stream(programs / "disc.elf", std::ios::binary);
  std::vector<std::uint8_t> program((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
  auto image = disc_image::makeIso({{"PSP_GAME/SYSDIR/EBOOT.BIN", program},
                                    {"PSP_GAME/USRDIR/DATA.BIN", std::vector<std::uint8_t>(7144, 3)}});
  auto disc = scratch / "descriptor.iso";
  std::ofstream(disc, std::ios::binary).write((const char*)image.bytes.data(), image.bytes.size());
  int given = ::open(disc.string().c_str(), O_RDONLY);
  host.game = std::make_shared<vfs::directory>();
  host.game->append("disc.iso", vfs::descriptor::open(given, false));
  ::close(given);
  Node::System root;
  if(CHECK(start(root), "the PSP starts with a disc read through a descriptor")) {
    std::string printed;
    runToExit(root, printed);
    CHECK(printed.find("data 7144 ") != std::string::npos && printed.find("relative 1") != std::string::npos,
      "its program reads it");
    root->unload();
  }
}

//Save states (System::serialize() and each part's): a game saved part way and loaded again carries on exactly as it
//did the first time, frame by frame, on either engine; in a fresh session too; and a state that isn't one, or is cut
//short, is refused with the game as it was.
auto states(const fs::path& programs) -> void {
  std::printf("save states\n");
  //each frame: the picture the game shows, its time and where the CPU is; at the end, RAM and VRAM
  auto frame = [&]() -> u64 {
    std::vector<u32> picture;
    psp.kernel.picture(picture);
    u64 hash = 1469598103934665603ull;
    for(u32 pixel : picture) hash = (hash ^ pixel) * 1099511628211ull;
    for(u64 value : {psp.kernel.cycles, u64(psp.cpu.ipu.pc), u64(psp.kernel.vblanks)}) {
      hash = (hash ^ value) * 1099511628211ull;
    }
    return hash;
  };
  auto memoryHash = [&]() -> u64 {
    psp.ge.drawer().settleAll();  //(VRAM read as it is, not through memory: the drawing threads done with it first)
    u64 hash = 1469598103934665603ull;
    for(u8 byte : psp.memory.ram) hash = (hash ^ byte) * 1099511628211ull;
    for(u8 byte : psp.memory.vram) hash = (hash ^ byte) * 1099511628211ull;
    return hash;
  };
  auto play = [&](Node::System& root) {
    std::vector<u64> frames;
    for(u32 n = 0; n < 20; n++) {
      root->run();
      frames.push_back(frame());
    }
    frames.push_back(memoryHash());
    return frames;
  };
  for(bool recompile : {true, false}) {
    PlayStationPortable::option("Recompiler", recompile ? "true" : "false");
    PlayStationPortable::option("Memory Stick", (scratch / "stick").string().c_str());
    host.game = programPak(programs / "cube.elf", "program.elf");
    Node::System root;
    if(!CHECK(start(root), "the PSP starts with cube.elf")) continue;
    for(u32 n = 0; n < 30; n++) root->run();
    auto state = root->serialize(true);
    //memory's pieces that hold anything but zeros, and the rest of the machine besides
    u32 used = 0;
    for(u32 at = 0; at < psp.memory.ram.size(); at += 4_KiB) {
      used += std::any_of(psp.memory.ram.begin() + at, psp.memory.ram.begin() + at + 4_KiB, [](u8 b) { return b; });
    }
    CHECK(state.size() > used * 4_KiB && state.size() < used * 4_KiB + 3_MiB, "a state holds memory that's used");
    auto first = play(root);
    serializer load{state.data(), state.size()};
    CHECK(root->unserialize(load), "the state loads");
    std::string engine = recompile ? "recompiler" : "interpreter";
    CHECK(play(root) == first, "it carries on exactly as it did (" + engine + ")");

    root->unload();  //a fresh session of the same game
    if(CHECK(start(root), "the PSP starts again")) {
      serializer fresh{state.data(), state.size()};
      CHECK(root->unserialize(fresh), "the state loads in a fresh session");
      CHECK(play(root) == first, "and carries on exactly as it did");
    }

    //not a state, states cut short, and one owing endless sound: refused, the whole machine as it was. Cut by 4 KiB,
    //the kernel's lists run out of state; cut by 4 bytes, only the state's end shows it (its last value, the count of
    //unmapped accesses reported, is read past it). The sound owed (the 8 bytes before that) is under one frame's
    //after every frame.
    auto same = [](const serializer& a, const serializer& b) {
      return a.size() == b.size() && !memcmp(a.data(), b.data(), a.size());
    };
    //...and a file the program has open whose host file is gone (removed while open, so reopening it by its path, as
    //loading does, can't find it): still open after each refused load, still reading
    auto openPath = scratch / "stick" / "OPEN.TXT";
    std::ofstream(openPath) << "still here";
    PlayStationPortable::Kernel::OpenFile open;
    open.path = "ms0:/OPEN.TXT";
    open.host = openPath.string();
    open.flags = 0x0001;  //PSP_O_RDONLY
    open.stream = std::make_unique<std::fstream>(openPath, std::ios::binary | std::ios::in);
    open.opened = ++psp.kernel.filesOpened;  //its place in the order files were opened, as opening gives it one
    u32 number = psp.kernel.newFile();
    psp.kernel.files[number] = std::move(open);
    fs::remove(openPath);
    //...and one it emptied as it opened it (PSP_O_TRUNC), nothing written yet: its host file keeps its bytes until
    //it's closed (io.cpp's openFile())
    auto emptiedPath = scratch / "stick" / "EMPTIED.BIN";
    std::ofstream(emptiedPath, std::ios::binary) << "0123456789";
    u32 emptied = psp.kernel.openFile("ms0:/EMPTIED.BIN", 0x0602);  //write, create, truncate
    CHECK(emptied < 0x8000'0000 && psp.kernel.files[emptied].truncated, "a file emptied as it's opened is held");
    auto before = root->serialize(true);
    std::vector<u8> bytes(state.data(), state.data() + state.size());
    bytes[0] ^= 0xff;
    serializer wrong{bytes.data(), u32(bytes.size())};
    CHECK(!root->unserialize(wrong), "a state with the wrong signature is refused");
    //states of the layouts before this one (the header's second word): version 1, before part 17's threads,
    //semaphores and callbacks and part 19's modules; version 2, which part 17's branch and parts 18 and 19's each
    //laid out their own way; version 3, before calls into the program said which are the vertical blank's
    //handlers; version 4, before files' asynchronous requests, sceSas, message pipes and mailboxes; version 5,
    //before sound was heard and interrupts held off kept the CPU; version 6, which part 21's branch (the channels'
    //output, the SRC channel's place, VAG voices' decoders) and part 22's (the interrupt flag the CPU's alone, its
    //meaning changed) each laid out their own way; version 7, before the font library's libraries, fonts and calls
    //into the program; version 8, before a ringbuffer's callback could be part way through; version 9, before
    //sceAtrac3plus, sceMp3 and sceMpeg kept their streams' places (part 26); version 10, before mutexes, alarms
    //and virtual timers (part 28); version 11, before the GE kept its last bounding box's result (part 29); version
    //12, before the movie player (part 31); version 13, before threads' run figures, lightweight mutexes' names and
    //the display's count of lines adjusted (part 32); version 14, before the disc drive kept whether it was
    //deactivated (part 37). Layouts 15 and 16 load with the message-dialog abort counters defaulted (part 42).
    //Each older layout is refused by its header, before anything is touched (even the compiled code, which any load
    //throws away); so are 29 and 30, skipped (other branches' layouts: a branch landing one renumbers it past 35,
    //and takes it out of this list), and 36, past this one. 27, 28, 31, 32, 33 and 34 (parts 87, 88, 82, 95, 108 and
    //106) load.
    for(u8 version : {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 29, 30, 36}) {
      bytes.assign(state.data(), state.data() + state.size());
      bytes[4] = version, bytes[5] = bytes[6] = bytes[7] = 0;
      serializer old{bytes.data(), u32(bytes.size())};
      CHECK(!root->unserialize(old), "a state of version " + std::to_string(version) + " is refused");
      CHECK(compiledAny() == recompile && same(root->serialize(true), before), "before anything is touched");
    }
    serializer cut{state.data(), u32(state.size() - 4096)};
    CHECK(!root->unserialize(cut), "a state cut short is refused");
    serializer clipped{state.data(), u32(state.size() - 4)};
    CHECK(!root->unserialize(clipped), "a state 4 bytes short is refused");
    bytes.assign(state.data(), state.data() + state.size());
    f64 endless = std::numeric_limits<f64>::infinity();
    memcpy(bytes.data() + bytes.size() - 12, &endless, sizeof(endless));
    serializer owing{bytes.data(), u32(bytes.size())};
    CHECK(!root->unserialize(owing), "a state owing endless sound is refused");
    CHECK(same(root->serialize(true), before), "the machine is as it was, every part of it");
    auto kept = psp.kernel.files.find(number);
    std::string text(10, '\0');
    if(kept != psp.kernel.files.end() && kept->second.stream) {
      kept->second.stream->seekg(0);
      kept->second.stream->read(text.data(), text.size());
    }
    CHECK(text == "still here", "the file whose host file is gone is still open");
    CHECK(fs::file_size(emptiedPath) == 10, "the file emptied keeps its bytes through every refused load");
    //a state loaded closes the files the program had, as closing them would: the one emptied cut then
    serializer good{state.data(), state.size()};
    CHECK(root->unserialize(good) && !psp.kernel.files.count(emptied), "a good state loads, the files closed");
    CHECK(fs::exists(emptiedPath) && fs::file_size(emptiedPath) == 0, "the file emptied is cut as it's closed");
    root->unload();

    //another program's state (pspsdk's blend sample, which runs on, as cube does): refused before anything is touched
    host.game = programPak(programs / "blend.elf", "program.elf");
    if(CHECK(start(root), "the PSP starts with another program")) {
      auto other = root->serialize(true);
      serializer cube{state.data(), state.size()};
      CHECK(!root->unserialize(cube), "it refuses cube's state");
      CHECK(same(root->serialize(true), other), "and is as it was");
      root->unload();
    }
  }

  //a program that has ended (hello leaves at once) makes no state: there's nothing to carry on from
  PlayStationPortable::option("Memory Stick", (scratch / "stick").string().c_str());
  host.game = programPak(programs / "hello.elf", "program.elf");
  if(Node::System ended; CHECK(start(ended), "the PSP starts with hello")) {
    std::string printed;
    runToExit(ended, printed);
    CHECK(psp.kernel.exited && !ended->serialize(true).size(), "a program that has ended makes no state");
    ended->unload();
  }

  //a disc's program is the one its states go with: cube booted from a disc takes its state back, and a disc holding
  //another program refuses it
  auto disc = [&](const char* program) {
    std::ifstream stream(programs / program, std::ios::binary);
    std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
    auto image = disc_image::makeIso({{"PSP_GAME/SYSDIR/EBOOT.BIN", bytes}}).bytes;
    host.game = std::make_shared<vfs::directory>();
    host.game->append("disc.iso", vfs::memory::open({image.data(), image.size()}));
  };
  disc("cube.elf");
  Node::System root;
  if(CHECK(start(root), "the PSP starts with cube on a disc")) {
    for(u32 n = 0; n < 10; n++) root->run();
    auto state = root->serialize(true);
    auto first = play(root);
    serializer load{state.data(), state.size()};
    CHECK(root->unserialize(load) && play(root) == first, "its state loads, and it carries on as it did");
    root->unload();
    disc("hello.elf");
    if(CHECK(start(root), "the PSP starts with another disc")) {
      serializer cube{state.data(), state.size()};
      CHECK(!root->unserialize(cube), "which refuses cube's state");
      root->unload();
    }
  }
}

//What the speakers get (System::run(), Kernel::audioOutput()): the stream, at the PSP's 44.1 kHz (taken here at
//44.1 kHz too, where ares's resampler hands each sample on as it is, a sample late), gets 735.7 frames a frame. While
//cube runs (it makes no sound of its own), a buffer handed to a mixer channel as sceAudioOutputPanned would hand it
//is heard in it sample for sample, from the frame it's handed over at: its left at 0x8000 as it is, its right at
//0x4000 halved (rounded down). A program that has ended (hello leaves at once) still gets silence at that rate.
auto sound(const fs::path& programs) -> void {
  std::printf("sound reaching the front end\n");
  PlayStationPortable::option("Recompiler", "true");
  PlayStationPortable::option("Memory Stick", (scratch / "stick").string().c_str());
  host.game = programPak(programs / "cube.elf", "program.elf");
  Node::System root;
  if(!CHECK(start(root), "the PSP starts with cube.elf")) return;
  auto stream = root->find<Node::Audio::Stream>("Audio");
  if(!CHECK((bool)stream, "the stream is there")) return root->unload();
  stream->setResamplerFrequency(44'100);
  host.sound.clear();
  for(u32 n = 0; n < 60; n++) root->run();
  u64 frames = host.sound.size() / 2;
  CHECK(frames >= 60 * 735 && frames <= 60 * 736 + 2, "735.7 frames a frame: " + std::to_string(frames) + " in 60");
  CHECK(std::all_of(host.sound.begin(), host.sound.end(), [](s32 sample) { return !sample; }), "cube is silent");
  //a ramp of 2048 stereo samples, in a block of its own, handed to channel 0
  auto& kernel = psp.kernel;
  auto block = kernel.allocate(2048 * 4, 0, 0, "sound test");
  if(!CHECK(block != nullptr, "memory for the buffer")) return root->unload();
  auto ramp = [](u32 n) { return s32(n * 15) - 15000; };
  for(u32 n = 0; n < 2048; n++) {
    psp.memory.write(2, block->address + n * 4, u16(ramp(n)));
    psp.memory.write(2, block->address + n * 4 + 2, u16(ramp(n)));
  }
  auto& channel = kernel.audio.channels[0];
  channel.reserved = true, channel.sampleCount = 2048, channel.format = 0;
  host.sound.clear();
  kernel.handOver(0, block->address, 0x8000, 0x4000);
  for(u32 n = 0; n < 10; n++) root->run();
  auto& heard = host.sound;
  u32 at = 0;  //where the ramp starts in what the stream handed on
  while(at + 2 < heard.size() && !(heard[at] == ramp(0) && heard[at + 2] == ramp(1))) at += 2;
  bool exact = at + 2048 * 2 <= heard.size();
  for(u32 n = 0; n < 2048 && exact; n++) {
    exact = heard[at + n * 2] == ramp(n) && heard[at + n * 2 + 1] == (ramp(n) * 0x4000 >> 15);
  }
  CHECK(exact, "a mixer channel's buffer heard sample for sample, its right at half");
  CHECK(at / 2 < 4, "from the frame it was handed over at: " + std::to_string(at / 2) + " frames on");
  root->unload();

  host.game = programPak(programs / "hello.elf", "program.elf");
  if(CHECK(start(root), "the PSP starts with hello")) {
    root->find<Node::Audio::Stream>("Audio")->setResamplerFrequency(44'100);
    std::string printed;
    runToExit(root, printed);
    host.sound.clear();
    for(u32 n = 0; n < 60; n++) root->run();
    frames = host.sound.size() / 2;
    bool rate = frames >= 60 * 735 && frames <= 60 * 736 + 2;
    CHECK(psp.kernel.exited && rate, "a program that has ended: 735.7 frames a frame");
    CHECK(std::all_of(host.sound.begin(), host.sound.end(), [](s32 sample) { return !sample; }), "of silence");
    root->unload();
  }
}

//How many threads draw the GE's pictures (option "GE Threads", taken as the PSP powers on): 0, the default, all the
//host's cores but one; a count as asked, but no more than twice the host's cores, nor 64, however large.
auto drawingThreads() -> void {
  std::printf("the GE's drawing threads\n");
  host.game.reset();
  u32 cores = std::thread::hardware_concurrency();
  u32 most = std::min(cores ? 2 * cores : 64, 64u);
  struct Case { const char* asked; u32 threads; };
  for(auto [asked, threads] : {Case{"0", std::max(1u, cores ? cores - 1 : 1)}, Case{"1", 1},
                               Case{"2", std::min(2u, most)}, Case{"1000", most}, Case{"4294967297", most}}) {
    PlayStationPortable::option("GE Threads", asked);
    Node::System root;
    reports([&] {
      if(!CHECK(start(root), std::string{"the PSP starts, GE Threads "} + asked)) return;
      CHECK(psp.ge.drawing.threads == threads, std::string{"GE Threads "} + asked + ": " +
            std::to_string(psp.ge.drawing.threads) + " threads, not " + std::to_string(threads));
      root->unload();
    });
  }
  PlayStationPortable::option("GE Threads", "0");
}

//Live graphics settings for a running game (PlayStationPortable::applyResolution, applyDrawingThreads,
//applyGraphicsOverlap): called on the emulation thread between frames, they store the setting and apply it at once
//where they can: the drawing threads of the active GE (the render GE with "GE Thread" On), the GE thread on and off
//(settling the active GE and finishing the GPU first), and the resolution of a ready Vulkan renderer (draining the
//GE thread and finishing the active GE before the GPU draws at the new scale; stored alone in Software mode).
auto liveGraphicsSettings() -> void {
  std::printf("the PSP's graphics settings applied live\n");
  using ares::PlayStationPortable::GPU;
  struct Pretend : GPU::Backend {
    auto name() const -> std::string override { return "pretend"; }
    auto makeTarget(u32, u32) -> u32 override { return 1; }
    auto dropTarget(u32) -> void override {}
    auto makeTexture(u32, u32, const u32*, std::shared_ptr<const void>) -> u32 override { return 1; }
    auto dropTexture(u32) -> void override {}
    auto submit(const GPU::Recorded&) -> bool override { return true; }
    auto finish(const GPU::Recorded&) -> bool override { return true; }
    auto read(u32, const u32*&, const u8*&) -> bool override { return false; }
    auto presents() const -> bool override { return false; }
  };
  host.game.reset();
  PlayStationPortable::option("GE Thread", "Off");
  PlayStationPortable::option("GE Threads", "0");
  PlayStationPortable::option("Resolution", "1");
  Node::System root;
  reports([&] {
    if(!CHECK(start(root), "the PSP starts")) return;
    //In Software mode (no GPU), the resolution is stored for the next Vulkan load alone, clamped 1-10.
    PlayStationPortable::applyResolution(4);
    CHECK(psp.resolution == 4 && !psp.gpu, "resolution 4x stored live, no GPU in Software mode");
    PlayStationPortable::applyResolution(99);
    CHECK(psp.resolution == 10, "resolution clamped to 10x live");
    PlayStationPortable::applyResolution(0);
    CHECK(psp.resolution == 1, "resolution clamped to 1x live");
    //Drawing threads: stored (capped at MostGeThreads), counted as power() does, applied to the active GE.
    u32 cores = std::thread::hardware_concurrency();
    u32 most = std::min(cores ? 2 * cores : 64u, 64u);
    PlayStationPortable::applyDrawingThreads(2);
    CHECK(psp.geThreads == 2 && psp.ge.drawing.threads == std::min(2u, most), "drawing threads 2 applied live");
    PlayStationPortable::applyDrawingThreads(1000);
    CHECK(psp.geThreads == 64 && psp.ge.drawing.threads == most, "drawing threads capped live");
    PlayStationPortable::applyDrawingThreads(0);
    CHECK(psp.geThreads == 0 && psp.ge.drawing.threads == std::max(1u, cores ? cores - 1 : 1),
          "drawing threads Auto applied live");
    //Graphics overlap: the GE thread on and off at once; drawing threads go to the render GE when it's on.
    PlayStationPortable::applyGraphicsOverlap(true);
    CHECK((bool)psp.geThreading && psp.geThread == "On", "graphics overlap On turns the GE thread on live");
    PlayStationPortable::applyDrawingThreads(1);
    CHECK(psp.renderGE.drawing.threads == 1, "drawing threads 1 applied live to the render GE");
    PlayStationPortable::applyDrawingThreads(0);
    CHECK(psp.renderGE.drawing.threads == std::max(1u, cores ? cores - 1 : 1),
          "drawing threads Auto applied live to the render GE");
    PlayStationPortable::applyGraphicsOverlap(true);
    CHECK((bool)psp.geThreading, "graphics overlap On again is a no-op");
    PlayStationPortable::applyGraphicsOverlap(false);
    CHECK(!psp.geThreading && psp.geThread == "Off", "graphics overlap Off turns the GE thread off live");
    //Resolution with a ready GPU: the active GE drained and finished, the GPU's targets let go, the new scale taken.
    auto backend = std::make_unique<Pretend>();
    backend->mostScale = 4;
    psp.gpu = std::make_unique<GPU>(std::move(backend));
    psp.ge.setRenderer(psp.gpu.get());
    PlayStationPortable::applyResolution(2);
    CHECK(psp.resolution == 2 && psp.gpu->resolution() == 2, "resolution 2x applied live to the ready GPU");
    PlayStationPortable::applyGraphicsOverlap(true);
    PlayStationPortable::applyResolution(1);
    CHECK(psp.gpu->resolution() == 1 && (bool)psp.geThreading, "resolution changed live with the GE thread on");
    std::vector<u32> shotPixels;
    u32 shotWidth = 0, shotHeight = 0;
    CHECK(!PlayStationPortable::shot(shotPixels, shotWidth, shotHeight),
          "no stale screenshot after a live resolution change");
    root->unload();
  });
  PlayStationPortable::option("GE Thread", "Off");
  PlayStationPortable::option("GE Threads", "0");
  PlayStationPortable::option("Resolution", "1");
}

//The GE on a thread of its own and the PSP's GE timing (docs/psp-core.md, parts 106 and 111): the GE thread keeps the
//GE's pipeline and the emulation thread its times (kernel.hpp's GeRun), so "GE Thread" On starts the thread with
//either "GE Timing", and off and on again it keeps the list's pipeline (System::threadGE()).
auto geThreadAndPspTiming() -> void {
  std::printf("the GE's thread and the PSP's GE timing\n");
  host.game.reset();
  PlayStationPortable::option("GE Thread", "On");
  for(bool pspTiming : {true, false}) {
    std::string timing = pspTiming ? "PSP" : "Fast";
    PlayStationPortable::option("GE Timing", timing.c_str());
    Node::System root;
    reports([&] {
      if(!CHECK(start(root), "the PSP starts, GE Thread On, GE Timing " + timing)) return;
      CHECK(psp.kernel.gePspTiming == pspTiming, "GE Timing " + timing + " taken");
      CHECK((bool)psp.geThreading && psp.ge.thread != nullptr, "GE Timing " + timing + ": the GE on its thread");
      psp.geThreading->drain();
      psp.renderGE.pipe.front = 123.5, psp.renderGE.pipe.back = 456.25;  //(a list's pipeline as a run left it)
      psp.threadGE(false);
      CHECK(psp.ge.pipe.front == 123.5 && psp.ge.pipe.back == 456.25, "GE Timing " + timing + ": the pipeline back");
      psp.threadGE(true);
      CHECK((bool)psp.geThreading, "GE Timing " + timing + ": the thread asked for again");
      CHECK(psp.renderGE.pipe.front == 123.5 && psp.renderGE.pipe.back == 456.25,
            "GE Timing " + timing + ": the pipeline the render GE's again");
      root->unload();
    });
  }
  PlayStationPortable::option("GE Thread", "Off");
  PlayStationPortable::option("GE Timing", "Fast");
}

//The frame the system shows (System::run(), and present() where the GPU presents on the host's window itself, as
//Android's does) is of the frame buffer the frame after the blank shows: one set for the coming vertical sync, if
//one is (Kernel::presentedFrameBuffer(), part 108), else the one shown; from the GPU's target where the GPU drew it.
//A pretend GPU (no Vulkan needed) holds two frame buffers, each drawn whole by a sprite, and says which target each
//frame is read back from, or presented from.
auto presentedFrame() -> void {
  std::printf("the frame shown: the frame buffer set for the coming vertical sync, from the GPU\n");
  using ares::PlayStationPortable::GE;
  using ares::PlayStationPortable::GPU;
  struct Pretend : GPU::Backend {
    u32 targets = 0, textures = 0;
    u32 readFrom = 0, presentedFrom = 0;  //the target the last Readback and the last Present named
    bool presenting = false;
    std::vector<u32> colors = std::vector<u32>(480 * 272, 0xff00'0000);
    std::vector<u8> stencils = std::vector<u8>(480 * 272);
    auto name() const -> std::string override { return "pretend"; }
    auto makeTarget(u32, u32) -> u32 override { return ++targets; }
    auto dropTarget(u32) -> void override {}
    auto makeTexture(u32, u32, const u32*, std::shared_ptr<const void>) -> u32 override { return ++textures; }
    auto dropTexture(u32) -> void override {}
    auto run(const GPU::Recorded& r) -> bool {
      for(auto& c : r.commands) {
        if(c.kind == GPU::Command::Kind::Readback) readFrom = c.target;
        if(c.kind == GPU::Command::Kind::Present) presentedFrom = c.target, presented = true;
      }
      return true;
    }
    auto submit(const GPU::Recorded& r) -> bool override { return run(r); }
    auto finish(const GPU::Recorded& r) -> bool override { return run(r); }
    auto read(u32, const u32*& c, const u8*& s) -> bool override {
      return c = colors.data(), s = stencils.data(), true;
    }
    auto presents() const -> bool override { return presenting; }
  };
  host.game.reset();
  Node::System root;
  if(!CHECK(start(root), "the PSP starts")) return;
  auto backend = std::make_unique<Pretend>();
  auto& pretend = *backend;
  psp.gpu = std::make_unique<GPU>(std::move(backend));
  psp.ge.setRenderer(psp.gpu.get());
  //two frame buffers in VRAM, 512 pixels a row in 8888, each drawn whole: a sprite over its 480x272 (through mode:
  //float u, v; 8888 color; float position), the depth buffer apart from both
  constexpr u32 Vertices = 0x0896'0000, First = 0, Second = 0x8'8000;
  auto bits = [](float value) { u32 word; std::memcpy(&word, &value, 4); return word; };
  for(u32 n : range(2)) {
    auto& c = psp.ge.commands;
    c[GE::FrameBufferPointer] = n ? Second : First, c[GE::FrameBufferWidth] = 512, c[GE::FrameBufferPixelFormat] = 3;
    c[GE::DepthBufferPointer] = 0x11'0000, c[GE::DepthBufferWidth] = 512;
    c[GE::Region2] = 1023 << 10 | 1023, c[GE::Scissor2] = 479 | 271 << 10;
    c[GE::VertexType] = 0x80'019f, c[GE::ShadeMode] = 1;
    u32 to = Vertices;
    for(float corner : {0.0f, 1.0f}) {
      for(u32 word : {bits(0), bits(0), 0xffff'ffffu, bits(480 * corner), bits(272 * corner), bits(0)}) {
        psp.memory.write(4, to, word), to += 4;
      }
    }
    psp.ge.vertexAddress = Vertices;
    psp.ge.primitive(GE::Sprites, 2);  //(not settled: that would put the pixels in memory, the pages memory's)
  }
  //(nothing runs: each frame is its picture alone)
  auto& display = psp.kernel.display;
  display.bufferWidth = 512, display.pixelFormat = 3;
  psp.kernel.exited = true;
  constexpr u32 None = ~0u;
  auto frame = [&](u32 shown, u32 next) {  //the target the frame came from (0: memory's picture)
    display.frameBuffer = 0x0400'0000 | shown;
    display.nextSet = next != None, display.nextFrameBuffer = next != None ? 0x0400'0000 | next : 0;
    display.nextAt = psp.kernel.nextVblank;
    pretend.readFrom = pretend.presentedFrom = 0;
    root->run();
    return pretend.presenting ? pretend.presentedFrom : pretend.readFrom;
  };
  for(bool presenting : {false, true}) {
    pretend.presenting = presenting;
    std::string how = presenting ? "presented: " : "read back: ";
    u32 first = frame(First, None), second = frame(Second, None);
    CHECK(first && second && first != second, how + "each frame buffer shown alone from a target of its own");
    CHECK(frame(Second, First) == first, how + "the one set for the coming vertical sync, not the one shown");
  }
  root->unload();
}

//A GPU that stops answering while it presents on the host's window (Android's Vulkan renderer) lets go of the window
//at the next frame, its backend given no window (which drops its surface, with its swapchain, from it), so that the
//host can draw the software renderer's frames on it; one that presents keeps the window, and so does one that has
//given presenting up without being lost (Vulkan's lets go of its surface itself then). The same with the GE on its
//thread (option "GE Thread"), whose frames' ends present there, each frame checked once the thread has drained. A
//pretend GPU (no Vulkan needed) holds the window it was given last, as Vulkan's does. A lost GPU's backend is given
//no window again at each frame after, where Vulkan's lets go of what a run that never ended kept held (releaseHeld()).
auto lostGpuLetsGoOfTheWindow() -> void {
  std::printf("a GPU lost while it presents: the host's window let go of\n");
  using ares::PlayStationPortable::GPU;
  struct Pretend : GPU::Backend {
    void* shown = nullptr;
    int noWindow = 0;  //(the times it was given none)
    bool gaveUp = false;
    auto name() const -> std::string override { return "pretend"; }
    auto makeTarget(u32, u32) -> u32 override { return 1; }
    auto dropTarget(u32) -> void override {}
    auto makeTexture(u32, u32, const u32*, std::shared_ptr<const void>) -> u32 override { return 1; }
    auto dropTexture(u32) -> void override {}
    auto submit(const GPU::Recorded&) -> bool override { return presented = true; }
    auto finish(const GPU::Recorded&) -> bool override { return presented = true; }
    auto read(u32, const u32*&, const u8*&) -> bool override { return false; }
    auto presents() const -> bool override { return !gaveUp; }
    auto window(void* window) -> void override { shown = window, noWindow += !window; }
  };
  for(std::string thread : {"Off", "On"}) {
    std::string on = " (GE Thread " + thread + ")";
    host.game.reset();
    PlayStationPortable::option("GE Thread", thread.c_str());
    Node::System root;
    if(!CHECK(start(root), "the PSP starts" + on)) break;
    bool threaded = (bool)psp.geThreading;
    CHECK(threaded == (thread == "On"), "the GE on its thread as asked" + on);
    if(threaded) psp.threadGE(false);  //(the GPU the render GE's as the thread starts: threadGE())
    auto backend = std::make_unique<Pretend>();
    auto& pretend = *backend;
    psp.gpu = std::make_unique<GPU>(std::move(backend));
    psp.ge.setRenderer(psp.gpu.get());
    if(threaded) psp.threadGE(true);
    psp.kernel.exited = true;  //(nothing runs: each frame is its picture alone)
    auto frame = [&] { root->run(); if(psp.geThreading) psp.geThreading->drain(); };
    int surface = 0;  //(the host's window, as the host hands it over)
    PlayStationPortable::window(&surface);
    frame(), frame();
    CHECK(pretend.shown == &surface, "presenting: the host's window the GPU's" + on);
    CHECK(PlayStationPortable::presenting(), "and the frames presented on it" + on);
    pretend.gaveUp = true;
    frame();
    CHECK(!PlayStationPortable::presenting(), "given up, not lost: no frame presented" + on);
    CHECK(pretend.shown == &surface, "but the window kept" + on);
    pretend.gaveUp = false;
    frame();
    CHECK(PlayStationPortable::presenting(), "presenting again" + on);
    pretend.lost = true;
    frame();
    CHECK(pretend.shown == nullptr, "lost: the window let go of at the next frame" + on);
    CHECK(!PlayStationPortable::presenting(), "and no frame presented" + on);
    int asked = pretend.noWindow;
    frame();
    CHECK(pretend.shown == nullptr, "and not taken back" + on);
    CHECK(pretend.noWindow > asked, "the backend given no window again at the next frame" + on);
    PlayStationPortable::window(nullptr);
    frame();
    root->unload();
  }
  PlayStationPortable::option("GE Thread", "Off");
}

//A screenshot's settle() (the picture presented last kept at once, where Android's Vulkan renderer presents) with the
//GE on its thread: that thread presents at frames' ends, a frame behind at most, so settle() drains it before it
//touches the GPU. A pretend GPU (no Vulkan needed) slow to present one frame: settle() is back once it has.
auto settleWaitsForTheGeThread() -> void {
  std::printf("settle() with the GE on its thread: the thread drained first\n");
  using ares::PlayStationPortable::GPU;
  struct Pretend : GPU::Backend {
    std::atomic<bool> slow{false};
    std::atomic<u32> submitted{0};
    auto name() const -> std::string override { return "pretend"; }
    auto makeTarget(u32, u32) -> u32 override { return 1; }
    auto dropTarget(u32) -> void override {}
    auto makeTexture(u32, u32, const u32*, std::shared_ptr<const void>) -> u32 override { return 1; }
    auto dropTexture(u32) -> void override {}
    auto submit(const GPU::Recorded&) -> bool override {
      if(slow) std::this_thread::sleep_for(std::chrono::milliseconds(200));
      submitted++;
      return presented = true;
    }
    auto finish(const GPU::Recorded&) -> bool override { return presented = true; }
    auto read(u32, const u32*&, const u8*&) -> bool override { return false; }
    auto presents() const -> bool override { return true; }
    auto window(void*) -> void override {}
  };
  host.game.reset();
  PlayStationPortable::option("GE Thread", "On");
  Node::System root;
  if(CHECK(start(root), "the PSP starts, GE Thread On") && CHECK((bool)psp.geThreading, "the GE on its thread")) {
    psp.threadGE(false);  //(the GPU the render GE's as the thread starts: threadGE())
    auto backend = std::make_unique<Pretend>();
    auto& pretend = *backend;
    psp.gpu = std::make_unique<GPU>(std::move(backend));
    psp.ge.setRenderer(psp.gpu.get());
    psp.threadGE(true);
    psp.kernel.exited = true;  //(nothing runs: each frame is its picture alone)
    int surface = 0;
    PlayStationPortable::window(&surface);
    root->run(), root->run();
    psp.geThreading->drain();
    CHECK(PlayStationPortable::presenting(), "the frames presented on the host's window");
    u32 before = pretend.submitted;
    pretend.slow = true;
    root->run();  //(handed to the thread, 200 ms presenting it; run() waits for a frame behind at most)
    PlayStationPortable::settle();
    CHECK(pretend.submitted == before + 1, "settle() back once the thread has presented the frame handed to it");
    pretend.slow = false;
    PlayStationPortable::window(nullptr);
    root->run();
    root->unload();
  }
  PlayStationPortable::option("GE Thread", "Off");
}

//The frames a program shows reach the front end, with the GE on its thread (option "GE Thread": that thread takes
//each frame's picture as it comes to the frame's end), as without it: each frame's own where the front end asks for it
//(exactFrame, as the runner asks for its PNGs' frames), else the newest the thread has taken, which is that frame's or
//the one before. pspsdk's cube sample, a new picture every frame, 90 frames from its start, a picture each.
auto geThreadFrames(const fs::path& programs) -> void {
  std::printf("the frames shown with the GE on its thread: the same, a frame behind at most\n");
  PlayStationPortable::option("Memory Stick", (scratch / "stick").string().c_str());
  host.game = programPak(programs / "cube.elf", "program.elf");
  constexpr u32 Frames = 90;
  //(each frame run, then the picture the screen hands the front end for it, waited for: none is dropped)
  auto frames = [&](const char* mode, bool exact) {
    PlayStationPortable::option("GE Thread", mode);
    std::vector<std::vector<u32>> shown;
    Node::System root;
    if(!CHECK(start(root), std::string{"the PSP starts with cube.elf, GE Thread "} + mode)) return shown;
    CHECK((bool)psp.geThreading == (std::string{mode} == "On"), std::string{"the GE on its thread: "} + mode);
    for(u32 frame = 0; frame < Frames; frame++) {
      u32 before;
      {
        std::lock_guard lock{host.mutex};
        before = host.frames;
      }
      psp.exactFrame = exact;
      root->run();
      for(u32 tries = 0; tries < 400; tries++) {
        {
          std::lock_guard lock{host.mutex};
          if(host.frames > before) break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
      }
      std::lock_guard lock{host.mutex};
      shown.push_back(host.frame);
    }
    psp.exactFrame = false;
    root->unload();
    return shown;
  };
  auto off = frames("Off", true), on = frames("On", true), behind = frames("On", false);
  PlayStationPortable::option("GE Thread", "Off");
  if(!CHECK(off.size() == Frames && on.size() == Frames && behind.size() == Frames, "every frame shown")) return;
  u32 apart = 0, late = 0, wrong = 0, moving = 0;
  for(u32 frame = 0; frame < Frames; frame++) {
    apart += on[frame] != off[frame];
    if(frame && off[frame] != off[frame - 1]) moving++;
    if(behind[frame] == off[frame]) continue;
    if(frame && behind[frame] == off[frame - 1]) late++;
    else wrong++;
  }
  CHECK(moving > Frames / 2, "the cube moves (" + std::to_string(moving) + " new pictures)");
  CHECK(apart == 0, "each frame's own picture with the GE on its thread (" + std::to_string(apart) + " apart)");
  CHECK(wrong == 0, "without waiting, each frame's or the one before's (" + std::to_string(wrong) + " neither, " +
                    std::to_string(late) + " a frame behind)");
}

//With the GE on its thread, a frame's end waits for that thread only where it's two frames behind, or where the front
//end asks for the frame's own picture (exactFrame); a frame buffer the thread can't take the picture of (in main
//memory, whose stores keep no versions) the frame's end takes itself, the thread done first. The program ended
//(kernel.exited, as after sceKernelExitGame: the frames' ends alone handed over) and the thread held at its gate, let
//go after a second, each frame's end timed.
auto geThreadFrameBound(const fs::path& programs) -> void {
  std::printf("the frames shown with the GE on its thread: waited for two behind, or for the frame's own\n");
  PlayStationPortable::option("Memory Stick", (scratch / "stick").string().c_str());
  PlayStationPortable::option("GE Thread", "On");
  host.game = programPak(programs / "cube.elf", "program.elf");
  Node::System root;
  if(!CHECK(start(root), "the PSP starts with the GE on its thread")) return;
  for(u32 frame = 0; frame < 10; frame++) root->run();
  psp.kernel.exited = true;
  std::atomic<bool> held{false};
  psp.geThreading->drain();  //(the thread reads its gate as it takes each record)
  psp.geThreading->gate = [&](u64) { while(held.load()) std::this_thread::yield(); };
  auto timed = [&] {
    auto started = std::chrono::steady_clock::now();
    root->run();
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
  };
  auto held1s = [&](const std::function<void()>& frames) {
    psp.geThreading->drain();
    held = true;
    std::thread release([&] { std::this_thread::sleep_for(std::chrono::seconds(1)); held = false; });
    frames();
    release.join();
  };
  double ahead = 0, behind = 0, exact = 0, memory = 0;
  held1s([&] { ahead = timed(), behind = timed(); });
  CHECK(ahead < 0.5, "a frame behind: no wait (" + std::to_string(ahead) + " s)");
  CHECK(behind > 0.7, "two frames behind: a wait till the thread goes on (" + std::to_string(behind) + " s)");
  held1s([&] { psp.exactFrame = true, exact = timed(), psp.exactFrame = false; });
  CHECK(exact > 0.7, "the frame's own picture asked for: waited for (" + std::to_string(exact) + " s)");
  //(one color all over, in main memory: the frame's end shows it at once, the thread still held)
  for(u32 n = 0; n < 512 * 272; n++) psp.memory.write(4, 0x0880'0000 + n * 4, 0x0040'80c0);
  psp.kernel.display.frameBuffer = 0x0880'0000, psp.kernel.display.nextSet = false;
  psp.kernel.display.bufferWidth = 512, psp.kernel.display.pixelFormat = 3;
  u32 before;
  {
    std::lock_guard lock{host.mutex};
    before = host.frames;
  }
  std::vector<u32> shown;
  held1s([&] {
    memory = timed();
    for(u32 tries = 0; tries < 100; tries++) {
      {
        std::lock_guard lock{host.mutex};
        if(host.frames > before) break;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    std::lock_guard lock{host.mutex};
    shown = host.frame;
  });
  bool even = !shown.empty() && std::all_of(shown.begin(), shown.end(), [&](u32 pixel) { return pixel == shown[0]; });
  CHECK(memory < 0.5 && even, "a frame buffer in main memory: its picture taken at the frame's end (" +
                                  std::to_string(memory) + " s)");
  psp.geThreading->drain();
  psp.geThreading->gate = nullptr;
  root->unload();
  PlayStationPortable::option("GE Thread", "Off");
}

//The GE on its thread stuck (a driver call that never returns, which a test hook stands for: the thread held at its
//gate): saving a state gives up after two seconds, with no state, and loading one gives up the same way, refused; so
//does unloading, which leaves the thread be with the machine under it (PlayStationPortable::wedged()); a load is
//refused while it's stuck; let go, it's joined (unwedge()) and a game loads and runs again.
auto geThreadStuck(const fs::path& programs) -> void {
  std::printf("the GE on its thread stuck: saving and unloading give up, loads wait for it\n");
  PlayStationPortable::option("Memory Stick", (scratch / "stick").string().c_str());
  PlayStationPortable::option("GE Thread", "On");
  host.game = programPak(programs / "cube.elf", "program.elf");
  Node::System root;
  if(!CHECK(start(root), "the PSP starts with the GE on its thread")) return;
  for(u32 frame = 0; frame < 10; frame++) root->run();
  auto healthy = root->serialize(true);  //(saved before it's stuck, loaded while it is)
  std::atomic<bool> held{true};
  psp.geThreading->drain();  //(the thread reads its gate as it takes each record)
  psp.geThreading->gate = [&](u64) { while(held.load()) std::this_thread::yield(); };
  auto shown = psp.kernel.showing();
  psp.geThreading->frame({psp.frames + 1, shown.frameBuffer, shown.bufferWidth, shown.pixelFormat, shown.width,
                          shown.height});
  //(each call timed on a thread of its own: one still waiting after 5 s would wait for ever, so the thread is let go
  //for it to end, and the check after it fails, the checks after that too)
  auto timed = [&](const std::function<void()>& what) {
    auto started = std::chrono::steady_clock::now();
    std::atomic<bool> done{false};
    std::thread call([&] { what(), done = true; });
    while(!done && std::chrono::steady_clock::now() - started < std::chrono::seconds(5)) {
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    double took = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    if(!done) held = false;
    call.join();
    return took;
  };
  serializer state;
  double took = timed([&] { state = root->serialize(true); });
  CHECK(state.size() == 0 && took >= 1.9 && took < 4, "no state saved, after " + std::to_string(took) + " s");
  bool loaded = true;
  serializer load{healthy.data(), healthy.size()};
  took = timed([&] { loaded = root->unserialize(load); });
  CHECK(!loaded && took >= 1.9 && took < 4, "no state loaded, after " + std::to_string(took) + " s");
  took = timed([&] { root->unload(); });
  CHECK(took >= 1.9 && took < 4, "the unload gives up after " + std::to_string(took) + " s");
  CHECK(PlayStationPortable::wedged(), "the thread left be, stuck");
  Node::System again;
  bool refused = false;
  took = timed([&] { refused = !PlayStationPortable::load(again, "[Sony] PlayStation Portable"); });
  CHECK(refused && took < 4, "a load refused while it's stuck");
  bool unwedged = true;
  took = timed([&] { unwedged = PlayStationPortable::unwedge(50); });
  CHECK(!unwedged && took < 4, "still stuck after 50 ms more");
  held = false;
  CHECK(PlayStationPortable::unwedge(2000) && !PlayStationPortable::wedged(), "let go, it's joined");
  if(CHECK(start(again), "a game loads again")) {
    for(u32 frame = 0; frame < 10; frame++) again->run();
    CHECK(psp.geThreading && !psp.kernel.exited, "and runs on its thread");
    again->unload();
  }
  PlayStationPortable::option("GE Thread", "Off");
}

//Where the host gives no memory that code may run from, the recompiler turns itself off, and the interpreter runs
//the program instead. (Asking for no code memory at all stands for that: the host refuses the mapping.)
auto noCodeMemory(const fs::path& programs) -> void {
  std::printf("no memory for compiled code: the interpreter runs the program\n");
  PlayStationPortable::option("Memory Stick", (scratch / "stick").string().c_str());
  PlayStationPortable::option("Recompiler", "true");
  host.game = programPak(programs / "hello.elf", "program.elf");
  psp.cpu.recompiler.codeMemory = 0;
  Node::System root;
  if(CHECK(start(root), "the PSP starts")) {
    std::string printed;
    runToExit(root, printed);
    CHECK(!psp.cpu.recompiler.enabled && !compiledAny(), "the recompiler turned itself off");
    CHECK(printed.find("hello from a PSP program 42") != std::string::npos, "the program ran all the same");
    root->unload();
  }
  psp.cpu.recompiler.codeMemory = 32_MiB;
}

//The system's fonts (option "Fonts", the owner's folder of PGF files): none without it; with it, the folder's, read
//as the PSP powers on, in the list's eighteen places; none kept once the game unloads. (The font library itself is
//tests/psp's font.cpp.)
auto systemFonts(const fs::path& programs) -> void {
  std::printf("the system's fonts from the Fonts option\n");
  PlayStationPortable::option("Memory Stick", (scratch / "stick").string().c_str());
  host.game = programPak(programs / "hello.elf", "program.elf");
  pgf_maker::FontFolder folder({0, 1});
  Node::System root;
  PlayStationPortable::option("Fonts", "");
  if(CHECK(start(root), "the PSP starts without fonts")) {
    CHECK(!psp.kernel.fontsInstalled() && psp.kernel.systemFonts.empty(), "no fonts without the option");
    root->unload();
  }
  PlayStationPortable::option("Fonts", folder.path.string().c_str());
  if(CHECK(start(root), "the PSP starts with the fonts")) {
    auto& fonts = psp.kernel.systemFonts;
    CHECK(psp.kernel.fontsInstalled() && fonts.size() == 18, "the folder's fonts, in the list's eighteen places");
    CHECK(fonts.size() == 18 && fonts[1].pgf && fonts[1].pgf->name == "FTT-NewRodin Pro Latin" && !fonts[2].pgf,
          "ltn0.pgf read, ltn1.pgf missing");
    root->unload();
    CHECK(psp.kernel.systemFonts.empty(), "none kept once the game unloads");
  }
  PlayStationPortable::option("Fonts", "");
}

//The system's dialogs shown by the front end (option "Dialogs", taken at the next power on; part 73): without it the
//kernel answers them, with it a message the program starts asks through the system's functions (dialogID(),
//dialog(), dialogBytes(), the byte form the kernel writes), takes the answer in byte form once (answer()), and
//finishes with it; a request outstanding is gone once the game unloads.
auto frontDialogs(const fs::path& programs) -> void {
  std::printf("the system's dialogs from the Dialogs option\n");
  PlayStationPortable::option("Memory Stick", (scratch / "stick").string().c_str());
  host.game = programPak(programs / "hello.elf", "program.elf");
  Node::System root;
  constexpr u32 Parameters = 0x0900'0000;
  auto message = [&] {  //(a message's parameters, the second size, Yes and No, started and running)
    psp.memory.fill(Parameters, 0, 0x244);
    psp.memory.write(4, Parameters, 0x244);
    psp.memory.write(4, Parameters + 8, 1);
    psp.memory.write(4, Parameters + 52, 1);
    psp.memory.copyIn(Parameters + 60, "Continue?", 10);
    psp.memory.write(4, Parameters + 572, 0x11);
    psp.cpu.ipu.r[4] = Parameters;
    psp.kernel.sceUtilityMsgDialogInitStart();
    psp.kernel.cycles += 300 * (PlayStationPortable::Kernel::CPUFrequency / 1000);
    psp.kernel.sceUtilityMsgDialogUpdate();
  };
  PlayStationPortable::option("Dialogs", "false");
  if(CHECK(start(root), "the PSP starts without the Dialogs option")) {
    CHECK(!psp.kernel.frontDialogs, "dialogs answered at once without it");
    message();
    CHECK(PlayStationPortable::dialogID() == 0 && psp.memory.read(4, Parameters + 576) == 1, "a message answered Yes");
    root->unload();
  }
  PlayStationPortable::option("Dialogs", "true");
  if(CHECK(start(root), "the PSP starts with the Dialogs option")) {
    CHECK(psp.kernel.frontDialogs, "dialogs shown by the front end with it");
    message();
    u32 id = PlayStationPortable::dialogID();
    auto request = PlayStationPortable::dialog();
    CHECK(id && request.id == id && request.text == "Continue?" && request.buttons == 2, "the message asks");
    CHECK(PlayStationPortable::dialogBytes() == PlayStationPortable::Kernel::dialogBytes(request), "in byte form too");
    std::vector<u8> no = {1, 0, 0, 0, u8(id), u8(id >> 8), u8(id >> 16), u8(id >> 24), 2, 0, 0, 0,
                          0xff, 0xff, 0xff, 0xff, 0, 0, 0, 0, 0, 0, 0, 0};
    CHECK(PlayStationPortable::answer(no) && !PlayStationPortable::answer(no), "answered No in byte form, once");
    psp.kernel.sceUtilityMsgDialogUpdate();
    CHECK(psp.memory.read(4, Parameters + 576) == 2 && !PlayStationPortable::dialogID(), "finished with No");
    psp.kernel.cycles += 30 * (PlayStationPortable::Kernel::CPUFrequency / 1000);
    psp.kernel.sceUtilityMsgDialogShutdownStart();
    psp.kernel.cycles += 30 * (PlayStationPortable::Kernel::CPUFrequency / 1000);
    message();
    CHECK(PlayStationPortable::dialogID() != 0, "asked again");
    root->unload();
    CHECK(PlayStationPortable::dialogID() == 0 && PlayStationPortable::dialogBytes().empty(), "none once unloaded");
  }
  PlayStationPortable::option("Dialogs", "false");
}

//The CPU's JIT fast paths on the system's own CPU and memory: sqrt.s and several FPU instructions in one block,
//then jr/jalr's inline target cache across a section invalidation (a cached target must miss and run the new code).
auto cpuJitRegressions(const fs::path& programs) -> void {
  std::printf("the CPU's compiled sqrt.s, FPU blocks and jr/jalr cache across an invalidation\n");
  host.game = programPak(programs / "hello.elf", "program.elf");
  Node::System root;
  if(!CHECK(start(root), "the PSP starts for the CPU's checks")) return;
  auto writeWord = [](u32 address, u32 word) { psp.memory.write(4, address, word); };
  constexpr u32 Base = 0x0880'0000, Target = 0x0880'1000;
  //sqrt.s f1,f0 (4.0 -> 2.0), add.s f2,f1,f1 (4.0), mul.s f3,f2,f1 (8.0), moved to r2-r4, then halt
  writeWord(Base + 0x00, 0x3c01'4080);  //lui r1, 0x4080
  writeWord(Base + 0x04, 0x4481'0000);  //mtc1 r1, f0
  writeWord(Base + 0x08, 0x4600'0044);  //sqrt.s f1, f0
  writeWord(Base + 0x0c, 0x4601'0880);  //add.s f2, f1, f1
  writeWord(Base + 0x10, 0x4602'08c2);  //mul.s f3, f2, f1
  writeWord(Base + 0x14, 0x4402'0800);  //mfc1 r2, f1
  writeWord(Base + 0x18, 0x4403'1000);  //mfc1 r3, f2
  writeWord(Base + 0x1c, 0x4404'1800);  //mfc1 r4, f3
  writeWord(Base + 0x20, 0x7000'0000);  //halt
  psp.cpu.power(Base);
  psp.cpu.recompiler.enabled = true;
  psp.cpu.run(10000);
  CHECK(psp.cpu.ipu.r[2] == 0x4000'0000 && psp.cpu.ipu.r[3] == 0x4080'0000 && psp.cpu.ipu.r[4] == 0x4100'0000,
        "sqrt.s and the FPU block give 2, 4 and 8");
  //jalr t0 (into another section) and jr ra, both with delay slots; a dropped section must flush the target caches
  writeWord(Base + 0x00, 0x3c08'0880);  //lui t0, 0x0880
  writeWord(Base + 0x04, 0x3508'1000);  //ori t0, t0, 0x1000
  writeWord(Base + 0x08, 0x0100'f809);  //jalr ra, t0
  writeWord(Base + 0x0c, 0x2442'0001);  //addiu r2, r2, 1
  writeWord(Base + 0x10, 0x7000'0000);  //halt
  writeWord(Target + 0x00, 0x03e0'0008);  //jr ra
  writeWord(Target + 0x04, 0x2463'0001);  //addiu r3, r3, 1
  psp.cpu.power(Base);
  psp.cpu.recompiler.enabled = true;
  psp.cpu.run(10000);
  CHECK(psp.cpu.ipu.r[2] == 1 && psp.cpu.ipu.r[3] == 1, "jalr and jr run their targets");
  writeWord(Target + 0x04, 0x2463'0005);  //addiu r3, r3, 5
  psp.cpu.recompiler.invalidateRange(Target + 0x04, 4);
  psp.cpu.ipu.r[2] = psp.cpu.ipu.r[3] = 0;
  psp.cpu.ipu.pc = Base, psp.cpu.ipu.pd = Base + 4;
  psp.cpu.scc.halted = 0;
  psp.cpu.run(10000);
  CHECK(psp.cpu.ipu.r[2] == 1 && psp.cpu.ipu.r[3] == 5, "a cached jalr target misses after its section is dropped");
  writeWord(Base + 0x0c, 0x2442'0003);  //addiu r2, r2, 3
  psp.cpu.recompiler.invalidateRange(Base + 0x0c, 4);
  psp.cpu.ipu.r[2] = psp.cpu.ipu.r[3] = 0;
  psp.cpu.ipu.pc = Base, psp.cpu.ipu.pd = Base + 4;
  psp.cpu.scc.halted = 0;
  psp.cpu.run(10000);
  CHECK(psp.cpu.ipu.r[2] == 3 && psp.cpu.ipu.r[3] == 5, "a cached jr target misses after its section is dropped");
  root->unload();
}

//The CPU's native ROUND.W.S, CEIL.W.S, FLOOR.W.S and CVT.W.S (and TRUNC.W.S), bit for bit against the interpreter:
//positive and negative values, exact halfways, -0.0, subnormals with and without flush-to-zero, +/-2^31, overflow,
//infinities, NaN, every FCSR rounding mode, and an FCSR change after the block was compiled.
auto cpuFpuToWordRegressions() -> void {
  std::printf("the CPU's compiled FPU conversions to integers\n");
  host.game.reset();
  PlayStationPortable::option("Recompiler", "true");
  Node::System root;
  if(!CHECK(start(root), "the PSP starts for the FPU's integer conversions")) return;
  constexpr u32 Base = 0x0880'0000;
  auto writeWord = [](u32 address, u32 word) { psp.memory.write(4, address, word); };
  auto bitsOf = [](float value) { u32 bits; std::memcpy(&bits, &value, 4); return bits; };
  auto fop = [](u32 funct, u32 fs, u32 fd) -> u32 {
    return 0x4600'0000 | fs << 11 | fd << 6 | funct;
  };
  auto mtc1 = [](u32 rt, u32 fs) -> u32 { return 0x4480'0000 | rt << 16 | fs << 11; };
  auto mfc1 = [](u32 rt, u32 fs) -> u32 { return 0x4400'0000 | rt << 16 | fs << 11; };
  auto ctc1 = [](u32 rt) -> u32 { return 0x44c0'f800 | rt << 16; };
  auto lui = [](u32 rt, u32 imm) -> u32 { return 0x3c00'0000 | rt << 16 | (imm & 0xffff); };
  auto ori = [](u32 rt, u32 rs, u32 imm) -> u32 { return 0x3400'0000 | rs << 21 | rt << 16 | (imm & 0xffff); };

  struct Result { u32 word = 0, fp = 0; };
  auto run = [&](bool recompile, u32 csr, u32 source) -> Result {
    auto& cpu = psp.cpu;
    cpu.recompiler.enabled = recompile;
    cpu.scc.halted = 0;
    cpu.ipu.pc = Base, cpu.ipu.pd = Base + 4;
    cpu.ipu.r[1] = cpu.ipu.r[2] = cpu.ipu.r[3] = 0;
    cpu.fpu.r[0] = source, cpu.fpu.r[2] = 0;
    cpu.fpu.csr = csr;
    cpu.instructionsRun = 0;
    cpu.runLimit = 0;
    cpu.run(1000);
    return {cpu.ipu.r[2], cpu.fpu.r[2]};
  };

  struct Value { const char* name; u32 bits; };
  const Value values[] = {
    {"+0.0", 0x0000'0000}, {"-0.0", 0x8000'0000},
    {"+0.5", bitsOf(0.5f)}, {"-0.5", bitsOf(-0.5f)},
    {"+1.0", bitsOf(1.0f)}, {"-1.0", bitsOf(-1.0f)},
    {"+1.5", bitsOf(1.5f)}, {"-1.5", bitsOf(-1.5f)},
    {"+2.5", bitsOf(2.5f)}, {"-2.5", bitsOf(-2.5f)},
    {"+3.5", bitsOf(3.5f)}, {"-3.5", bitsOf(-3.5f)},
    {"+0.25", bitsOf(0.25f)}, {"-0.25", bitsOf(-0.25f)},
    {"+1.25", bitsOf(1.25f)}, {"-1.25", bitsOf(-1.25f)},
    {"+subnormal", 0x0000'0001}, {"-subnormal", 0x8000'0001},
    {"+max subnormal", 0x007f'ffff}, {"-max subnormal", 0x807f'ffff},
    {"+2^31", 0x4f00'0000}, {"-2^31", 0xcf00'0000},
    {"+2^31+128", 0x4f00'0001}, {"-2^31-128", 0xcf00'0001},
    {"+1e30", bitsOf(1.0e30f)}, {"-1e30", bitsOf(-1.0e30f)},
    {"+inf", 0x7f80'0000}, {"-inf", 0xff80'0000},
    {"qNaN", 0x7fc0'0000}, {"sNaN", 0x7f80'0001},
  };
  struct Op { const char* name; u32 funct; };
  const Op ops[] = {
    {"round.w.s", 0x0c}, {"trunc.w.s", 0x0d}, {"ceil.w.s", 0x0e}, {"floor.w.s", 0x0f}, {"cvt.w.s", 0x24},
  };
  u32 cases = 0, mismatches = 0;
  for(auto& op : ops) {
    for(bool flush : {false, true}) {
      u32 code[] = {fop(op.funct, 0, 2), mfc1(2, 2), 0x7000'0000};
      for(u32 n = 0; n < 3; n++) writeWord(Base + n * 4, code[n]);
      u32 compileCsr = flush ? 0x0100'0000 : 0;
      for(u32 mode : {0u, 1u, 2u, 3u}) {
        u32 csr = compileCsr | mode;
        for(auto& value : values) {
          auto jit = run(true, csr, value.bits);
          auto interp = run(false, csr, value.bits);
          cases++;
          if(jit.word != interp.word || jit.fp != interp.fp) {
            if(mismatches++ < 8) {
              std::printf("  %s flush %u csr %08x %s (%08x): jit %08x/%08x, interpreter %08x/%08x\n",
                          op.name, u32(flush), csr, value.name, value.bits, jit.word, jit.fp, interp.word, interp.fp);
            }
          }
        }
      }
    }
  }
  CHECK(mismatches == 0, "all FPU to-integer conversions match the interpreter");
  CHECK(cases >= 1200, "the FPU to-integer checks covered every value, mode and flush setting");

  auto one = [&](const char* what, u32 funct, u32 csr, u32 bits, u32 expected) {
    u32 code[] = {fop(funct, 0, 2), mfc1(2, 2), 0x7000'0000};
    for(u32 n = 0; n < 3; n++) writeWord(Base + n * 4, code[n]);
    auto jit = run(true, csr, bits);
    auto interp = run(false, csr, bits);
    bool same = jit.word == interp.word && jit.fp == interp.fp;
    bool got = jit.word == expected && jit.fp == expected;
    if(!same || !got) {
      std::printf("  %s: jit %08x/%08x, interpreter %08x/%08x, expected %08x\n",
                  what, jit.word, jit.fp, interp.word, interp.fp, expected);
    }
    CHECK(same && got, std::string{what} + ": JIT and interpreter agree on the expected result");
  };
  const u32 Ftz = 0x0100'0000;
  one("round.w.s 2.5", 0x0c, 0, bitsOf(2.5f), 2);
  one("round.w.s 3.5", 0x0c, 0, bitsOf(3.5f), 4);
  one("round.w.s -2.5", 0x0c, 0, bitsOf(-2.5f), u32(-2));
  one("round.w.s -3.5", 0x0c, 0, bitsOf(-3.5f), u32(-4));
  one("round.w.s 0.5", 0x0c, 0, bitsOf(0.5f), 0);
  one("round.w.s -0.5", 0x0c, 0, bitsOf(-0.5f), 0);
  one("round.w.s 1.5", 0x0c, 0, bitsOf(1.5f), 2);
  one("round.w.s -1.5", 0x0c, 0, bitsOf(-1.5f), u32(-2));
  one("round.w.s ignores FCSR down", 0x0c, 3, bitsOf(3.5f), 4);
  one("round.w.s -0.0", 0x0c, 0, 0x8000'0000, 0);
  one("ceil.w.s 0.5", 0x0e, 0, bitsOf(0.5f), 1);
  one("ceil.w.s -0.5", 0x0e, 0, bitsOf(-0.5f), 0);
  one("ceil.w.s +subnormal", 0x0e, 0, 0x0000'0001, 1);
  one("ceil.w.s -subnormal", 0x0e, 0, 0x8000'0001, 0);
  one("ceil.w.s +subnormal FTZ", 0x0e, Ftz, 0x0000'0001, 0);
  one("ceil.w.s ignores FCSR down", 0x0e, 3, bitsOf(1.25f), 2);
  one("floor.w.s -0.5", 0x0f, 0, bitsOf(-0.5f), u32(-1));
  one("floor.w.s +subnormal", 0x0f, 0, 0x0000'0001, 0);
  one("floor.w.s -subnormal", 0x0f, 0, 0x8000'0001, u32(-1));
  one("floor.w.s -subnormal FTZ", 0x0f, Ftz, 0x8000'0001, 0);
  one("floor.w.s ignores FCSR up", 0x0f, 2, bitsOf(-1.25f), u32(-2));
  one("cvt.w.s nearest 2.5", 0x24, 0, bitsOf(2.5f), 2);
  one("cvt.w.s nearest -2.5", 0x24, 0, bitsOf(-2.5f), u32(-2));
  one("cvt.w.s toward zero 1.5", 0x24, 1, bitsOf(1.5f), 1);
  one("cvt.w.s up -1.5", 0x24, 2, bitsOf(-1.5f), u32(-1));
  one("cvt.w.s down -1.5", 0x24, 3, bitsOf(-1.5f), u32(-2));
  one("cvt.w.s down 1.5", 0x24, 3, bitsOf(1.5f), 1);
  for(auto& op : ops) {
    auto name = std::string{op.name};
    one((name + " +inf").c_str(), op.funct, 0, 0x7f80'0000, 0x7fff'ffff);
    one((name + " -inf").c_str(), op.funct, 0, 0xff80'0000, 0x8000'0000);
    one((name + " qNaN").c_str(), op.funct, 0, 0x7fc0'0000, 0x7fff'ffff);
    one((name + " sNaN").c_str(), op.funct, 0, 0x7f80'0001, 0x7fff'ffff);
    one((name + " +2^31").c_str(), op.funct, 0, 0x4f00'0000, 0x7fff'ffff);
    one((name + " -2^31").c_str(), op.funct, 0, 0xcf00'0000, 0x8000'0000);
    one((name + " +2^31+128").c_str(), op.funct, 0, 0x4f00'0001, 0x7fff'ffff);
    one((name + " -2^31-128").c_str(), op.funct, 0, 0xcf00'0001, 0x8000'0000);
    one((name + " overflow").c_str(), op.funct, 0, bitsOf(1.0e30f), 0x7fff'ffff);
  }

  //An FCSR change by CTC1 inside the block, after the block was compiled with 0: the mode guard must send these to
  //the interpreter (CEIL of a subnormal with FTZ set is 0, rather than native 1; CVT.W.S follows the new mode).
  auto guarded = [&](const char* what, u32 funct, u32 csrInProgram, u32 source, u32 expected) {
    std::vector<u32> code = {
      lui(3, csrInProgram >> 16), ori(3, 3, csrInProgram & 0xffff), ctc1(3),
      lui(1, source >> 16), ori(1, 1, source & 0xffff), mtc1(1, 0),
      fop(funct, 0, 2), mfc1(2, 2), 0x7000'0000,
    };
    for(u32 n = 0; n < code.size(); n++) writeWord(Base + n * 4, code[n]);
    auto jit = run(true, 0, 0);
    auto interp = run(false, 0, 0);
    bool same = jit.word == interp.word && jit.fp == interp.fp;
    bool got = jit.word == expected && jit.fp == expected;
    if(!same || !got) {
      std::printf("  %s: jit %08x/%08x, interpreter %08x/%08x, expected %08x\n",
                  what, jit.word, jit.fp, interp.word, interp.fp, expected);
    }
    CHECK(same && got, std::string{what} + ": CTC1 mode change takes the interpreter's result");
  };
  guarded("ceil.w.s +subnormal, CTC1 FTZ", 0x0e, Ftz, 0x0000'0001, 0);
  guarded("cvt.w.s 1.5, CTC1 toward zero", 0x24, 1, bitsOf(1.5f), 1);
  guarded("cvt.w.s 1.5, CTC1 up", 0x24, 2, bitsOf(1.5f), 2);
  guarded("cvt.w.s -1.5, CTC1 down", 0x24, 3, bitsOf(-1.5f), u32(-2));
  psp.cpu.recompiler.enabled = true;
  psp.cpu.power(0);  //(clear the compiled sections so the tests after this start from a fresh recompiler)
  root->unload();
}

}

auto main() -> int {
  std::setvbuf(stdout, nullptr, _IONBF, 0);  //each line out as it's printed, should a check crash
  ares::platform = &host;
  scratch = fs::temp_directory_path() / ("phobos-psp-ares-" + std::to_string(::getpid()));
  fs::remove_all(scratch);
  fs::create_directories(scratch);

  //"GE Timing" is "PSP" till a front end says otherwise (the owner's choice); the checks after this one choose "Fast",
  //master's timing, but for the one that tries both (geThreadAndPspTiming())
  std::printf("the GE timed as the PSP's by default\n");
  CHECK(psp.gePspTiming, "GE Timing PSP by default");
  PlayStationPortable::option("GE Timing", "Fast");
  cpuFpuToWordRegressions();
  names();
  nodeTree();
  screenGeometry();
  fileIoOption();
  drawingThreads();
  liveGraphicsSettings();
  geThreadAndPspTiming();
  presentedFrame();
  lostGpuLetsGoOfTheWindow();
  settleWaitsForTheGeThread();
  bool programsRun = false;
  if(auto programs = std::getenv("PSP_TEST_PROGRAMS"); programs && fs::exists(fs::path{programs} / "hello.elf")) {
    programsRun = true;
    cpuJitRegressions(fs::path{programs});
    //on the recompiler (as the front ends run it) and on the interpreter, its fallback
    for(bool recompile : {true, false}) {
      std::printf("[%s]\n", recompile ? "recompiler" : "interpreter");
      PlayStationPortable::option("Recompiler", recompile ? "true" : "false");
      program(fs::path{programs}, recompile);
      programOnTheMemoryStick(fs::path{programs});
    }
    noCodeMemory(fs::path{programs});
    discImage(fs::path{programs});
    discInfoChd();
    descriptorFiles(fs::path{programs});
    states(fs::path{programs});
    sound(fs::path{programs});
    systemFonts(fs::path{programs});
    frontDialogs(fs::path{programs});
    geThreadFrames(fs::path{programs});
    geThreadFrameBound(fs::path{programs});
    geThreadStuck(fs::path{programs});
  } else {
    std::printf("PSP_TEST_PROGRAMS isn't set (or has no hello.elf): the checks that run a program are skipped\n");
    //(a failure where the run must have them: PHOBOS_TESTS_REQUIRE naming "programs", as CI's does)
    //(the names, spaces left out, as tests/allegrex/harness.hpp takes them)
    std::string required = std::getenv("PHOBOS_TESTS_REQUIRE") ? std::getenv("PHOBOS_TESTS_REQUIRE") : "";
    required.erase(std::remove_if(required.begin(), required.end(), [](char c) { return std::isspace(u8(c)); }),
                   required.end());
    CHECK(("," + required + ",").find(",programs,") == std::string::npos,
          "programs are required here (PHOBOS_TESTS_REQUIRE), and PSP_TEST_PROGRAMS has no hello.elf");
  }

  fs::remove_all(scratch);
  std::printf("%d checks, %d failed%s\n", checks, failures, programsRun ? "" : ", the programs' checks skipped");
  return failures ? 1 : 0;
}
