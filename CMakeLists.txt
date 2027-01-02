cmake_minimum_required(VERSION 3.22)
project(phobos LANGUAGES C CXX)

# Android builds libphobos_android.so for the Gradle app. Everywhere else this builds the
# desktop program, phobos, which runs the same cores and runner under SDL.
set(PHOBOS_DEFINITIONS BUILD_RELEASE VULKAN VK_NO_PROTOTYPES MIA_LIBRARY SLJIT_HAVE_CONFIG_PRE=1 SLJIT_HAVE_CONFIG_POST=1 SLJIT_DEBUG=0 ARES_ENABLE_ZIP ARES_ENABLE_CHD CORE_A26 CORE_CV CORE_FC CORE_GB CORE_GBA CORE_MD CORE_MS CORE_MSX CORE_N64 CORE_NG CORE_NGP CORE_PCE CORE_PS1 CORE_PSP CORE_SATURN CORE_SFC CORE_SG CORE_SPEC CORE_WS PHOBOS_TAPE_SPEED)
# The cores' speed/accuracy profile: PROFILE_PERFORMANCE (the default, exactly as on master) or, with
# -DPHOBOS_PROFILE_ACCURACY=ON, PROFILE_ACCURACY. Exactly one is always defined: ares/pce/psg/psg.cpp
# compiles an empty PSG::main() when neither is (the PC Engine's audio never starts), and
# ares/sfc/cpu/timing.cpp synchronizes the S-CPU's coprocessors after every step without PROFILE_PERFORMANCE.
option(PHOBOS_PROFILE_ACCURACY "Build with PROFILE_ACCURACY instead of PROFILE_PERFORMANCE" OFF)
if(PHOBOS_PROFILE_ACCURACY)
  list(APPEND PHOBOS_DEFINITIONS PROFILE_ACCURACY)
else()
  list(APPEND PHOBOS_DEFINITIONS PROFILE_PERFORMANCE)
endif()

if(ANDROID)
  add_compile_definitions(${PHOBOS_DEFINITIONS} SLJIT_CONFIG_ARM_64=1)
  add_compile_options(-w -O3 -flto=thin -ftree-vectorize -funroll-loops -fno-math-errno -fno-trapping-math)
  add_subdirectory(thirdparty/libadrenotools)
else()
  # SDL is configured before the core's definitions and include paths exist, so it builds
  # with its own: the core's VULKAN macro breaks SDL's GPU driver table.
  include(FetchContent)
  FetchContent_Declare(SDL3
    GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
    GIT_TAG release-3.2.30
    GIT_SHALLOW TRUE)
  set(SDL_SHARED OFF CACHE BOOL "" FORCE)
  set(SDL_STATIC ON CACHE BOOL "" FORCE)
  set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
  set(SDL_TESTS OFF CACHE BOOL "" FORCE)
  set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
  FetchContent_MakeAvailable(SDL3)

  set(CMAKE_CXX_STANDARD 20)
  set(CMAKE_CXX_STANDARD_REQUIRED ON)
  add_compile_definitions(${PHOBOS_DEFINITIONS})
  add_compile_options(-w)
  # sljit picks its target from the compiler (x86-64 or ARM64). On x86-64 the N64 RSP's
  # vector unit uses SSE4.1 when the compiler may emit it, and a scalar path otherwise.
  if(APPLE)
    add_compile_options("SHELL:-Xarch_x86_64 -msse4.1")
  elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$")
    add_compile_options(-msse4.1)
  endif()
  # desktop/compat/android/log.h stands in for the NDK's logging header.
  include_directories(BEFORE ${CMAKE_CURRENT_SOURCE_DIR}/desktop/compat)
endif()

