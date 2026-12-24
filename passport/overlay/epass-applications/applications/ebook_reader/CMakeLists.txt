set(APPLICATION_NAME ebook_reader)

# The mock backend exists only for UI preview/tests and must never be packaged.
option(EBOOK_USE_MOCK_ENGINE "Use the in-memory UI preview engine (not for release)" OFF)

find_package(Threads REQUIRED)

set(EBOOK_SOURCES
    src/main.c
    src/port/platform.c
    src/state.c
    src/ui/ui.c
)
if(EBOOK_USE_MOCK_ENGINE)
    list(APPEND EBOOK_SOURCES src/engine/engine_mock.c)
else()
    if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/engine/engine_crengine.cpp")
        message(FATAL_ERROR
            "engine_crengine.cpp is missing; keep EBOOK_USE_MOCK_ENGINE=ON "
            "only for preview or provide the crengine-ng C++ adapter")
    endif()
    list(APPEND EBOOK_SOURCES src/engine/engine_crengine.cpp)
    enable_language(CXX)

    # crengine-ng 0.9.15 at commit 054956e (vendor/crengine-ng), built as a
    # static library with the small-memory configuration from the survey.
    set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
    set(BUILD_TOOLS OFF CACHE BOOL "" FORCE)
    set(ENABLE_UNITTESTING OFF CACHE BOOL "" FORCE)
    set(SKIP_INSTALL_ALL ON)
    set(USE_ANTIWORD OFF CACHE BOOL "" FORCE)
    set(USE_CHM OFF CACHE BOOL "" FORCE)
    set(USE_CMARK_GFM OFF CACHE BOOL "" FORCE)
    set(USE_MD4C OFF CACHE BOOL "" FORCE)
    set(USE_NANOSVG OFF CACHE BOOL "" FORCE)
    set(USE_GIF OFF CACHE BOOL "" FORCE)
    set(USE_LOCALE_DATA ON CACHE BOOL "" FORCE)
    set(USE_COLOR_BACKBUFFER ON CACHE BOOL "" FORCE)
    set(WITH_FREETYPE ON CACHE STRING "" FORCE)
    set(WITH_LIBPNG ON CACHE STRING "" FORCE)
    set(WITH_LIBJPEG ON CACHE STRING "" FORCE)
    set(WITH_LIBWEBP OFF CACHE STRING "" FORCE)
    set(WITH_LIBJXL OFF CACHE STRING "" FORCE)
    set(WITH_HARFBUZZ OFF CACHE STRING "" FORCE)
    set(WITH_FRIBIDI OFF CACHE STRING "" FORCE)
    set(WITH_LIBUNIBREAK OFF CACHE STRING "" FORCE)
    set(WITH_ZSTD OFF CACHE STRING "" FORCE)
    set(WITH_UTF8PROC OFF CACHE STRING "" FORCE)
    set(WITH_XXHASH OFF CACHE STRING "" FORCE)
    set(WITH_FONTCONFIG OFF CACHE STRING "" FORCE)
    set(DOC_BUFFER_SIZE 0x200000 CACHE STRING "" FORCE)
    set(DOC_DATA_COMPRESSION_LEVEL 0 CACHE STRING "" FORCE)

    add_subdirectory(vendor/crengine-ng EXCLUDE_FROM_ALL)
    target_include_directories(crengine-ng SYSTEM PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/vendor/crengine-ng/crengine/include"
        "${CMAKE_CURRENT_BINARY_DIR}/vendor/crengine-ng/crengine"
    )
    target_compile_options(crengine-ng PRIVATE -Os)
endif()

add_executable(${APPLICATION_NAME} ${EBOOK_SOURCES})
set_target_properties(${APPLICATION_NAME} PROPERTIES OUTPUT_NAME "ebook_reader-v2")

target_include_directories(${APPLICATION_NAME} PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/src/engine
    ${CMAKE_CURRENT_SOURCE_DIR}/src/ui
    ${CMAKE_CURRENT_SOURCE_DIR}/src/port
    ${LIBDRM_INCLUDE_DIRS}
    ${FREETYPE_INCLUDE_DIRS}
)

target_compile_definitions(${APPLICATION_NAME} PRIVATE _FILE_OFFSET_BITS=64)
target_compile_options(${APPLICATION_NAME} PRIVATE -Wall -Wextra -Wpedantic)

target_link_libraries(${APPLICATION_NAME} PRIVATE
    hal_display
    hal_input
    epass_nav
    epass_storage
    epass_catalog
    lvgl
    epass_fonts
    ${LIBDRM_LIBRARIES}
    ${FREETYPE_LIBRARIES}
    Threads::Threads
    atomic
    m
)

if(NOT EBOOK_USE_MOCK_ENGINE)
    target_link_libraries(${APPLICATION_NAME} PRIVATE crengine-ng)
endif()

install(TARGETS ${APPLICATION_NAME}
    DESTINATION ebook_reader-v2
    COMPONENT applications)
install(FILES appconfig.json icon.png
    DESTINATION ebook_reader-v2
    COMPONENT applications)
