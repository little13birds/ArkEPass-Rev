cmake_minimum_required(VERSION 3.10)

option(EMULATOR_HOST_TESTS_ONLY
  "Build cores and host tests without the epass DRM app target" OFF)
enable_language(ASM)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  # Standalone host build for this app; the repository build enables CXX at
  # the top level (see applications/emulator/README.md and DELIVERY.md).
  project(emulator C CXX)
  set(CMAKE_POSITION_INDEPENDENT_CODE ON)
  add_subdirectory(../common/epass_storage epass_storage)
  include(CTest)
  if(NOT EMULATOR_HOST_TESTS_ONLY)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(LIBDRM REQUIRED libdrm)
    add_subdirectory(../common/epass_game epass_game)
  endif()
endif()

if(NOT DEFINED EMULATOR_BUILD_TESTS)
  if(DEFINED BUILD_TESTING)
    set(EMULATOR_BUILD_TESTS ${BUILD_TESTING})
  else()
    set(EMULATOR_BUILD_TESTS OFF)
  endif()
endif()

set(EMULATOR_VENDOR_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
set(EMULATOR_GAMBATTE_DIR ${EMULATOR_VENDOR_DIR}/gambatte-libretro)
set(EMULATOR_QUICKNES_DIR ${EMULATOR_VENDOR_DIR}/QuickNES_Core)
set(EMULATOR_GPSP_DIR ${EMULATOR_VENDOR_DIR}/gpsp)
# gpSP dynarec only builds for the ARM target. Host x86 tests still exercise the
# GBA descriptor/UI/pad, but do not load the ARM-only core.
if(CMAKE_CXX_COMPILER MATCHES "arm-")
  set(EMULATOR_HAVE_GPSP ON)
else()
  set(EMULATOR_HAVE_GPSP OFF)
endif()
set(EMULATOR_CORE_TARGETS gambatte_libretro quicknes_libretro)

# ---------------------------------------------------------------------------
# P0 core: Gambatte (libretro), pinned upstream snapshot in third_party/.
# Built as a shared module with only retro_* exported; no edits to upstream
# sources. VIDEO_RGB565 avoids per-frame format conversion in our front-end.
# ---------------------------------------------------------------------------
set(GAMBATTE_ROOT ${EMULATOR_GAMBATTE_DIR}/libgambatte)
set(GAMBATTE_CORE_DIR ${GAMBATTE_ROOT}/src)
set(GAMBATTE_SOURCES
  libretro/libretro.cpp
  src/bootloader.cpp
  src/cpu.cpp
  src/gambatte.cpp
  src/initstate.cpp
  src/interrupter.cpp
  src/interruptrequester.cpp
  src/gambatte-memory.cpp
  src/sound.cpp
  src/statesaver.cpp
  src/tima.cpp
  src/video.cpp
  src/video_libretro.cpp
  src/mem/cartridge.cpp
  src/mem/cartridge_libretro.cpp
  src/mem/huc3.cpp
  src/mem/memptrs.cpp
  src/mem/rtc.cpp
  src/sound/channel1.cpp
  src/sound/channel2.cpp
  src/sound/channel3.cpp
  src/sound/channel4.cpp
  src/sound/duty_unit.cpp
  src/sound/envelope_unit.cpp
  src/sound/length_counter.cpp
  src/video/ly_counter.cpp
  src/video/lyc_irq.cpp
  src/video/next_m0_time.cpp
  src/video/ppu.cpp
  src/video/sprite_mapper.cpp
)
set(GAMBATTE_C_SOURCES
  libretro/gambatte_log.c
  libretro/blipper.c
  libretro/cc_resampler.c
  libretro-common/compat/compat_posix_string.c
  libretro-common/compat/compat_snprintf.c
  libretro-common/compat/compat_strcasestr.c
  libretro-common/compat/compat_strl.c
  libretro-common/compat/fopen_utf8.c
  libretro-common/encodings/encoding_utf.c
  libretro-common/file/file_path.c
  libretro-common/file/file_path_io.c
  libretro-common/streams/file_stream.c
  libretro-common/streams/file_stream_transforms.c
  libretro-common/string/stdstring.c
  libretro-common/time/rtime.c
  libretro-common/vfs/vfs_implementation.c
)
list(TRANSFORM GAMBATTE_SOURCES PREPEND ${GAMBATTE_ROOT}/)
list(TRANSFORM GAMBATTE_C_SOURCES PREPEND ${GAMBATTE_ROOT}/)

add_library(gambatte_libretro SHARED ${GAMBATTE_SOURCES} ${GAMBATTE_C_SOURCES})
set_target_properties(gambatte_libretro PROPERTIES
  PREFIX "" OUTPUT_NAME "gambatte_libretro"
  CXX_STANDARD 98 CXX_STANDARD_REQUIRED YES CXX_EXTENSIONS NO
  C_STANDARD 99 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
target_include_directories(gambatte_libretro PRIVATE
  ${GAMBATTE_CORE_DIR}
  ${GAMBATTE_ROOT}/include
  ${EMULATOR_GAMBATTE_DIR}/common
  ${GAMBATTE_ROOT}/libretro
  ${GAMBATTE_ROOT}/libretro-common/include)
target_compile_definitions(gambatte_libretro PRIVATE
  __LIBRETRO__ HAVE_STDINT_H HAVE_INTTYPES_H CC_RESAMPLER_NO_HIGHPASS
  VIDEO_RGB565 HAVE_NO_LANGEXTRA GIT_VERSION="epass-pinned")
target_compile_options(gambatte_libretro PRIVATE
  -fno-exceptions -fno-rtti -w
  $<$<CXX_COMPILER_ID:GNU>:-fno-gnu-unique>
  $<$<CONFIG:Release>:-O2>)
target_link_libraries(gambatte_libretro PRIVATE m)
target_link_options(gambatte_libretro PRIVATE
  -Wl,--version-script=${GAMBATTE_ROOT}/libretro/link.T)

# ---------------------------------------------------------------------------
# P1 core: QuickNES (libretro), pinned upstream snapshot in third_party/.
# ARMv5TE friendly flags mirror the upstream "miyoo" platform Makefile target.
# ---------------------------------------------------------------------------
set(QUICKNES_SOURCES
  libretro/libretro.cpp
  nes_emu/abstract_file.cpp
  nes_emu/apu_state.cpp
  nes_emu/Blip_Buffer.cpp
  nes_emu/Effects_Buffer.cpp
  nes_emu/Multi_Buffer.cpp
  nes_emu/Nes_Apu.cpp
  nes_emu/Nes_Buffer.cpp
  nes_emu/Nes_Cart.cpp
  nes_emu/Nes_Core.cpp
  nes_emu/Nes_Cpu.cpp
  nes_emu/nes_data.cpp
  nes_emu/Nes_Effects_Buffer.cpp
  nes_emu/Nes_Emu.cpp
  nes_emu/Nes_File.cpp
  nes_emu/Nes_Fme7_Apu.cpp
  nes_emu/Nes_Mapper.cpp
  nes_emu/Nes_Vrc7.cpp
  nes_emu/emu2413.cpp
  nes_emu/emu2413_state.cpp
  nes_emu/Nes_Namco_Apu.cpp
  nes_emu/Nes_Oscs.cpp
  nes_emu/Nes_Ppu.cpp
  nes_emu/Nes_Ppu_Impl.cpp
  nes_emu/Nes_Ppu_Rendering.cpp
  nes_emu/Nes_State.cpp
  nes_emu/nes_util.cpp
  nes_emu/Nes_Vrc6_Apu.cpp
  nes_emu/Data_Reader.cpp
  nes_emu/nes_ntsc.cpp
)
list(TRANSFORM QUICKNES_SOURCES PREPEND ${EMULATOR_QUICKNES_DIR}/)

add_library(quicknes_libretro SHARED ${QUICKNES_SOURCES})
set_target_properties(quicknes_libretro PROPERTIES
  PREFIX "" OUTPUT_NAME "quicknes_libretro"
  CXX_STANDARD 11 CXX_STANDARD_REQUIRED YES CXX_EXTENSIONS YES)
target_include_directories(quicknes_libretro PRIVATE
  ${EMULATOR_QUICKNES_DIR}
  ${EMULATOR_QUICKNES_DIR}/nes_emu
  ${EMULATOR_QUICKNES_DIR}/libretro
  ${EMULATOR_QUICKNES_DIR}/libretro/libretro-common/include)
target_compile_definitions(quicknes_libretro PRIVATE
  __LIBRETRO__ NO_UNALIGNED_ACCESS HAVE_NO_LANGEXTRA GIT_VERSION="epass-pinned")
target_compile_options(quicknes_libretro PRIVATE
  -fno-exceptions -fno-rtti -fomit-frame-pointer -ffast-math -w
  $<$<CONFIG:Release>:-O3>)
target_link_libraries(quicknes_libretro PRIVATE m)
target_link_options(quicknes_libretro PRIVATE
  -Wl,--version-script=${EMULATOR_QUICKNES_DIR}/link.T)

# ---------------------------------------------------------------------------
# P2 candidate: gpSP (libretro), ARMv5TE dynarec + bundled open GBA BIOS.
# This is prepared behind the real-device performance gate; see p2 docs.
# ---------------------------------------------------------------------------
if(EMULATOR_HAVE_GPSP)
set(GPSP_SOURCES
  main.c gba_memory.c savestate.c input.c sound.c cheats.c memmap.c serial.c
  gbp.c rfu.c serial_proto.c gba_cc_lut.c bios_data.S
  libretro/libretro.c
  cpu_threaded.c
  arm/arm_stub.S
  libretro/libretro-common/compat/compat_posix_string.c
  libretro/libretro-common/compat/compat_strl.c
  libretro/libretro-common/compat/fopen_utf8.c
  libretro/libretro-common/encodings/encoding_utf.c
  libretro/libretro-common/file/file_path.c
  libretro/libretro-common/file/file_path_io.c
  libretro/libretro-common/streams/file_stream.c
  libretro/libretro-common/string/stdstring.c
  libretro/libretro-common/time/rtime.c
  libretro/libretro-common/vfs/vfs_implementation.c
)
list(TRANSFORM GPSP_SOURCES PREPEND ${EMULATOR_GPSP_DIR}/)
add_library(gpsp_libretro SHARED ${GPSP_SOURCES} ${EMULATOR_GPSP_DIR}/cpu.cc
            ${EMULATOR_GPSP_DIR}/video.cc)
set_target_properties(gpsp_libretro PROPERTIES
  PREFIX "" OUTPUT_NAME "gpsp_libretro"
  CXX_STANDARD 11 CXX_STANDARD_REQUIRED YES CXX_EXTENSIONS YES
  C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS YES)
target_include_directories(gpsp_libretro PRIVATE
  ${EMULATOR_GPSP_DIR}
  ${EMULATOR_GPSP_DIR}/libretro
  ${EMULATOR_GPSP_DIR}/libretro/libretro-common/include)
target_compile_definitions(gpsp_libretro PRIVATE
  __LIBRETRO__ INLINE=inline HAVE_STRINGS_H HAVE_STDINT_H HAVE_INTTYPES_H
  HAVE_DYNAREC ARM_ARCH MMAP_JIT_CACHE SMALL_TRANSLATION_CACHE)
target_compile_options(gpsp_libretro PRIVATE
  -fomit-frame-pointer -ffast-math -fno-rtti -fno-exceptions -w
  -march=armv5te -mtune=arm926ej-s
  $<$<CONFIG:Release>:-O3>)
target_link_libraries(gpsp_libretro PRIVATE m)
target_link_options(gpsp_libretro PRIVATE
  -Wl,--version-script=${EMULATOR_GPSP_DIR}/link.T)
list(APPEND EMULATOR_CORE_TARGETS gpsp_libretro)
endif()

# The .so filename installed here is exactly what systems.c names. Install it
# in the same directory as the executable so epass_app_resource-style lookup
# and the legacy "everything in /app/<app>/" package layout both work.
install(TARGETS ${EMULATOR_CORE_TARGETS}
        LIBRARY DESTINATION emulator COMPONENT applications)

# ---------------------------------------------------------------------------
# Application front-end.
# ---------------------------------------------------------------------------
set(EMULATOR_SOURCES
  src/main.c
  src/app.c
  src/ui.c
  src/ui_gfx.c
  src/pad.c
  src/systems.c
  src/roms.c
  src/core.c
  src/audio_core.c
  src/audio.c
)
if(NOT EMULATOR_HOST_TESTS_ONLY)
  find_path(EMULATOR_TINYALSA_INCLUDE_DIR tinyalsa/asoundlib.h REQUIRED)
  find_library(EMULATOR_TINYALSA_LIBRARY tinyalsa REQUIRED)
  add_executable(emulator ${EMULATOR_SOURCES})
  target_compile_features(emulator PRIVATE c_std_11)
  target_compile_options(emulator PRIVATE -Wall -Wextra -Werror -Wpedantic)
  target_include_directories(emulator PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/../common/epass_nav
    ${CMAKE_CURRENT_SOURCE_DIR}/../common/epass_storage
    ${EMULATOR_TINYALSA_INCLUDE_DIR}
    ${EMULATOR_QUICKNES_DIR}/libretro/libretro-common/include)
  target_link_libraries(emulator PRIVATE epass_game epass_storage dl m
                        ${EMULATOR_TINYALSA_LIBRARY} pthread)
  target_compile_definitions(emulator PRIVATE _FILE_OFFSET_BITS=64
                             EMU_AUDIO_WITH_ALSA=1)
  # Cores are loaded with dlopen at runtime, so CMake cannot infer this edge.
  add_dependencies(emulator ${EMULATOR_CORE_TARGETS})

  install(TARGETS emulator DESTINATION emulator COMPONENT applications)
  install(FILES third_party/NOTICES.md DESTINATION emulator COMPONENT applications)
  install(FILES third_party/gambatte-libretro/COPYING
          DESTINATION emulator/licenses RENAME Gambatte-COPYING
          COMPONENT applications)
  install(FILES third_party/QuickNES_Core/LICENSE
          DESTINATION emulator/licenses RENAME QuickNES-LICENSE
          COMPONENT applications)
  install(FILES third_party/QuickNES_Core/COPYING.LESSER
          DESTINATION emulator/licenses RENAME LGPL-2.1
          COMPONENT applications)
  if(EMULATOR_HAVE_GPSP)
    install(FILES third_party/gpsp/COPYING
            DESTINATION emulator/licenses RENAME gpSP-COPYING
            COMPONENT applications)
  endif()
  install(FILES appconfig.json icon.png README.md LICENSES.md
          DESTINATION emulator COMPONENT applications)
endif()

# ---------------------------------------------------------------------------
# Host tests. Production builders pass -DBUILD_TESTING=OFF as usual.
# ---------------------------------------------------------------------------
if(EMULATOR_BUILD_TESTS)
  enable_testing()

  add_executable(emulator_pad_test tests/test_pad.c src/pad.c src/systems.c)
  target_compile_features(emulator_pad_test PRIVATE c_std_11)
  target_compile_options(emulator_pad_test PRIVATE -Wall -Wextra -Werror -Wpedantic)
  target_include_directories(emulator_pad_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  add_test(NAME emulator_pad COMMAND emulator_pad_test)

  add_executable(emulator_roms_test tests/test_roms.c src/roms.c src/systems.c)
  target_compile_features(emulator_roms_test PRIVATE c_std_11)
  target_compile_options(emulator_roms_test PRIVATE -Wall -Wextra -Werror -Wpedantic)
  target_include_directories(emulator_roms_test PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/../common/epass_storage)
  target_link_libraries(emulator_roms_test PRIVATE epass_storage)
  add_test(NAME emulator_roms COMMAND emulator_roms_test)

  add_executable(emulator_ui_test
    tests/test_ui.c src/ui.c src/ui_gfx.c src/pad.c src/systems.c
    ../common/epass_game/src/game_draw.c)
  target_compile_features(emulator_ui_test PRIVATE c_std_11)
  target_compile_options(emulator_ui_test PRIVATE -Wall -Wextra -Werror -Wpedantic)
  target_include_directories(emulator_ui_test PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/../common/epass_nav
    ${CMAKE_CURRENT_SOURCE_DIR}/../common/epass_storage
    ${CMAKE_CURRENT_SOURCE_DIR}/../common/epass_game/include)
  add_test(NAME emulator_ui COMMAND emulator_ui_test)

  add_executable(emulator_core_test tests/test_core_host.c src/core.c src/systems.c)
  target_compile_features(emulator_core_test PRIVATE c_std_11)
  target_compile_options(emulator_core_test PRIVATE -Wall -Wextra -Werror -Wpedantic)
  target_include_directories(emulator_core_test PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${EMULATOR_QUICKNES_DIR}/libretro/libretro-common/include)
  target_link_libraries(emulator_core_test PRIVATE dl m)
  target_compile_definitions(emulator_core_test PRIVATE
    EMULATOR_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    EMULATOR_GAMBATTE_CORE="$<TARGET_FILE:gambatte_libretro>"
    EMULATOR_QUICKNES_CORE="$<TARGET_FILE:quicknes_libretro>")
  add_dependencies(emulator_core_test gambatte_libretro quicknes_libretro)
  add_test(NAME emulator_core COMMAND emulator_core_test)

  # Optional throughput probe (run manually; not part of default ctest).
  add_executable(emulator_bench_test tests/bench_core_host.c src/core.c src/systems.c)
  target_compile_features(emulator_bench_test PRIVATE c_std_11)
  target_compile_options(emulator_bench_test PRIVATE -Wall -Wextra -Werror -Wpedantic)
  target_include_directories(emulator_bench_test PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${EMULATOR_QUICKNES_DIR}/libretro/libretro-common/include)
  target_link_libraries(emulator_bench_test PRIVATE dl m)
  target_compile_definitions(emulator_bench_test PRIVATE
    EMULATOR_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    EMULATOR_GAMBATTE_CORE="$<TARGET_FILE:gambatte_libretro>"
    EMULATOR_QUICKNES_CORE="$<TARGET_FILE:quicknes_libretro>")
  add_dependencies(emulator_bench_test gambatte_libretro quicknes_libretro)

  add_executable(emulator_app_test
    tests/test_app_host.c
    src/app.c src/ui.c src/ui_gfx.c src/pad.c src/systems.c src/roms.c src/core.c
    src/audio.c src/audio_core.c
    ../common/epass_game/src/game_draw.c)
  target_compile_features(emulator_app_test PRIVATE c_std_11)
  target_compile_options(emulator_app_test PRIVATE -Wall -Wextra -Werror -Wpedantic)
  target_include_directories(emulator_app_test PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/../common/epass_nav
    ${CMAKE_CURRENT_SOURCE_DIR}/../common/epass_storage
    ${CMAKE_CURRENT_SOURCE_DIR}/../common/epass_game/include
    ${EMULATOR_QUICKNES_DIR}/libretro/libretro-common/include)
  target_link_libraries(emulator_app_test PRIVATE epass_storage dl m)
  target_compile_definitions(emulator_app_test PRIVATE
    EMULATOR_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    EMULATOR_CORE_DIR="$<TARGET_FILE_DIR:quicknes_libretro>")
  add_dependencies(emulator_app_test gambatte_libretro quicknes_libretro)
  add_test(NAME emulator_app COMMAND emulator_app_test)

  add_executable(emulator_audio_test tests/test_audio_host.c src/audio_core.c)
  target_compile_features(emulator_audio_test PRIVATE c_std_11)
  target_compile_options(emulator_audio_test PRIVATE -Wall -Wextra -Werror
                         -Wpedantic)
  target_include_directories(emulator_audio_test PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src)
  add_test(NAME emulator_audio COMMAND emulator_audio_test)

  if(EMULATOR_HAVE_GPSP)
    target_compile_definitions(emulator_core_test PRIVATE
      EMULATOR_HAVE_GPSP=1
      EMULATOR_GPSP_CORE="$<TARGET_FILE:gpsp_libretro>")
    add_dependencies(emulator_core_test gpsp_libretro)
    target_compile_definitions(emulator_app_test PRIVATE EMULATOR_HAVE_GPSP=1)
    add_dependencies(emulator_app_test gpsp_libretro)
  endif()
endif()
