cmake_minimum_required(VERSION 3.10)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  project(wallpaper_3d C)
  find_package(PkgConfig REQUIRED)
  pkg_check_modules(LIBDRM REQUIRED libdrm)
  pkg_check_modules(EPASS_FONTS QUIET epass-fonts)
  pkg_check_modules(LVGL REQUIRED IMPORTED_TARGET lvgl)
  add_library(epass_fonts INTERFACE)
  if(EPASS_FONTS_FOUND)
    pkg_get_variable(EPASS_FONTS_DIR epass-fonts fontsdir)
    target_compile_definitions(epass_fonts INTERFACE
      FONT_REGISTRY_DIR="${EPASS_FONTS_DIR}")
    pkg_get_variable(EPASS_FONT_BODY epass-fonts font_body)
    if(EPASS_FONT_BODY)
      target_compile_definitions(epass_fonts INTERFACE
        FONT_BODY_PATH="${EPASS_FONT_BODY}")
    endif()
  endif()
  add_library(lvgl INTERFACE)
  target_link_libraries(lvgl INTERFACE PkgConfig::LVGL)
  add_subdirectory(../../hal hal)
  add_subdirectory(../common/epass_storage storage)
  add_subdirectory(../common/epass_nav nav)
  include(CTest)
endif()

set(VP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../video_player/src")
set(IMU_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../imu_cube/src")

add_executable(wallpaper_3d
  src/main.c
  src/platform.c
  src/wp_library.c
  src/asset/wp_asset.c
  src/asset/wp_session.c
  vendor/cjson/cJSON.c
  src/wp_vdec.c
  "${IMU_DIR}/attitude.c"
  "${IMU_DIR}/sensor.c"
  "${VP_DIR}/vdec/bitreader.c"
  "${VP_DIR}/vdec/nalu.c"
  "${VP_DIR}/vdec/mp4_demux.c"
  "${VP_DIR}/vdec/h264_parser.c"
  "${VP_DIR}/vdec/h264_dpb.c"
  "${VP_DIR}/vdec/vdec_v4l2.c"
  "${VP_DIR}/vdec/rotate_v4l2.c"
  "${VP_DIR}/utils/log.c"
  "${VP_DIR}/utils/misc.c"
)

set_target_properties(wallpaper_3d PROPERTIES OUTPUT_NAME wallpaper_3d-v7)
target_compile_features(wallpaper_3d PRIVATE c_std_11)

target_include_directories(wallpaper_3d PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
  "${CMAKE_CURRENT_SOURCE_DIR}/vendor/cjson"
  "${IMU_DIR}"
  "${VP_DIR}"
  ${LIBDRM_INCLUDE_DIRS}
)

target_compile_options(wallpaper_3d PRIVATE
  -Wall -Wextra
  ${LIBDRM_CFLAGS_OTHER}
)

target_link_libraries(wallpaper_3d PRIVATE
  epass_nav
  epass_storage
  hal_display
  hal_input
  lvgl
  epass_fonts
  ${LIBDRM_LIBRARIES}
  pthread
  m
)

install(TARGETS wallpaper_3d
  DESTINATION wallpaper_3d-v7
  COMPONENT applications)
install(FILES appconfig.json icon.png
  DESTINATION wallpaper_3d-v7
  COMPONENT applications)
