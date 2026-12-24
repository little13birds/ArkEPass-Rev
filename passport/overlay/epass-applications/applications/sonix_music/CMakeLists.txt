set(IMAGE_PORT "${CMAKE_CURRENT_SOURCE_DIR}/../image_viewer/src/port")
set(MUSIC_VENDOR "${CMAKE_CURRENT_SOURCE_DIR}/../music_player/vendor")

find_library(TINYALSA_LIBRARY tinyalsa)
find_path(TINYALSA_INCLUDE_DIR tinyalsa/asoundlib.h)
find_package(JPEG)
find_package(PNG)
if(NOT TINYALSA_LIBRARY OR NOT TINYALSA_INCLUDE_DIR OR NOT JPEG_FOUND OR NOT PNG_FOUND)
  message(STATUS "sonix_music: TinyALSA/JPEG/PNG development files unavailable, skipping")
  return()
endif()

add_library(sonix_music_decode STATIC src/audio/miniaudio_impl.c)
set_target_properties(sonix_music_decode PROPERTIES POSITION_INDEPENDENT_CODE OFF)
target_include_directories(sonix_music_decode SYSTEM PUBLIC "${MUSIC_VENDOR}")
target_compile_definitions(sonix_music_decode PUBLIC
  MA_NO_DEVICE_IO MA_NO_ENGINE MA_NO_RESOURCE_MANAGER MA_NO_NODE_GRAPH
  MA_NO_ENCODING MA_NO_GENERATION MA_NO_THREADING MA_NO_MP3 MA_NO_VORBIS)
target_compile_options(sonix_music_decode PRIVATE -O3 -ffunction-sections -fdata-sections)
target_link_libraries(sonix_music_decode PUBLIC m pthread ${CMAKE_DL_LIBS})

add_library(sonix_music_sqlite STATIC vendor/sqlite/sqlite3.c)
target_include_directories(sonix_music_sqlite PUBLIC vendor/sqlite)
target_compile_definitions(sonix_music_sqlite PRIVATE SQLITE_THREADSAFE=0 SQLITE_OMIT_LOAD_EXTENSION)
target_compile_options(sonix_music_sqlite PRIVATE -O2 -w)
target_link_libraries(sonix_music_sqlite PUBLIC m)

add_library(sonix_music_mad STATIC
  vendor/libmad/version.c
  vendor/libmad/fixed.c
  vendor/libmad/bit.c
  vendor/libmad/timer.c
  vendor/libmad/stream.c
  vendor/libmad/frame.c
  vendor/libmad/synth.c
  vendor/libmad/decoder.c
  vendor/libmad/layer12.c
  vendor/libmad/layer3.c
  vendor/libmad/huffman.c)
target_include_directories(sonix_music_mad PUBLIC vendor/libmad)
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^arm")
  target_compile_definitions(sonix_music_mad PRIVATE FPM_ARM OPT_SPEED)
else()
  target_compile_definitions(sonix_music_mad PRIVATE FPM_64BIT OPT_SPEED)
endif()
target_compile_options(sonix_music_mad PRIVATE -O3 -ffunction-sections -fdata-sections -w)

add_library(sonix_music_tremor STATIC
  vendor/libogg/bitwise.c
  vendor/libogg/framing.c
  vendor/tremor/mdct.c
  vendor/tremor/block.c
  vendor/tremor/window.c
  vendor/tremor/synthesis.c
  vendor/tremor/info.c
  vendor/tremor/floor1.c
  vendor/tremor/floor0.c
  vendor/tremor/vorbisfile.c
  vendor/tremor/res012.c
  vendor/tremor/mapping0.c
  vendor/tremor/registry.c
  vendor/tremor/codebook.c
  vendor/tremor/sharedbook.c)
target_include_directories(sonix_music_tremor PUBLIC vendor/libogg vendor/tremor)
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^arm")
  target_compile_definitions(sonix_music_tremor PRIVATE _ARM_ASSEM_)
endif()
target_compile_options(sonix_music_tremor PRIVATE -O3 -ffunction-sections -fdata-sections -w)

