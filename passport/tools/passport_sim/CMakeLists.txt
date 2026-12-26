cmake_minimum_required(VERSION 3.20)
project(passport_sim C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

option(PASSPORT_SIM_BUILD_TESTS "Build passport_sim unit tests" ON)

if(MSVC)
    add_compile_options(/utf-8 /W4 /wd4100 /wd4201 /wd4996)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

include(FetchContent)
set(FETCHCONTENT_QUIET OFF)

# SDL2 (static, zero extra DLLs on Windows)
set(SDL_SHARED OFF CACHE BOOL "" FORCE)
set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_TEST OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
    sdl2
    URL https://github.com/libsdl-org/SDL/archive/refs/tags/release-2.30.11.zip
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)

# GLM (header-only math)
FetchContent_Declare(
    glm
    URL https://github.com/g-truc/glm/archive/refs/tags/1.0.1.zip
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)

# Dear ImGui
FetchContent_Declare(
    imgui
    URL https://github.com/ocornut/imgui/archive/refs/tags/v1.91.8.zip
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)

# miniaudio (single-header WASAPI audio bridge)
FetchContent_Declare(
    miniaudio
    URL https://raw.githubusercontent.com/mackron/miniaudio/0.11.21/miniaudio.h
    DOWNLOAD_NO_EXTRACT TRUE
)

# stb_image (single-header PNG loader for 3D silkscreen texture)
FetchContent_Declare(
    stb_image
    URL https://raw.githubusercontent.com/nothings/stb/master/stb_image.h
    DOWNLOAD_NO_EXTRACT TRUE
)

FetchContent_MakeAvailable(sdl2 glm imgui miniaudio stb_image)

set(FFMPEG_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/runtime/ffmpeg")

add_library(passport_sim_core STATIC
    src/imu_model.cpp
    src/audio_bridge.cpp
    src/obj_loader.cpp
    src/net_bridge.cpp
    src/serial_bridge.cpp
    src/h264_stateless.cpp
    src/vdec_worker.cpp
)
target_include_directories(passport_sim_core PUBLIC
    src
    ${miniaudio_SOURCE_DIR}
    "${FFMPEG_ROOT}/include"
)
target_link_directories(passport_sim_core PUBLIC "${FFMPEG_ROOT}/lib")
target_link_libraries(passport_sim_core PUBLIC
    glm::glm
    avcodec
    avformat
    avutil
    swscale
    ws2_32
    winmm
    ole32
)
target_compile_definitions(passport_sim_core PUBLIC
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    GLM_ENABLE_EXPERIMENTAL
)

add_library(imgui_lib STATIC
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_sdl2.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp
)
target_include_directories(imgui_lib PUBLIC
    ${imgui_SOURCE_DIR}
    ${imgui_SOURCE_DIR}/backends
)
target_link_libraries(imgui_lib PUBLIC SDL2::SDL2-static)

add_executable(passport_sim
    src/main.cpp
    src/gl_mini.c
    src/viewport_3d.cpp
)
target_include_directories(passport_sim PRIVATE
    ${stb_image_SOURCE_DIR}
)
target_link_libraries(passport_sim PRIVATE
    passport_sim_core
    SDL2::SDL2main
    SDL2::SDL2-static
    imgui_lib
    opengl32
)
target_compile_definitions(passport_sim PRIVATE
    PASSPORT_SIM_ASSETS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/assets"
)

# Copy runtime FFmpeg shared DLLs next to passport_sim.exe
file(GLOB FFMPEG_DLLS "${FFMPEG_ROOT}/bin/*.dll")
foreach(_dll IN LISTS FFMPEG_DLLS)
    add_custom_command(TARGET passport_sim POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_dll}" "$<TARGET_FILE_DIR:passport_sim>"
    )
endforeach()

add_executable(passport_sim_capture
    src/capture_runner.cpp
)
target_link_libraries(passport_sim_capture PRIVATE passport_sim_core)
foreach(_dll IN LISTS FFMPEG_DLLS)
    add_custom_command(TARGET passport_sim_capture POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_dll}" "$<TARGET_FILE_DIR:passport_sim_capture>"
    )
endforeach()

if(PASSPORT_SIM_BUILD_TESTS)
    enable_testing()

    add_executable(test_audio_bridge tests/test_audio_bridge.cpp)
    target_link_libraries(test_audio_bridge PRIVATE passport_sim_core)
    add_test(NAME audio_bridge COMMAND test_audio_bridge)

    add_executable(test_h264_stateless tests/test_h264_stateless.cpp)
    target_link_libraries(test_h264_stateless PRIVATE passport_sim_core)
    set(PASSPORT_SIM_SD_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../fixtures/qemu_sd" CACHE PATH "Path to QEMU SD card test fixtures")
    target_compile_definitions(test_h264_stateless PRIVATE
        PASSPORT_SIM_SD_DIR="${PASSPORT_SIM_SD_DIR}"
    )
    add_test(NAME h264_stateless COMMAND test_h264_stateless)

    add_executable(test_imu_and_obj tests/test_imu_and_obj.cpp)
    target_link_libraries(test_imu_and_obj PRIVATE passport_sim_core)
    target_compile_definitions(test_imu_and_obj PRIVATE
        PASSPORT_SIM_ASSETS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/assets"
    )
    add_test(NAME imu_and_obj COMMAND test_imu_and_obj)

    foreach(_t IN ITEMS test_audio_bridge test_h264_stateless test_imu_and_obj)
        foreach(_dll IN LISTS FFMPEG_DLLS)
            add_custom_command(TARGET ${_t} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_dll}" "$<TARGET_FILE_DIR:${_t}>"
            )
        endforeach()
    endforeach()
endif()
