# Find WebP
#
# THIS SOFTWARE IS PROVIDED BY THE AUTHOR ``AS IS'' AND ANY EXPRESS OR
# IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES
# OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED.
# IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR ANY DIRECT, INDIRECT,
# INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT
# NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
# DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
# THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
# (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF
# THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
#
#   Components:
# webp
# webpdecoder
# webpdemux
# libwebpmux
# sharpyuv
#
#   This module provides the following Imported Targets
# WebP::webp
# WebP::webpdecoder
# WebP::webpdemux
# WebP::libwebpmux
# WebP::sharpyuv
#
#   Result Variables:
#
# WebP_FOUND
# Boolean indicating whether the (requested version of) WebP library was found.
#
# WebP_VERSION
# The version of the WebP library found.
#
# WebP_INCLUDE_DIRS
# Include directories needed to use WebP library.
#
# WebP_LIBRARIES
# Libraries needed for linking to use WebP.
#
#   Hints
#
# This module accepts the following variables:
#
# WebP_USE_STATIC_LIBS
# Set this variable to ON before calling find_package(WebP) to look for
# static libraries.  Default is OFF.


if(NOT WebP_FIND_COMPONENTS)
  set(WebP_FIND_COMPONENTS webp)
endif()

find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
  foreach(comp ${WebP_FIND_COMPONENTS})
    if(comp STREQUAL "webp")
      pkg_check_modules(PKG_WEBP QUIET IMPORTED_TARGET libwebp)
      set(WebP_webp_COMPILE_OPTIONS ${PKG_WEBP_CFLAGS_OTHER})
      set(WebP_webp_VERSION ${PKG_WEBP_VERSION})
    elseif(comp STREQUAL "webpdecoder")
      pkg_check_modules(PKG_WEBPDECODER QUIET IMPORTED_TARGET libwebpdecoder)
      set(WebP_webpdecoder_COMPILE_OPTIONS ${PKG_WEBPDECODER_CFLAGS_OTHER})
      set(WebP_webpdecoder_VERSION ${PKG_WEBPDECODER_VERSION})
    elseif(comp STREQUAL "webpdemux")
      pkg_check_modules(PKG_WEBPDEMUX QUIET IMPORTED_TARGET libwebpdemux)
      set(WebP_webpdemux_COMPILE_OPTIONS ${PKG_WEBPDEMUX_CFLAGS_OTHER})
      set(WebP_webpdemux_VERSION ${PKG_WEBPDEMUX_VERSION})
    elseif(comp STREQUAL "libwebpmux")
      pkg_check_modules(PKG_WEBPMUX QUIET IMPORTED_TARGET libwebpmux)
      set(WebP_libwebpmux_COMPILE_OPTIONS ${PKG_WEBPMUX_CFLAGS_OTHER})
      set(WebP_libwebpmux_VERSION ${PKG_WEBPMUX_VERSION})
    elseif(comp STREQUAL "sharpyuv")
      pkg_check_modules(PKG_SHARPYUV QUIET IMPORTED_TARGET libsharpyuv)
      set(WebP_sharpyuv_COMPILE_OPTIONS ${PKG_SHARPYUV_CFLAGS_OTHER})
      set(WebP_sharpyuv_VERSION ${PKG_SHARPYUV_VERSION})
    else()
      message(WARNING "Unknown WebP component: ${comp}")
    endif()
    if(NOT WebP_VERSION)
      set(WebP_VERSION ${WebP_${comp}_VERSION})
    endif()
  endforeach()
endif()

find_path(WebP_INCLUDE_DIR
  NAMES
    webp/decode.h
  HINTS
    ${PKG_WEBP_INCLUDEDIR}
    ${PKG_WEBP_INCLUDE_DIRS}
)

if("sharpyuv" IN_LIST WebP_FIND_COMPONENTS)
  find_path(WebP_sharpyuv_INCLUDE_DIR
    NAMES
      sharpyuv/sharpyuv.h
    PATH_SUFFIXES
      webp
    HINTS
      ${PKG_SHARPYUV_INCLUDEDIR}
      ${PKG_SHARPYUV_INCLUDE_DIRS}
  )
endif()

if(WebP_USE_STATIC_LIBS)
  set(_WEBP_CMAKE_FIND_LIBRARY_SUFFIXES_BAK ${CMAKE_FIND_LIBRARY_SUFFIXES})
  if(WIN32)
    set(CMAKE_FIND_LIBRARY_SUFFIXES .lib .a ${CMAKE_FIND_LIBRARY_SUFFIXES})
  else()
    set(CMAKE_FIND_LIBRARY_SUFFIXES .a)
  endif()
endif()