set(OPUS_FIXED_POINT ON CACHE BOOL "" FORCE)
set(OPUS_ENABLE_FLOAT_API OFF CACHE BOOL "" FORCE)
set(OPUS_BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(OPUS_BUILD_PROGRAMS OFF CACHE BOOL "" FORCE)
set(OPUS_BUILD_SHARED_LIBRARY OFF CACHE BOOL "" FORCE)
set(OPUS_INSTALL_PKG_CONFIG_MODULE OFF CACHE BOOL "" FORCE)
set(OPUS_INSTALL_CMAKE_CONFIG_MODULE OFF CACHE BOOL "" FORCE)
add_subdirectory(vendor/opus EXCLUDE_FROM_ALL)

set(FAAD_BUNDLED_MODE ON CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
add_subdirectory(vendor/faad2 EXCLUDE_FROM_ALL)
if(TARGET faad_fixed)
  target_compile_options(faad_fixed PRIVATE -O3 -ffunction-sections -fdata-sections -w)
endif()
if(TARGET opus)
  target_compile_options(opus PRIVATE -O3 -ffunction-sections -fdata-sections -w)
endif()

# Shared playback engine. No launcher, music index or UI dependencies.
add_library(epass_playback STATIC
  src/audio/audio.c
  src/audio/mp3_mad.c
  src/audio/ogg_tremor.c
  src/audio/ogg_opus.c
  src/audio/aac_m4a.c
  src/audio/pcm_aiff.c
  src/audio/gain.c
  src/audio/duration.c
  src/library/tags.c
  src/library/text_conv.c
)
target_include_directories(epass_playback PUBLIC src/audio PRIVATE
  src/library vendor/opus/include vendor/faad2/include "${TINYALSA_INCLUDE_DIR}")
target_compile_features(epass_playback PRIVATE c_std_11)
target_compile_options(epass_playback PRIVATE -O2 -ffunction-sections -fdata-sections -Wall -Wextra)
target_link_libraries(epass_playback PRIVATE
  epass_storage
  sonix_music_decode
  sonix_music_mad
  sonix_music_tremor
  opus
  faad_fixed
  "${TINYALSA_LIBRARY}" m pthread)

add_executable(sonix_music
  src/app/sonix_main.c
  src/app/sonix_session.c
  src/app/sonix_transient.c
  src/app/sonix_nav.c
  src/app/sonix_workers.c
  src/app/sonix_details.c
  src/app/sonix_settings.c
  src/app/sonix_snapshot.c
  src/app/sonix_guide.c
  src/media/sonix_icons.c
  src/media/cover.c
  src/media/vis.c
  src/media/lyrics.c
  src/library/library.c
  src/library/search_dict.c
  src/library/search_key.c
  src/library/library_db.c
  src/library/state.c
  src/library/sleep_timer.c
  "${IMAGE_PORT}/platform.c")
set_target_properties(sonix_music PROPERTIES OUTPUT_NAME sonix_music-v23)
target_compile_features(sonix_music PRIVATE c_std_11)
target_compile_options(sonix_music PRIVATE -O2 -ffunction-sections -fdata-sections -Wall -Wextra -Wpedantic)
set_source_files_properties(
  src/audio/audio.c
  src/audio/mp3_mad.c
  src/audio/ogg_tremor.c
  src/audio/ogg_opus.c
  src/audio/aac_m4a.c
  src/audio/pcm_aiff.c
  src/audio/gain.c
  src/media/cover.c
  src/media/vis.c
  PROPERTIES COMPILE_OPTIONS "-O3")
target_link_libraries(sonix_music PRIVATE -Wl,--gc-sections)
target_include_directories(sonix_music PRIVATE
  src/app
  src/audio
  src/library
  src/media
  "${IMAGE_PORT}"
  "${TINYALSA_INCLUDE_DIR}"
  vendor/opus/include
  vendor/faad2/include
  ${JPEG_INCLUDE_DIRS}
  ${LIBDRM_INCLUDE_DIRS})
target_link_libraries(sonix_music PRIVATE
  hal_display
  hal_input
  epass_nav epass_storage epass_catalog
  epass_fonts
  epass_playback
  sonix_music_sqlite
  ${JPEG_LIBRARIES}
  PNG::PNG
  "${TINYALSA_LIBRARY}")

install(TARGETS sonix_music DESTINATION sonix_music-v23 COMPONENT applications)
install(FILES appconfig.json icon.png font.otf DESTINATION sonix_music-v23 COMPONENT applications)
install(FILES "${MUSIC_VENDOR}/LICENSE" DESTINATION sonix_music-v23 RENAME miniaudio-LICENSE
  COMPONENT applications)
install(FILES LICENSE.Sonix LICENSE.font DESTINATION sonix_music-v23 COMPONENT applications)