include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/nall/nall
    ${CMAKE_CURRENT_SOURCE_DIR}/nall
    ${CMAKE_CURRENT_SOURCE_DIR}/libco
    ${CMAKE_CURRENT_SOURCE_DIR}/ares
    ${CMAKE_CURRENT_SOURCE_DIR}/android/app/src/main/cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/ares/n64/vulkan/parallel-rdp
    ${CMAKE_CURRENT_SOURCE_DIR}/ares/n64/vulkan/parallel-rdp/vulkan
    ${CMAKE_CURRENT_SOURCE_DIR}/ares/n64/vulkan/parallel-rdp/util
    ${CMAKE_CURRENT_SOURCE_DIR}/ares/n64/vulkan/parallel-rdp/parallel-rdp
    ${CMAKE_CURRENT_SOURCE_DIR}/thirdparty
    ${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/libadrenotools/include
    ${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/volk
    ${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/vma
    ${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/sljit
    ${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/CMakeLists.txt
    ${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/GL
    ${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/KHR
    ${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/TZXFile
    ${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/jansson
    ${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/libchdr/include
    ${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/libchdr/deps/miniz-3.1.1
    ${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/libchdr/deps/zstd-1.5.7
    ${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/libchdr/deps/lzma-25.01/src/real
    ${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/librashader/include
    ${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/qon
    ${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/sljit.h
    ${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/sljit/sljit_src
    ${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/sljitAllocator.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/sljitConfigPost.h
    ${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/sljitConfigPre.h
    ${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/sse2neon.h
    ${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/xxhash.h
    ${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/ymfm
    ${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/ymfm/src
    ${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/xxhash.c
    ${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/GLFW
    ${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/Vulkan-Headers
    ${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/Vulkan-Headers/include
)

set(ARES_SOURCES
    ares/component/processor/arm7tdmi/arm7tdmi.cpp
    ares/component/processor/armv6m/armv6m.cpp
    ares/component/processor/m68000/m68000.cpp
    ares/component/processor/mos6502/mos6502.cpp
    ares/component/processor/hg51b/hg51b.cpp
    ares/component/processor/sh2/sh2.cpp
    ares/component/processor/z80/z80.cpp
    ares/component/processor/spc700/spc700.cpp
    ares/component/processor/v30mz/v30mz.cpp
    ares/component/processor/sm83/sm83.cpp
    ares/component/arcade/dip-switches.cpp
    ares/component/rtc/upd4990a/upd4990a.cpp
    ares/component/eeprom/parallel-flash/parallel-flash.cpp
    ares/a26/a26.cpp
    ares/cv/cv.cpp
    ares/fc/fc.cpp
    ares/gb/gb.cpp
    ares/gba/gba.cpp
    ares/md/md.cpp
    ares/ms/ms.cpp
    ares/msx/msx.cpp
    ares/n64/n64.cpp
    ares/ng/ng.cpp
    ares/ngp/ngp.cpp
    ares/pce/pce.cpp
    ares/ps1/ps1.cpp
    ares/psp/psp.cpp
    ares/saturn/system/system.cpp
    ares/sfc/sfc.cpp
    ares/sg/sg.cpp
    ares/spec/spec.cpp
    ares/ws/ws.cpp
)

set(OTHER_SOURCES
    nall/nall/nall.cpp
    nall/nall/gdb/server.cpp
    mia/mia.cpp
    libco/libco.c
    thirdparty/volk/volk.c
    thirdparty/GLFW/glfw_stub.cpp
    android/app/src/main/cpp/PhobosRunner.cpp
    android/app/src/main/cpp/PhobosIntro.cpp
    ares/ares/android_globals.cpp
    ares/pce/vdp-performance/vdp.cpp
    thirdparty/libchdr/src/libchdr_bitstream.c
    thirdparty/libchdr/src/libchdr_cdrom.c
    thirdparty/libchdr/src/libchdr_chd.c
    thirdparty/libchdr/src/libchdr_flac.c
    thirdparty/libchdr/src/libchdr_huffman.c
    thirdparty/libchdr/src/libchdr_codec_cdfl.c
    thirdparty/libchdr/src/libchdr_codec_cdlz.c
    thirdparty/libchdr/src/libchdr_codec_cdzl.c
    thirdparty/libchdr/src/libchdr_codec_cdzs.c
    thirdparty/libchdr/src/libchdr_codec_flac.c
    thirdparty/libchdr/src/libchdr_codec_huff.c
    thirdparty/libchdr/src/libchdr_codec_lzma.c
    thirdparty/libchdr/src/libchdr_codec_zlib.c
    thirdparty/libchdr/src/libchdr_codec_zstd.c
    thirdparty/libchdr/deps/lzma-25.01/src/real/LzmaDec.c
    thirdparty/libchdr/deps/miniz-3.1.1/miniz.c
    thirdparty/libchdr/deps/zstd-1.5.7/zstddeclib.c
    ares/ares/debug/debug.cpp
    ares/ares/node/node.cpp
    ares/ares/memory/fixed-allocator.cpp
    ares/component/audio/ay38910/ay38910.cpp
    ares/component/audio/msm5205/msm5205.cpp
    ares/component/audio/sn76489/sn76489.cpp
    ares/component/audio/t6w28/t6w28.cpp
    ares/component/audio/ym2149/ym2149.cpp
    ares/component/audio/ym2413/ym2413.cpp
    ares/component/audio/ym2612/ym2612.cpp
    ares/component/eeprom/m24c/m24c.cpp
    ares/component/eeprom/m93lcx6/m93lcx6.cpp
    ares/component/flash/lh28f400/lh28f400.cpp
    ares/component/flash/mbm29f016a/mbm29f016a.cpp
    ares/component/flash/sst39sf0x0/sst39sf0x0.cpp
    ares/component/io/i8255/i8255.cpp
    ares/component/io/upd4701/upd4701.cpp
    ares/component/processor/gsu/gsu.cpp
    ares/component/processor/huc6280/huc6280.cpp
    ares/component/processor/i8080/i8080.cpp
    ares/component/processor/m68hc05/m68hc05.cpp
    ares/component/processor/sm5k/sm5k.cpp
    ares/component/processor/ssp1601/ssp1601.cpp
    ares/component/processor/tlcs900h/tlcs900h.cpp
    ares/component/processor/upd96050/upd96050.cpp
    ares/component/processor/wdc65816/wdc65816.cpp
    ares/component/rtc/s3511a/s3511a.cpp
    ares/component/scsi/cdrom/cdrom.cpp
    ares/component/scsi/ncr53cf96/ncr53cf96.cpp
    ares/component/scsi/scsi.cpp
    ares/component/video/tms9918/tms9918.cpp
    ares/component/video/v9938/v9938.cpp
    ares/pce/vdp-performance/vdp.cpp
    ares/n64/vulkan/vulkan.cpp
    thirdparty/sljit/sljit_src/sljitLir.c
    thirdparty/qon/qon.cpp
    thirdparty/sljitAllocator.cpp
    thirdparty/ymfm/src/ymfm_adpcm.cpp
    thirdparty/ymfm/src/ymfm_misc.cpp
    thirdparty/ymfm/src/ymfm_opl.cpp
    thirdparty/ymfm/src/ymfm_opm.cpp
    thirdparty/ymfm/src/ymfm_opn.cpp
    thirdparty/ymfm/src/ymfm_opq.cpp
    thirdparty/ymfm/src/ymfm_opz.cpp
    thirdparty/ymfm/src/ymfm_pcm.cpp
    thirdparty/ymfm/src/ymfm_ssg.cpp
    thirdparty/TZXFile/TZXAudioGenerator.cpp
    thirdparty/TZXFile/TZXBlock.cpp
    thirdparty/TZXFile/TZXBlockArchiveInfo.cpp
    thirdparty/TZXFile/TZXBlockCustomInfo.cpp
    thirdparty/TZXFile/TZXBlockGroupEnd.cpp
    thirdparty/TZXFile/TZXBlockGroupStart.cpp
    thirdparty/TZXFile/TZXBlockHardwareType.cpp
    thirdparty/TZXFile/TZXBlockKansasCityStandard.cpp
    thirdparty/TZXFile/TZXBlockLoopEnd.cpp
    thirdparty/TZXFile/TZXBlockLoopStart.cpp
    thirdparty/TZXFile/TZXBlockMessage.cpp
    thirdparty/TZXFile/TZXBlockPause.cpp
    thirdparty/TZXFile/TZXBlockPulseSequence.cpp
    thirdparty/TZXFile/TZXBlockPureData.cpp
    thirdparty/TZXFile/TZXBlockPureTone.cpp
    thirdparty/TZXFile/TZXBlockStandardSpeedData.cpp
    thirdparty/TZXFile/TZXBlockStopTheTape48K.cpp
    thirdparty/TZXFile/TZXBlockTextDescription.cpp
    thirdparty/TZXFile/TZXBlockTurboSpeedData.cpp
    thirdparty/TZXFile/TZXFile.cpp
    ares/n64/vulkan/parallel-rdp/parallel-rdp/command_ring.cpp
    ares/n64/vulkan/parallel-rdp/parallel-rdp/rdp_device.cpp
    ares/n64/vulkan/parallel-rdp/parallel-rdp/rdp_dump_write.cpp
    ares/n64/vulkan/parallel-rdp/parallel-rdp/rdp_renderer.cpp
    ares/n64/vulkan/parallel-rdp/parallel-rdp/video_interface.cpp
    ares/n64/vulkan/parallel-rdp/util/aligned_alloc.cpp
    ares/n64/vulkan/parallel-rdp/util/arena_allocator.cpp
    ares/n64/vulkan/parallel-rdp/util/environment.cpp
    ares/n64/vulkan/parallel-rdp/util/logging.cpp
    ares/n64/vulkan/parallel-rdp/util/thread_id.cpp
    ares/n64/vulkan/parallel-rdp/util/thread_name.cpp
    ares/n64/vulkan/parallel-rdp/util/timeline_trace_file.cpp
    ares/n64/vulkan/parallel-rdp/util/timer.cpp
    ares/n64/vulkan/parallel-rdp/vulkan/buffer.cpp
    ares/n64/vulkan/parallel-rdp/vulkan/buffer_pool.cpp
    ares/n64/vulkan/parallel-rdp/vulkan/command_buffer.cpp
    ares/n64/vulkan/parallel-rdp/vulkan/command_pool.cpp
    ares/n64/vulkan/parallel-rdp/vulkan/context.cpp
    ares/n64/vulkan/parallel-rdp/vulkan/cookie.cpp
    ares/n64/vulkan/parallel-rdp/vulkan/descriptor_set.cpp
    ares/n64/vulkan/parallel-rdp/vulkan/device.cpp
    ares/n64/vulkan/parallel-rdp/vulkan/event_manager.cpp
    ares/n64/vulkan/parallel-rdp/vulkan/fence.cpp
    ares/n64/vulkan/parallel-rdp/vulkan/fence_manager.cpp
    ares/n64/vulkan/parallel-rdp/vulkan/image.cpp
    ares/n64/vulkan/parallel-rdp/vulkan/indirect_layout.cpp
    ares/n64/vulkan/parallel-rdp/vulkan/memory_allocator.cpp
    ares/n64/vulkan/parallel-rdp/vulkan/pipeline_event.cpp
    ares/n64/vulkan/parallel-rdp/vulkan/query_pool.cpp
    ares/n64/vulkan/parallel-rdp/vulkan/render_pass.cpp
    ares/n64/vulkan/parallel-rdp/vulkan/sampler.cpp
    ares/n64/vulkan/parallel-rdp/vulkan/semaphore.cpp
    ares/n64/vulkan/parallel-rdp/vulkan/semaphore_manager.cpp
    ares/n64/vulkan/parallel-rdp/vulkan/shader.cpp
    ares/n64/vulkan/parallel-rdp/vulkan/wsi.cpp
    ares/n64/vulkan/parallel-rdp/vulkan/texture/texture_format.cpp
)

# The firmware ares bundles (mia/resource/resource.bml, data in mia/Firmware), shipped as upstream
# ships it: upstream writes these arrays with its sourcery tool, this at configure time.
set(MIA_RESOURCE_BML ${CMAKE_CURRENT_SOURCE_DIR}/mia/resource/resource.bml)
set(MIA_RESOURCE_CPP ${CMAKE_CURRENT_BINARY_DIR}/mia-resource.cpp)
file(STRINGS "${MIA_RESOURCE_BML}" MIA_RESOURCE_LINES)
set(MIA_RESOURCE_INPUTS "${MIA_RESOURCE_BML}")
set(MIA_RESOURCE_CODE "// Generated from mia/resource/resource.bml by CMakeLists.txt.\n#include <mia/resource/resource.hpp>\n\nnamespace mia::Resource {\n")
set(MIA_RESOURCE_NAMESPACE "")
foreach(line IN LISTS MIA_RESOURCE_LINES)
  if(line MATCHES "^  namespace name=([A-Za-z0-9]+)")
    if(MIA_RESOURCE_NAMESPACE)
      string(APPEND MIA_RESOURCE_CODE "}\n")
    endif()
    set(MIA_RESOURCE_NAMESPACE ${CMAKE_MATCH_1})
    string(APPEND MIA_RESOURCE_CODE "namespace ${MIA_RESOURCE_NAMESPACE} {\n")
  elseif(line MATCHES "binary name=([A-Za-z0-9]+) file=\"([^\"]+)\"")
    set(MIA_RESOURCE_NAME ${CMAKE_MATCH_1})
    get_filename_component(MIA_RESOURCE_FILE "${CMAKE_CURRENT_SOURCE_DIR}/mia/resource/${CMAKE_MATCH_2}" ABSOLUTE)
    list(APPEND MIA_RESOURCE_INPUTS "${MIA_RESOURCE_FILE}")
    file(READ "${MIA_RESOURCE_FILE}" MIA_RESOURCE_HEX HEX)
    string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," MIA_RESOURCE_BYTES "${MIA_RESOURCE_HEX}")
    string(APPEND MIA_RESOURCE_CODE
      "static const uint8_t ${MIA_RESOURCE_NAME}Data[] = {${MIA_RESOURCE_BYTES}};\n"
      "const Blob ${MIA_RESOURCE_NAME}{${MIA_RESOURCE_NAME}Data, sizeof ${MIA_RESOURCE_NAME}Data};\n")
  endif()
endforeach()
string(APPEND MIA_RESOURCE_CODE "}\n}\n")
file(CONFIGURE OUTPUT "${MIA_RESOURCE_CPP}" CONTENT "${MIA_RESOURCE_CODE}" @ONLY)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${MIA_RESOURCE_INPUTS})

add_library(phobos_core STATIC
    ${ARES_SOURCES}
    ${OTHER_SOURCES}
    ${MIA_RESOURCE_CPP}
)

set(ARES_ALL_SOURCES
    ${ARES_SOURCES}
    ares/ares/android_globals.cpp
    ares/ares/debug/debug.cpp
    ares/ares/node/node.cpp
    ares/ares/memory/fixed-allocator.cpp
    ares/component/audio/ay38910/ay38910.cpp
    ares/component/audio/msm5205/msm5205.cpp
    ares/component/audio/sn76489/sn76489.cpp
    ares/component/audio/t6w28/t6w28.cpp
    ares/component/audio/ym2149/ym2149.cpp
    ares/component/audio/ym2413/ym2413.cpp
    ares/component/audio/ym2612/ym2612.cpp
    ares/component/eeprom/m24c/m24c.cpp
    ares/component/eeprom/m93lcx6/m93lcx6.cpp
    ares/component/flash/lh28f400/lh28f400.cpp
    ares/component/flash/mbm29f016a/mbm29f016a.cpp
    ares/component/flash/sst39sf0x0/sst39sf0x0.cpp
    ares/component/io/i8255/i8255.cpp
    ares/component/io/upd4701/upd4701.cpp
    ares/component/processor/gsu/gsu.cpp
    ares/component/processor/huc6280/huc6280.cpp
    ares/component/processor/i8080/i8080.cpp
    ares/component/processor/m68hc05/m68hc05.cpp
    ares/component/processor/sm5k/sm5k.cpp
    ares/component/processor/ssp1601/ssp1601.cpp
    ares/component/processor/tlcs900h/tlcs900h.cpp
    ares/component/processor/upd96050/upd96050.cpp
    ares/component/processor/wdc65816/wdc65816.cpp
    ares/component/rtc/s3511a/s3511a.cpp
    ares/component/scsi/cdrom/cdrom.cpp
    ares/component/scsi/ncr53cf96/ncr53cf96.cpp
    ares/component/scsi/scsi.cpp
    ares/component/video/tms9918/tms9918.cpp
    ares/component/video/v9938/v9938.cpp
    ares/pce/vdp-performance/vdp.cpp
    ares/n64/vulkan/vulkan.cpp
    nall/nall/gdb/server.cpp
)

set_property(SOURCE ${ARES_ALL_SOURCES} PROPERTY COMPILE_OPTIONS "-include" "${CMAKE_CURRENT_SOURCE_DIR}/ares/ares/ares.hpp")

# ares's own build compiles its code in the dialect that code relies on, -fwrapv -fno-strict-aliasing with GCC and Clang
# alike (cmake/common/compiler_common.cmake and cmake/linux|macos|windows/compilerconfig.cmake, none of which this file
# includes); their -fno-char8_t is left out, as it only retypes u8"" literals, which this code and its headers have none
# of. ares reads vector lanes through cast pointers (the N64 RSP's r128::u16() and element()): without
# -fno-strict-aliasing GCC compiled the RSP's VMOV and VMULQ, as its recompiler calls them, to read stale values. The
# upstream systems' sources get it: every source under ares/ but ares/ares, which the PSP core shares, and ares/psp,
# Phobos's own.
set(ARES_DIALECT_SOURCES ${ARES_SOURCES} ${OTHER_SOURCES})
list(FILTER ARES_DIALECT_SOURCES INCLUDE REGEX "^ares/")
list(FILTER ARES_DIALECT_SOURCES EXCLUDE REGEX "^ares/(ares|psp)/")
list(REMOVE_DUPLICATES ARES_DIALECT_SOURCES)
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" OR CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  set(ARES_DIALECT_OPTIONS -fwrapv -fno-strict-aliasing)
endif()
set_property(SOURCE ${ARES_DIALECT_SOURCES} APPEND PROPERTY COMPILE_OPTIONS ${ARES_DIALECT_OPTIONS})

# FFmpeg's LGPL decoders for the PSP's music and movies (docs/psp-core.md, parts 26 and 27): built from the official
# release by thirdparty/ffmpeg/build.sh (once, then kept in its cache) and linked as the shared libraries libavcodec and
# libavutil, which each package carries beside Phobos, as the LGPL asks. -DPHOBOS_FFMPEG=OFF builds without them: the
# PSP then has no music or movies, as before.
option(PHOBOS_FFMPEG "Decode the PSP's music and movies with FFmpeg's LGPL decoders" ON)
set(FFMPEG_BUILD ${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/ffmpeg/build.sh)

if(ANDROID)
  add_library(phobos_android SHARED
      android/app/src/main/cpp/PhobosJNI.cpp
      android/app/src/main/cpp/PhobosHostAndroid.cpp
      android/app/src/main/cpp/PhobosVulkanPresenter.cpp
      android/app/src/main/cpp/PhobosIntroJNI.cpp
  )

  find_library(log-lib log)
  find_library(android-lib android)
  find_library(aaudio-lib aaudio)
  find_library(vulkan-lib vulkan)
  find_library(egl-lib EGL)
  find_library(gles-lib GLESv3)
  find_library(z-lib z)
  find_library(dl-lib dl)
  find_library(jnigraphics-lib jnigraphics)

  target_link_libraries(phobos_android PRIVATE phobos_core ${log-lib} ${android-lib} ${aaudio-lib} ${vulkan-lib} ${egl-lib} ${gles-lib} ${z-lib} ${dl-lib} ${jnigraphics-lib} adrenotools)

  # FFmpeg (above), for arm64-v8a with the NDK: libavcodec.so and libavutil.so, which the APK carries beside Phobos's
  # own library.
  if(PHOBOS_FFMPEG)
    set(FFMPEG_NDK ${CMAKE_ANDROID_NDK})
    if(NOT FFMPEG_NDK)
      set(FFMPEG_NDK ${ANDROID_NDK})
    endif()
    execute_process(
      COMMAND bash ${FFMPEG_BUILD} android ${FFMPEG_NDK} ${ANDROID_PLATFORM_LEVEL}
      OUTPUT_VARIABLE FFMPEG_OUTPUT
      RESULT_VARIABLE FFMPEG_RESULT
      OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(NOT FFMPEG_RESULT EQUAL 0)
      message(FATAL_ERROR "FFmpeg didn't build (above); -DPHOBOS_FFMPEG=OFF builds Phobos without it")
    endif()
    string(REGEX REPLACE ".*\n" "" FFMPEG_DIR "${FFMPEG_OUTPUT}")
    foreach(FFMPEG_LIBRARY avcodec avutil)
      add_library(${FFMPEG_LIBRARY} SHARED IMPORTED)
      set_target_properties(${FFMPEG_LIBRARY} PROPERTIES IMPORTED_LOCATION ${FFMPEG_DIR}/lib/lib${FFMPEG_LIBRARY}.so)
    endforeach()
    # Built again should the cache have gone since CMake ran (a no-op otherwise).
    add_custom_target(ffmpeg COMMAND bash ${FFMPEG_BUILD} android ${FFMPEG_NDK} ${ANDROID_PLATFORM_LEVEL} > /dev/null
      BYPRODUCTS ${FFMPEG_DIR}/lib/libavcodec.so ${FFMPEG_DIR}/lib/libavutil.so)
    add_dependencies(phobos_core ffmpeg)
    target_include_directories(phobos_core SYSTEM PRIVATE ${FFMPEG_DIR}/include)
    target_compile_definitions(phobos_core PRIVATE ARES_ENABLE_FFMPEG)
    target_link_libraries(phobos_android PRIVATE avcodec avutil)
  endif()

  # Objects are ThinLTO bitcode (-flto=thin above). Without LTO flags on the link
  # line lld still runs ThinLTO, but its backend defaults to -O2.
  target_link_options(phobos_android PRIVATE -flto=thin -O3)

  # Only the JNIEXPORT entry points need to be visible outside the library.
  # Hidden symbols let internal calls and global accesses skip the PLT and GOT.
  # Not global: libadrenotools' hook libraries export their entry points by default.
  target_compile_options(phobos_core PRIVATE -fvisibility=hidden -fvisibility-inlines-hidden)
  target_compile_options(phobos_android PRIVATE -fvisibility=hidden -fvisibility-inlines-hidden)
else()
  # Cores call __android_log_print without including <android/log.h>.
  target_compile_options(phobos_core PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/desktop/compat/android/log.h>")

  add_executable(phobos
      desktop/main.cpp
      desktop/PhobosHostDesktop.cpp
      desktop/Firmware.cpp
      desktop/Hotkeys.cpp
      desktop/Input.cpp
      desktop/Library.cpp
      desktop/PspDiscInfo.cpp
      desktop/ReducedMotion.cpp
      desktop/Settings.cpp
  )
  find_package(Threads REQUIRED)
  target_link_libraries(phobos PRIVATE phobos_core SDL3::SDL3-static Threads::Threads ${CMAKE_DL_LIBS})
  if(APPLE)
    # desktop/ReducedMotion.cpp calls the Objective-C runtime from C++.
    target_link_libraries(phobos PRIVATE objc)
  endif()
  # The boot ROMs and game databases the Android app ships as assets, beside the program; it
  # copies them into its data folder at start, as the app's extractAssets() does.
  add_custom_command(TARGET phobos POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/android/app/src/main/assets/Database $<TARGET_FILE_DIR:phobos>/Database
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/android/app/src/main/assets/System $<TARGET_FILE_DIR:phobos>/System)
  # tests/rsp-recompiler: the N64 RSP's recompiler against its interpreter, on phobos_core's own objects (the RSP as the
  # program has it), its own source in ares's dialect too. Built on demand (desktop.yml's Linux job builds and runs it).
  add_executable(rsp-recompiler EXCLUDE_FROM_ALL tests/rsp-recompiler/rsp-recompiler.cpp)
  target_link_libraries(rsp-recompiler PRIVATE phobos_core Threads::Threads ${CMAKE_DL_LIBS})
  set_property(SOURCE tests/rsp-recompiler/rsp-recompiler.cpp APPEND PROPERTY COMPILE_OPTIONS ${ARES_DIALECT_OPTIONS})
  # tests/intro: the intro's renderer, which the Android app and the program share (PhobosIntro.cpp), and the program's
  # reading of the system's motion settings (desktop/ReducedMotion.cpp), checked on the host with their own warnings as
  # errors (the program builds with -w) and the sanitizers, undefined behaviour failing it too. Built on demand
  # (desktop.yml's Linux job builds and runs it).
  add_executable(intro-tests EXCLUDE_FROM_ALL tests/intro/intro.cpp android/app/src/main/cpp/PhobosIntro.cpp
                 desktop/ReducedMotion.cpp)
  set_target_properties(intro-tests PROPERTIES
    COMPILE_OPTIONS "-Wall;-Wextra;-Werror"
    INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}/android/app/src/main/cpp;${CMAKE_CURRENT_SOURCE_DIR}/desktop")
  target_link_libraries(intro-tests PRIVATE ${CMAKE_DL_LIBS})
  if(APPLE)
    target_link_libraries(intro-tests PRIVATE objc)
  endif()
  if(NOT WIN32)
    target_compile_options(intro-tests PRIVATE -fsanitize=address,undefined -fno-sanitize-recover=undefined
                           -fno-omit-frame-pointer)
    target_link_options(intro-tests PRIVATE -fsanitize=address,undefined)
  endif()
  if(WIN32)
    # The icon is made from the PNG at configure time when Python is around; without it the
    # executable just has no icon.
    set(PHOBOS_ICON_RESOURCE "")
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_FOUND)
      execute_process(
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/desktop/windows/make-ico.py
                ${CMAKE_CURRENT_SOURCE_DIR}/ares/ares/resource/icon@2x.png ${CMAKE_CURRENT_BINARY_DIR}/phobos.ico
        RESULT_VARIABLE PHOBOS_ICON_RESULT)
      if(PHOBOS_ICON_RESULT EQUAL 0)
        set(PHOBOS_ICON_RESOURCE "1 ICON \"${CMAKE_CURRENT_BINARY_DIR}/phobos.ico\"")
      endif()
    endif()
    configure_file(desktop/windows/phobos.rc.in ${CMAKE_CURRENT_BINARY_DIR}/phobos.rc @ONLY)
    # Phobos.exe needs nothing beside it but FFmpeg's two DLLs (below): the C++ runtime and
    # winpthreads link in statically, and Vulkan is loaded at run time from the driver's vulkan-1.dll.
    target_sources(phobos PRIVATE desktop/PlatformWindows.cpp ${CMAKE_CURRENT_BINARY_DIR}/phobos.rc)
    target_link_options(phobos PRIVATE -static $<$<CONFIG:Release>:-s>)
    # nall's registry helpers use shlwapi; its gdb server, Winsock.
    target_link_libraries(phobos PRIVATE shlwapi ws2_32)
    set_target_properties(phobos PROPERTIES WIN32_EXECUTABLE ON OUTPUT_NAME Phobos)
  endif()

  # FFmpeg (above), for the desktop: the host's own build (Linux; Windows under MSYS2), each of the Mac's architectures
  # built and combined into universal libraries, or Windows's from Linux with MinGW-w64. The libraries are copied
  # beside the program, under the names it loads them by (libavcodec.so.63, libavcodec.63.dylib, avcodec-63.dll), and
  # it looks for them there (its run path is its own folder; Windows looks there first); the packages take them from
  # there (scripts/package-*.sh).
  if(PHOBOS_FFMPEG)
    set(FFMPEG_ENVIRONMENT "")
    if(APPLE)
      set(FFMPEG_TARGET macos ${CMAKE_OSX_ARCHITECTURES})
      if(NOT CMAKE_OSX_ARCHITECTURES)
        set(FFMPEG_TARGET macos ${CMAKE_SYSTEM_PROCESSOR})
      endif()
      if(CMAKE_OSX_DEPLOYMENT_TARGET)
        set(FFMPEG_ENVIRONMENT MACOSX_DEPLOYMENT_TARGET=${CMAKE_OSX_DEPLOYMENT_TARGET})
      endif()
    elseif(WIN32 AND CMAKE_CROSSCOMPILING)
      # MinGW-w64's tools by the C compiler's name: x86_64-w64-mingw32-gcc-posix's are x86_64-w64-mingw32-.
      get_filename_component(FFMPEG_COMPILER ${CMAKE_C_COMPILER} NAME)
      string(REGEX REPLACE "gcc(-posix|-win32)?(\\.exe)?$" "" FFMPEG_TOOLS ${FFMPEG_COMPILER})
      set(FFMPEG_TARGET windows ${FFMPEG_TOOLS})
    elseif(CMAKE_CROSSCOMPILING)
      message(FATAL_ERROR "thirdparty/ffmpeg/build.sh can't build FFmpeg for this target; -DPHOBOS_FFMPEG=OFF builds Phobos without it")
    else()
      set(FFMPEG_TARGET host)
    endif()
    set(FFMPEG_COMMAND ${CMAKE_COMMAND} -E env ${FFMPEG_ENVIRONMENT} bash ${FFMPEG_BUILD} ${FFMPEG_TARGET})
    execute_process(
      COMMAND ${FFMPEG_COMMAND}
      OUTPUT_VARIABLE FFMPEG_OUTPUT
      RESULT_VARIABLE FFMPEG_RESULT
      OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(NOT FFMPEG_RESULT EQUAL 0)
      message(FATAL_ERROR "FFmpeg didn't build (above); -DPHOBOS_FFMPEG=OFF builds Phobos without it")
    endif()
    string(REGEX REPLACE ".*\n" "" FFMPEG_DIR "${FFMPEG_OUTPUT}")
    # Each library: the file the program links (the shared library, or Windows's import library) and the one it loads.
    set(FFMPEG_FILES "")
    foreach(FFMPEG_LIBRARY avcodec avutil)
      if(WIN32)
        set(FFMPEG_LINKED ${FFMPEG_DIR}/lib/lib${FFMPEG_LIBRARY}.dll.a)
        file(GLOB FFMPEG_LOADED ${FFMPEG_DIR}/bin/${FFMPEG_LIBRARY}-*.dll)
      elseif(APPLE)
        set(FFMPEG_LINKED ${FFMPEG_DIR}/lib/lib${FFMPEG_LIBRARY}.dylib)
        file(GLOB FFMPEG_LOADED ${FFMPEG_DIR}/lib/lib${FFMPEG_LIBRARY}.*.dylib)
        list(FILTER FFMPEG_LOADED INCLUDE REGEX "/lib${FFMPEG_LIBRARY}\\.[0-9]+\\.dylib$")
      else()
        set(FFMPEG_LINKED ${FFMPEG_DIR}/lib/lib${FFMPEG_LIBRARY}.so)
        file(GLOB FFMPEG_LOADED ${FFMPEG_DIR}/lib/lib${FFMPEG_LIBRARY}.so.*)
        list(FILTER FFMPEG_LOADED INCLUDE REGEX "/lib${FFMPEG_LIBRARY}\\.so\\.[0-9]+$")
      endif()
      list(LENGTH FFMPEG_LOADED FFMPEG_COUNT)
      if(NOT FFMPEG_COUNT EQUAL 1)
        message(FATAL_ERROR "FFmpeg: ${FFMPEG_DIR} doesn't hold one lib${FFMPEG_LIBRARY} to load (${FFMPEG_LOADED})")
      endif()
      add_library(${FFMPEG_LIBRARY} SHARED IMPORTED)
      if(WIN32)
        set_target_properties(${FFMPEG_LIBRARY} PROPERTIES IMPORTED_IMPLIB ${FFMPEG_LINKED} IMPORTED_LOCATION ${FFMPEG_LOADED})
      else()
        set_target_properties(${FFMPEG_LIBRARY} PROPERTIES IMPORTED_LOCATION ${FFMPEG_LINKED})
      endif()
      # (copied from the file the name leads to: on Linux and macOS it's a link to the library's full version)
      get_filename_component(FFMPEG_NAME ${FFMPEG_LOADED} NAME)
      get_filename_component(FFMPEG_REAL ${FFMPEG_LOADED} REALPATH)
      add_custom_command(TARGET phobos POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy ${FFMPEG_REAL} $<TARGET_FILE_DIR:phobos>/${FFMPEG_NAME})
      list(APPEND FFMPEG_FILES ${FFMPEG_LINKED} ${FFMPEG_LOADED})
    endforeach()
    # Built again should the cache have gone since CMake ran (a no-op otherwise).
    add_custom_target(ffmpeg COMMAND ${FFMPEG_COMMAND} BYPRODUCTS ${FFMPEG_FILES} VERBATIM)
    add_dependencies(phobos_core ffmpeg)
    target_include_directories(phobos_core SYSTEM PRIVATE ${FFMPEG_DIR}/include)
    target_compile_definitions(phobos_core PRIVATE ARES_ENABLE_FFMPEG)
    target_link_libraries(phobos PRIVATE avcodec avutil)
    if(APPLE)
      set_target_properties(phobos PROPERTIES BUILD_WITH_INSTALL_RPATH ON INSTALL_RPATH "@executable_path")
    elseif(NOT WIN32)
      set_target_properties(phobos PROPERTIES BUILD_WITH_INSTALL_RPATH ON INSTALL_RPATH "$ORIGIN")
    endif()
  endif()

  # The desktop's host tests (tests/desktop: the hotkeys' rules, and settings.ini reading their keys back;
  # tests/gb-boot-rom: the Game Boy Color's boot ROM as the core loads and maps it; tests/s3511a-rtc: the
  # GBA's S-3511A real-time clock and the WonderSwan's copy of its algorithm; tests/sgb-scheduler: the
  # cores' schedulers, the Game Boy's its own, and the Super Game Boy; tests/ps1-recompiler: the PS1's R3000A
  # recompiler against its interpreter; tests/ps1-gpu: the PS1 GPU's golden parity and Tier 1 checks;
  # tests/video-screen: the shared screen's interframe blending; tests/cdrom: the VFS CD-ROM's CUE preload
  # wait/cancellation and on-demand CHD sector decoding, overlays, data() materialization and DVD rejection;
  # tests/ps1-runahead: the PS1 state snapshot -> look-ahead -> restore continuation parity and timing;
  # tests/ps1-controller: the PS1 DualShock sensitivity/deadzone mapping and digital-mode stick D-pad;
  # tests/host-vk-presenter: the Android host Vulkan blit presenter's pure policy header;
  # tests/n64-gpu-busy: the N64 parallel-rdp deferred-SyncFull RDRAM hazard ring;
  # tests/n64-tmem-update: the N64 parallel-rdp tmem_update GPU differential),
  # built only when asked for with -DPHOBOS_DESKTOP_TESTS=ON; then `cmake --build <folder> --target
  # phobos-desktop-tests gb-boot-rom s3511a-rtc scheduler-threads sgb-cores ps1-recompiler ps1-gpu ps1-runahead
  # ps1-controller video-screen vfs-cdrom host-vk-presenter n64-gpu-busy n64-tmem-update phobos` (on Windows, phobos's build copies FFmpeg's DLLs, which sgb-cores needs) and
  # `ctest --test-dir <folder>`.
  option(PHOBOS_DESKTOP_TESTS
    "Build the desktop's host tests (tests/desktop, tests/gb-boot-rom, tests/s3511a-rtc, tests/sgb-scheduler, tests/ps1-recompiler, tests/ps1-gpu, tests/ps1-runahead, tests/ps1-controller, tests/video-screen, tests/cdrom, tests/host-vk-presenter, tests/n64-gpu-busy, tests/n64-tmem-update)" OFF)
  if(PHOBOS_DESKTOP_TESTS)
    enable_testing()
    add_executable(phobos-desktop-tests tests/desktop/hotkeys.cpp desktop/Hotkeys.cpp desktop/Input.cpp
      desktop/Settings.cpp)
    # Their own warnings, as errors, and their own include paths (the program builds with -w, and with the core's
    # paths), with SDL's headers as the system's, and SDL itself for what desktop/Input.cpp calls.
    set_target_properties(phobos-desktop-tests PROPERTIES
      COMPILE_OPTIONS "-Wall;-Wextra;-Werror"
      INCLUDE_DIRECTORIES ${CMAKE_CURRENT_SOURCE_DIR})
    target_include_directories(phobos-desktop-tests SYSTEM PRIVATE
      $<TARGET_PROPERTY:SDL3::Headers,INTERFACE_INCLUDE_DIRECTORIES>)
    target_link_libraries(phobos-desktop-tests PRIVATE SDL3::SDL3-static)
    if(NOT WIN32)
      target_compile_options(phobos-desktop-tests PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
      target_link_options(phobos-desktop-tests PRIVATE -fsanitize=address,undefined)
    endif()
    add_test(NAME desktop-hotkeys COMMAND phobos-desktop-tests)
    # On phobos_core's own objects (the cores as the program links them), their own sources in ares's dialect too:
    # gb-boot-rom given the boot ROMs the app ships; sgb-owner-files skipped unless given the owner's files (cores.cpp).
    add_executable(gb-boot-rom tests/gb-boot-rom/gb-boot-rom.cpp)
    add_executable(scheduler-threads tests/sgb-scheduler/threads.cpp)
    add_executable(sgb-cores tests/sgb-scheduler/cores.cpp)
    # tests/s3511a-rtc: the GBA's S-3511A real-time clock -- its month-boundary arithmetic, its
    # 12-hour midnight-only calendar advance, load()'s self-healing of corrupted saves (the RP6's
    # Pokemon Unbound time.rtc counted to October 81, 2026) and its bounded catch-up loop -- and the
    # WonderSwan core's copy of the same algorithm, against independent Gregorian calendar math.
    # s3511a.cpp is compiled into the test itself, with the sanitizers, so AddressSanitizer
    # instruments the code under test; phobos_core supplies the rest (nall, libco, the node globals)
    # and the WonderSwan core. The s3511a.cpp copy also picks up the -include and the ares dialect
    # flags set for the file above.
    add_executable(s3511a-rtc tests/s3511a-rtc/s3511a-rtc.cpp ares/component/rtc/s3511a/s3511a.cpp)
    # tests/ps1-recompiler: the PS1's R3000A recompiler against its interpreter, on phobos_core's own objects
    add_executable(ps1-recompiler tests/ps1-recompiler/ps1-recompiler.cpp)
    # tests/ps1-gpu: the PS1 GPU's golden parity harness, differential rasterizer and scanout checks
    add_executable(ps1-gpu tests/ps1-gpu/ps1-gpu.cpp)
    # tests/ps1-runahead: PS1 snapshot -> look-ahead frames -> restore parity (JIT/interpreter) and timing
    add_executable(ps1-runahead tests/ps1-runahead/ps1-runahead.cpp)
    # tests/ps1-controller: PS1 DualShock sensitivity/deadzone mapping and digital-mode stick D-pad
    add_executable(ps1-controller tests/ps1-controller/ps1-controller.cpp)
    # tests/video-screen: the shared screen's interframe blending (true two-frame averaging,
    # exact pixel assertions, history invalidation).
    add_executable(video-screen tests/video-screen/video-screen.cpp)
    # tests/cdrom: the VFS CD-ROM's CUE background-load wait/cancellation paths and on-demand CHD decoding
    # (generated uncompressed CHD fixture: multi-track byteswap/MODE1/ECC/gaps, overlays, materialization).
    add_executable(vfs-cdrom tests/cdrom/cdrom.cpp)
    # tests/host-vk-presenter: the Android host Vulkan blit presenter's pure policy header
    # (PhobosVulkanPresenterPolicy.hpp): properties, display-timing helpers, suboptimal policy,
    # swapchain image count, staging size and shrink heuristic.
    add_executable(host-vk-presenter tests/host-vk-presenter/host-vk-presenter.cpp)
    set_target_properties(host-vk-presenter PROPERTIES
      COMPILE_OPTIONS "-Wall;-Wextra;-Werror"
      INCLUDE_DIRECTORIES ${CMAKE_CURRENT_SOURCE_DIR}/android/app/src/main/cpp)
    # tests/save-import: the bounded save-file import policy (SaveImportPolicy.hpp):
    # declared-size-bounded writes, resize only for zero-size nodes, truncation.
    add_executable(save-import tests/save-import/save-import.cpp)
    set_target_properties(save-import PROPERTIES
      COMPILE_OPTIONS "-Wall;-Wextra;-Werror"
      INCLUDE_DIRECTORIES ${CMAKE_CURRENT_SOURCE_DIR}/android/app/src/main/cpp)
    # tests/n64-pak-policy: the N64 Player 1 controller pak "Auto" policy
    # (N64PakPolicy.hpp): the 16-row capability truth table under Auto, explicit
    # overrides and their aliases, unrecognized strings, and the Controller Pak
    # note-table scan.
    add_executable(n64-pak-policy tests/n64-pak-policy/n64-pak-policy.cpp)
    set_target_properties(n64-pak-policy PROPERTIES
      COMPILE_OPTIONS "-Wall;-Wextra;-Werror"
      INCLUDE_DIRECTORIES ${CMAKE_CURRENT_SOURCE_DIR}/android/app/src/main/cpp)
    # tests/n64-gpu-busy: the N64 parallel-rdp deferred-SyncFull RDRAM hazard
    # ring (phobos_gpu_busy.hpp): 16-byte line boundaries, wrap-around, and
    # generation sealing/retirement.
    add_executable(n64-gpu-busy tests/n64-gpu-busy/n64-gpu-busy.cpp)
    set_target_properties(n64-gpu-busy PROPERTIES
      COMPILE_OPTIONS "-Wall;-Wextra;-Werror"
      INCLUDE_DIRECTORIES ${CMAKE_CURRENT_SOURCE_DIR}/ares/n64/vulkan/parallel-rdp/parallel-rdp)
    # tests/n64-rsp-overclock: RSP-only overclock factor normalization and
    # peripheral-clock scaling, including clamping and extreme inputs.
    add_executable(n64-rsp-overclock tests/n64-rsp-overclock/n64-rsp-overclock.cpp)
    set_target_properties(n64-rsp-overclock PROPERTIES
      COMPILE_OPTIONS "-Wall;-Wextra;-Werror"
      INCLUDE_DIRECTORIES ${CMAKE_CURRENT_SOURCE_DIR}/ares/n64/rsp)
    # tests/n64-scissor-clamp: Clamp RDP Scissor to VI policy (rdp/scissor_clamp.hpp):
    # the VI-derived Yhi cap per NTSC/PAL progressive/interlace/hi-res mode, the
    # gating rules, and the SET_SCISSOR word clamping.
    add_executable(n64-scissor-clamp tests/n64-scissor-clamp/n64-scissor-clamp.cpp)
    set_target_properties(n64-scissor-clamp PROPERTIES
      COMPILE_OPTIONS "-Wall;-Wextra;-Werror"
      INCLUDE_DIRECTORIES ${CMAKE_CURRENT_SOURCE_DIR}/ares/n64/rdp)
    # tests/n64-vi-coincidence: VI coincidence IRQ policy (vi/coincidence.hpp):
    # progressive NTSC/PAL firing, interlaced even/odd coincidences across
    # both fields, and the simulated libdragon vi_wait_vblank() state machine.
    add_executable(n64-vi-coincidence tests/n64-vi-coincidence/n64-vi-coincidence.cpp)
    set_target_properties(n64-vi-coincidence PROPERTIES
      COMPILE_OPTIONS "-Wall;-Wextra;-Werror"
      INCLUDE_DIRECTORIES ${CMAKE_CURRENT_SOURCE_DIR}/ares/n64/vi)
    # tests/nall-serializer: nall::serializer bounds-checked reads (owned and borrowed
    # readers): exact-boundary, straddling and past-end truncation, capacity parity.
    add_executable(nall-serializer tests/nall-serializer/nall-serializer.cpp)
    set_target_properties(nall-serializer PROPERTIES
      COMPILE_OPTIONS "-Wall;-Wextra;-Werror;-Wno-parentheses;-Wno-unused-parameter;-Wno-unused-variable"
      INCLUDE_DIRECTORIES ${CMAKE_CURRENT_SOURCE_DIR}/nall)
    # tests/n64-tmem-update: the N64 parallel-rdp tmem_update GPU differential
    # (native vs upstream slangmosh on GPU + independent CPU reference, standalone Vulkan via volk; no phobos_core).
    add_executable(n64-tmem-update tests/n64-tmem-update/n64-tmem-update.cpp thirdparty/volk/volk.c)
    set_source_files_properties(tests/n64-tmem-update/n64-tmem-update.cpp
      PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra;-Werror")
    target_include_directories(n64-tmem-update PRIVATE
      ${CMAKE_CURRENT_SOURCE_DIR}/ares/n64/vulkan/parallel-rdp/parallel-rdp
      ${CMAKE_CURRENT_SOURCE_DIR}/ares/n64/vulkan/parallel-rdp/vulkan-headers/include
      ${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/volk)
    target_link_libraries(n64-tmem-update PRIVATE ${CMAKE_DL_LIBS})
    foreach(core_test gb-boot-rom s3511a-rtc scheduler-threads sgb-cores ps1-recompiler ps1-gpu ps1-runahead ps1-controller video-screen vfs-cdrom)
      target_link_libraries(${core_test} PRIVATE phobos_core Threads::Threads ${CMAKE_DL_LIBS})
      # nall needs shlwapi and Winsock on Windows, as the program does, and CoreFoundation on macOS, as tests/ngcd does
      # (the program and phobos-desktop-tests get Apple's frameworks through SDL)
      if(WIN32)
        target_link_libraries(${core_test} PRIVATE shlwapi ws2_32)
      elseif(APPLE)
        target_link_libraries(${core_test} PRIVATE "-framework CoreFoundation")
      endif()
    endforeach()
    # The sanitizers, as tests/intro and phobos-desktop-tests have them: the code under test is
    # compiled into this target, so AddressSanitizer and undefined-behavior sanitizer instrument it
    # themselves (failing-before: the old month-index bug reads past the days-in-month array for
    # October..December; passing-after: 0 errors).
    if(NOT WIN32)
      target_compile_options(s3511a-rtc PRIVATE -fsanitize=address,undefined -fno-sanitize-recover=undefined
                             -fno-omit-frame-pointer)
      target_link_options(s3511a-rtc PRIVATE -fsanitize=address,undefined)
      target_compile_options(vfs-cdrom PRIVATE -fsanitize=address,undefined -fno-sanitize-recover=undefined
                             -fno-omit-frame-pointer)
      target_link_options(vfs-cdrom PRIVATE -fsanitize=address,undefined)
      target_compile_options(host-vk-presenter PRIVATE -fsanitize=address,undefined -fno-sanitize-recover=undefined
                             -fno-omit-frame-pointer)
      target_link_options(host-vk-presenter PRIVATE -fsanitize=address,undefined)
      target_compile_options(save-import PRIVATE -fsanitize=address,undefined -fno-sanitize-recover=undefined
                             -fno-omit-frame-pointer)
      target_link_options(save-import PRIVATE -fsanitize=address,undefined)
      target_compile_options(n64-pak-policy PRIVATE -fsanitize=address,undefined -fno-sanitize-recover=undefined
                             -fno-omit-frame-pointer)
      target_link_options(n64-pak-policy PRIVATE -fsanitize=address,undefined)
      target_compile_options(n64-gpu-busy PRIVATE -fsanitize=address,undefined -fno-sanitize-recover=undefined
                             -fno-omit-frame-pointer)
      target_link_options(n64-gpu-busy PRIVATE -fsanitize=address,undefined)
      target_compile_options(n64-rsp-overclock PRIVATE -fsanitize=address,undefined -fno-sanitize-recover=undefined
                             -fno-omit-frame-pointer)
      target_link_options(n64-rsp-overclock PRIVATE -fsanitize=address,undefined)
      target_compile_options(n64-scissor-clamp PRIVATE -fsanitize=address,undefined -fno-sanitize-recover=undefined
                             -fno-omit-frame-pointer)
      target_link_options(n64-scissor-clamp PRIVATE -fsanitize=address,undefined)
      target_compile_options(n64-vi-coincidence PRIVATE -fsanitize=address,undefined -fno-sanitize-recover=undefined
                             -fno-omit-frame-pointer)
      target_link_options(n64-vi-coincidence PRIVATE -fsanitize=address,undefined)
      target_compile_options(nall-serializer PRIVATE -fsanitize=address,undefined -fno-sanitize-recover=undefined
                             -fno-omit-frame-pointer)
      target_link_options(nall-serializer PRIVATE -fsanitize=address,undefined)
    endif()
    # sgb-cores loads a Game Boy game through mia, as the runner does, and mia's objects reach the PSP core's, which
    # decode with FFmpeg's two libraries: linked as the program links them (on Windows it finds their DLLs where the
    # program's build copies them, the folder they share)
    if(PHOBOS_FFMPEG)
      target_link_libraries(sgb-cores PRIVATE avcodec avutil)
    endif()
    set_property(SOURCE tests/gb-boot-rom/gb-boot-rom.cpp tests/s3511a-rtc/s3511a-rtc.cpp
                     tests/sgb-scheduler/threads.cpp tests/sgb-scheduler/cores.cpp
                     tests/ps1-recompiler/ps1-recompiler.cpp tests/ps1-gpu/ps1-gpu.cpp
                     tests/ps1-runahead/ps1-runahead.cpp
                     tests/ps1-controller/ps1-controller.cpp
                     tests/video-screen/video-screen.cpp tests/cdrom/cdrom.cpp
      APPEND PROPERTY COMPILE_OPTIONS ${ARES_DIALECT_OPTIONS})
    set(GB_BOOT_ROMS "${CMAKE_CURRENT_SOURCE_DIR}/android/app/src/main/assets/System/Game Boy Color")
    add_test(NAME gb-boot-rom COMMAND gb-boot-rom "${GB_BOOT_ROMS}/boot.cgb-0.rom" "${GB_BOOT_ROMS}/boot.cgb-1.rom")
    add_test(NAME s3511a-rtc COMMAND s3511a-rtc)
    add_test(NAME scheduler-threads COMMAND scheduler-threads)
    add_test(NAME ps1-recompiler COMMAND ps1-recompiler)
    add_test(NAME gb-save-state COMMAND sgb-cores gb-save-state
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/sgb-scheduler/gb-state-v144.bst")
    add_test(NAME sgb-smoke COMMAND sgb-cores sgb-smoke)
    add_test(NAME ps1-gpu COMMAND ps1-gpu)
    add_test(NAME ps1-runahead COMMAND ps1-runahead)
    add_test(NAME ps1-controller COMMAND ps1-controller)
    add_test(NAME sgb-owner-files
      COMMAND sgb-cores sgb-owner-files "${CMAKE_CURRENT_SOURCE_DIR}/ares/System/Super Famicom")
    add_test(NAME video-screen COMMAND video-screen)
    add_test(NAME vfs-cdrom COMMAND vfs-cdrom)
    add_test(NAME host-vk-presenter COMMAND host-vk-presenter)
    add_test(NAME save-import COMMAND save-import)
    add_test(NAME n64-pak-policy COMMAND n64-pak-policy)
    add_test(NAME n64-gpu-busy COMMAND n64-gpu-busy)
    add_test(NAME n64-rsp-overclock COMMAND n64-rsp-overclock)
    add_test(NAME n64-scissor-clamp COMMAND n64-scissor-clamp)
    add_test(NAME n64-vi-coincidence COMMAND n64-vi-coincidence)
    add_test(NAME nall-serializer COMMAND nall-serializer)
    add_test(NAME n64-tmem-update COMMAND n64-tmem-update)
    set_tests_properties(gb-boot-rom s3511a-rtc scheduler-threads gb-save-state sgb-smoke sgb-owner-files
      ps1-recompiler ps1-gpu ps1-runahead ps1-controller video-screen vfs-cdrom host-vk-presenter save-import n64-pak-policy n64-gpu-busy n64-rsp-overclock n64-scissor-clamp n64-vi-coincidence nall-serializer n64-tmem-update
      PROPERTIES TIMEOUT 120)
    set_tests_properties(sgb-owner-files PROPERTIES SKIP_RETURN_CODE 77)
  endif()
endif()