foreach(comp ${WebP_FIND_COMPONENTS})
  set(_comp_lib ${comp})
  set(_search_paths)
  if(comp STREQUAL "webp")
    list(APPEND _search_paths ${PKG_WEBP_LIBRARY_DIRS} ${PKG_WEBP_LIBDIR})
  elseif(comp STREQUAL "webpdecoder")
    list(APPEND _search_paths ${PKG_WEBPDECODER_LIBRARY_DIRS} ${PKG_WEBPDECODER_LIBDIR})
  elseif(comp STREQUAL "webpdemux")
    list(APPEND _search_paths ${PKG_WEBPDEMUX_LIBRARY_DIRS} ${PKG_WEBPDEMUX_LIBDIR})
  elseif(comp STREQUAL "libwebpmux")
    set(_comp_lib "webpmux")
    list(APPEND _search_paths ${PKG_WEBPMUX_LIBRARY_DIRS} ${PKG_WEBPMUX_LIBDIR})
  elseif(comp STREQUAL "sharpyuv")
    list(APPEND _search_paths ${PKG_SHARPYUV_LIBRARY_DIRS} ${PKG_SHARPYUV_LIBDIR})
  endif()
  list(APPEND _search_paths ${PKG_WEBP_LIBRARY_DIRS} ${PKG_WEBP_LIBDIR})
  find_library(WebP_${comp}_LIBRARY
    NAMES
      ${_comp_lib}
    HINTS
      ${_search_paths}
  )
  unset(_comp_lib)
  unset(_search_paths)
endforeach()

if(WebP_USE_STATIC_LIBS)
  set(CMAKE_FIND_LIBRARY_SUFFIXES ${_WEBP_CMAKE_FIND_LIBRARY_SUFFIXES_BAK})
  unset(_WEBP_CMAKE_FIND_LIBRARY_SUFFIXES_BAK)
endif()

if(WebP_INCLUDE_DIR AND NOT WebP_VERSION)
  # TODO: Get WebP version if pkg-config not found
  # We can't call WebPGetDecoderVersion() to get library version when using cross compilation
endif()

# Variables WebP_${comp}_FOUND are automatically populated in
#  the find_package_handle_standard_args() function starting with CMake 3.17.
# However, we still need to verify it, since in our case the verification is non-trivial.

foreach(comp ${WebP_FIND_COMPONENTS})
  if(comp STREQUAL "webp")
    if(WebP_webp_LIBRARY AND WebP_INCLUDE_DIR)
      set(WebP_${comp}_FOUND TRUE)
    else()
      set(WebP_${comp}_FOUND FALSE)
    endif()
  elseif(comp STREQUAL "webpdecoder")
    if(WebP_webpdecoder_LIBRARY AND WebP_INCLUDE_DIR)
      set(WebP_${comp}_FOUND TRUE)
    else()
      set(WebP_${comp}_FOUND FALSE)
    endif()
  elseif(comp STREQUAL "webpdemux")
    # webpdemux depends on the core webp library
    if(WebP_webp_LIBRARY AND WebP_webpdemux_LIBRARY AND WebP_INCLUDE_DIR)
      set(WebP_${comp}_FOUND TRUE)
    else()
      set(WebP_${comp}_FOUND FALSE)
    endif()
  elseif(comp STREQUAL "libwebpmux")
    # webpmux depends on the core webp library
    if(WebP_webp_LIBRARY AND WebP_libwebpmux_LIBRARY AND WebP_INCLUDE_DIR)
      set(WebP_${comp}_FOUND TRUE)
    else()
      set(WebP_${comp}_FOUND FALSE)
    endif()
  elseif(comp STREQUAL "sharpyuv")
    if(WebP_sharpyuv_LIBRARY AND WebP_sharpyuv_INCLUDE_DIR)
      set(WebP_${comp}_FOUND TRUE)
    else()
      set(WebP_${comp}_FOUND FALSE)
    endif()
  else()
    set(WebP_${comp}_FOUND FALSE)
    message(WARNING "Unknown WebP component: ${comp}")
  endif()
endforeach()

include(FindPackageHandleStandardArgs)
if(NOT WebP_VERSION)
  find_package_handle_standard_args(WebP
    FOUND_VAR
      WebP_FOUND
    REQUIRED_VARS
      WebP_INCLUDE_DIR
    HANDLE_COMPONENTS
  )
else()
  find_package_handle_standard_args(WebP
    FOUND_VAR
      WebP_FOUND
    REQUIRED_VARS
      WebP_INCLUDE_DIR
    VERSION_VAR
      WebP_VERSION
    HANDLE_COMPONENTS
  )
endif()

