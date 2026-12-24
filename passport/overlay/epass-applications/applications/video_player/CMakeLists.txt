set(APPLICATION_NAME video_player)
set(SONIX_AUDIO_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../sonix_music/src/audio")
find_path(VIDEO_TINYALSA_INCLUDE_DIR tinyalsa/asoundlib.h REQUIRED)
find_library(VIDEO_TINYALSA_LIBRARY tinyalsa REQUIRED)

add_executable(${APPLICATION_NAME}
    src/main.c
    src/utils/misc.c
    src/vdec/bitreader.c
    src/vdec/nalu.c
    src/vdec/mp4_demux.c
    src/vdec/h264_parser.c
    src/vdec/h264_dpb.c
    src/vdec/vdec_v4l2.c
    src/vdec/rotate_v4l2.c
    src/player/mediaplayer.c
    src/player/video_audio.c
    ${SONIX_AUDIO_DIR}/aac_m4a.c
    ${SONIX_AUDIO_DIR}/gain.c
    src/port/platform.c
    src/ui/ui.c
)

set_target_properties(${APPLICATION_NAME} PROPERTIES OUTPUT_NAME "video_player-v13")

target_include_directories(${APPLICATION_NAME} PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${LIBDRM_INCLUDE_DIRS}
    ${VIDEO_TINYALSA_INCLUDE_DIR}
    ${SONIX_AUDIO_DIR}
)

# 移植的 driver/vdec 代码过不了 -Wpedantic，与上游保持 -Wall -Wextra
target_compile_options(${APPLICATION_NAME} PRIVATE
    -Wall -Wextra
    ${LIBDRM_CFLAGS_OTHER}
)

target_link_libraries(${APPLICATION_NAME} PRIVATE
    hal_display
    hal_input
    epass_nav epass_storage epass_catalog
    lvgl
    epass_fonts
    faad_fixed
    ${VIDEO_TINYALSA_LIBRARY}
    ${LIBDRM_LIBRARIES}
    pthread
    m
)

install(TARGETS ${APPLICATION_NAME}
    DESTINATION video_player-v13
    COMPONENT applications)
install(FILES appconfig.json icon.png
    DESTINATION video_player-v13
    COMPONENT applications)
