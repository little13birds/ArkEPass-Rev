set(IMAGE_PORT "${CMAKE_CURRENT_SOURCE_DIR}/../image_viewer/src/port")

find_library(TINYALSA_LIBRARY tinyalsa)
find_path(TINYALSA_INCLUDE_DIR tinyalsa/asoundlib.h)
if(NOT TINYALSA_LIBRARY OR NOT TINYALSA_INCLUDE_DIR)
  message(STATUS "music_player: TinyALSA development files unavailable, skipping")
  return()
endif()

add_library(music_decode STATIC src/miniaudio_impl.c)
target_include_directories(music_decode SYSTEM PUBLIC vendor)
target_compile_definitions(music_decode PUBLIC
  MA_NO_DEVICE_IO MA_NO_ENGINE MA_NO_RESOURCE_MANAGER MA_NO_NODE_GRAPH
  MA_NO_ENCODING MA_NO_GENERATION MA_NO_THREADING)
target_compile_options(music_decode PRIVATE -O2 -ffunction-sections -fdata-sections)
target_link_libraries(music_decode PUBLIC m pthread ${CMAKE_DL_LIBS})

add_executable(music_player src/main.c src/audio.c src/debug.c src/gain.c src/library.c "${IMAGE_PORT}/platform.c")
set_target_properties(music_player PROPERTIES OUTPUT_NAME music_player-v14)
target_compile_features(music_player PRIVATE c_std_11)
target_compile_options(music_player PRIVATE -Wall -Wextra -Wpedantic)
# Keep only the decoder path. ARMv5 has no native 64-bit job-queue atomics.
target_link_libraries(music_player PRIVATE -Wl,--gc-sections)
target_include_directories(music_player PRIVATE "${IMAGE_PORT}" "${TINYALSA_INCLUDE_DIR}"
  ${LIBDRM_INCLUDE_DIRS})
target_link_libraries(music_player PRIVATE hal_display hal_input lvgl epass_fonts
  music_decode "${TINYALSA_LIBRARY}")

install(TARGETS music_player DESTINATION music_player-v14 COMPONENT applications)
install(FILES appconfig.json icon.png DESTINATION music_player-v14 COMPONENT applications)
install(FILES vendor/LICENSE DESTINATION music_player-v14 RENAME miniaudio-LICENSE
  COMPONENT applications)