if(WebP_FOUND)
  if(WebP_webp_FOUND AND NOT TARGET WebP::webp)
    if(TARGET PkgConfig::PKG_WEBP)
      # Link with PkgConfig target
      add_library(WebP::webp INTERFACE IMPORTED)
      target_include_directories(WebP::webp INTERFACE "${WebP_INCLUDE_DIR}")
      target_link_libraries(WebP::webp INTERFACE PkgConfig::PKG_WEBP)
    else()
      # Fallback
      add_library(WebP::webp UNKNOWN IMPORTED)
      set_target_properties(WebP::webp PROPERTIES
        IMPORTED_LOCATION "${WebP_webp_LIBRARY}"
        INTERFACE_COMPILE_OPTIONS "${WebP_webp_COMPILE_OPTIONS}"
        INTERFACE_INCLUDE_DIRECTORIES "${WebP_INCLUDE_DIR}"
      )
    endif()
  endif()

  if(WebP_webpdecoder_FOUND AND NOT TARGET WebP::webpdecoder)
    if(TARGET PkgConfig::PKG_WEBPDECODER)
      # Link with PkgConfig target
      add_library(WebP::webpdecoder INTERFACE IMPORTED)
      target_include_directories(WebP::webpdecoder INTERFACE "${WebP_INCLUDE_DIR}")
      target_link_libraries(WebP::webpdecoder INTERFACE PkgConfig::PKG_WEBPDECODER)
    else()
      # Fallback
      add_library(WebP::webpdecoder UNKNOWN IMPORTED)
      set_target_properties(WebP::webpdecoder PROPERTIES
        IMPORTED_LOCATION "${WebP_webpdecoder_LIBRARY}"
        INTERFACE_COMPILE_OPTIONS "${WebP_webpdecoder_COMPILE_OPTIONS}"
        INTERFACE_INCLUDE_DIRECTORIES "${WebP_INCLUDE_DIR}"
      )
    endif()
  endif()

  if(WebP_webpdemux_FOUND AND NOT TARGET WebP::webpdemux)
    if(TARGET PkgConfig::PKG_WEBPDEMUX)
      # Link with PkgConfig target
      add_library(WebP::webpdemux INTERFACE IMPORTED)
      target_include_directories(WebP::webpdemux INTERFACE "${WebP_INCLUDE_DIR}")
      target_link_libraries(WebP::webpdemux INTERFACE PkgConfig::PKG_WEBPDEMUX)
    else()
      # Fallback
      add_library(WebP::webpdemux UNKNOWN IMPORTED)
      set_target_properties(WebP::webpdemux PROPERTIES
        IMPORTED_LOCATION "${WebP_webpdemux_LIBRARY}"
        INTERFACE_COMPILE_OPTIONS "${WebP_webpdemux_COMPILE_OPTIONS}"
        INTERFACE_INCLUDE_DIRECTORIES "${WebP_INCLUDE_DIR}"
        INTERFACE_LINK_LIBRARIES "WebP::webp"
      )
    endif()
  endif()

  if(WebP_libwebpmux_FOUND AND NOT TARGET WebP::libwebpmux)
    if(TARGET PkgConfig::PKG_WEBPMUX)
      # Link with PkgConfig target
      add_library(WebP::libwebpmux INTERFACE IMPORTED)
      target_include_directories(WebP::libwebpmux INTERFACE "${WebP_INCLUDE_DIR}")
      target_link_libraries(WebP::libwebpmux INTERFACE PkgConfig::PKG_WEBPMUX)
    else()
      # Fallback
      add_library(WebP::libwebpmux UNKNOWN IMPORTED)
      set_target_properties(WebP::libwebpmux PROPERTIES
        IMPORTED_LOCATION "${WebP_libwebpmux_LIBRARY}"
        INTERFACE_COMPILE_OPTIONS "${WebP_libwebpmux_COMPILE_OPTIONS}"
        INTERFACE_INCLUDE_DIRECTORIES "${WebP_INCLUDE_DIR}"
        INTERFACE_LINK_LIBRARIES "WebP::webp"
      )
    endif()
  endif()

  if(WebP_sharpyuv_FOUND AND NOT TARGET WebP::sharpyuv)
    if(TARGET PkgConfig::PKG_SHARPYUV)
      # Link with PkgConfig target
      add_library(WebP::sharpyuv INTERFACE IMPORTED)
      target_include_directories(WebP::sharpyuv INTERFACE "${WebP_sharpyuv_INCLUDE_DIR}")
      target_link_libraries(WebP::sharpyuv INTERFACE PkgConfig::PKG_SHARPYUV)
    else()
      # Fallback
      add_library(WebP::sharpyuv UNKNOWN IMPORTED)
      set_target_properties(WebP::sharpyuv PROPERTIES
        IMPORTED_LOCATION "${WebP_sharpyuv_LIBRARY}"
        INTERFACE_COMPILE_OPTIONS "${WebP_sharpyuv_COMPILE_OPTIONS}"
        INTERFACE_INCLUDE_DIRECTORIES "${WebP_sharpyuv_INCLUDE_DIR}"
      )
    endif()
  endif()
endif()

mark_as_advanced(
  WebP_INCLUDE_DIR
  WebP_sharpyuv_INCLUDE_DIR
  WebP_webp_LIBRARY
  WebP_webpdecoder_LIBRARY
  WebP_webpdemux_LIBRARY
  WebP_libwebpmux_LIBRARY
  WebP_sharpyuv_LIBRARY
)

if(WebP_FOUND)
  set(WebP_INCLUDE_DIRS ${WebP_INCLUDE_DIR})
  set(WebP_LIBRARIES)
  foreach(comp ${WebP_FIND_COMPONENTS})
    if (WebP_${comp}_FOUND)
      list(APPEND WebP_LIBRARIES ${WebP_${comp}_LIBRARY})
      if(comp STREQUAL "sharpyuv")
        list(APPEND WebP_INCLUDE_DIRS ${WebP_sharpyuv_INCLUDE_DIR})
      endif()
    endif()
  endforeach()
endif()
