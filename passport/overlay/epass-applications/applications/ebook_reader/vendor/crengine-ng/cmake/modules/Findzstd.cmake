# Find zstd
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
#   This module provides the following Imported Targets
# zstd::libzstd_static  (only if static found)
# zstd::libzstd_shared  (only if shared found)
# zstd::libzstd         (=zstd::libzstd_static)
#
#   Result Variables:
#
# zstd_FOUND
# Boolean indicating whether the (requested version of) zstd library was found.
#
# zstd_VERSION
# The version of the zstd library found.
#
# zstd_INCLUDE_DIRS
# Include directories needed to use zstd library.
#
# zstd_LIBRARIES
# Libraries needed for linking to use zstd (shared if found otherwise static).
#
# zstd_STATIC_LIBRARIES
# Libraries needed for linking to use static zstd.
#
# zstd_SHARED_LIBRARIES
# Libraries needed for linking to use shared zstd.


find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
  pkg_check_modules(PKG_ZSTD QUIET IMPORTED_TARGET libzstd)
  set(zstd_COMPILE_OPTIONS ${PKG_ZSTD_CFLAGS_OTHER})
  set(zstd_VERSION ${PKG_ZSTD_VERSION})
endif()

find_path(zstd_INCLUDE_DIR
  NAMES
    zstd.h
  HINTS
    ${PKG_ZSTD_INCLUDEDIR}
    ${PKG_ZSTD_INCLUDE_DIRS}
)

set(_ZSTD_NAMES zstd)
set(_ZSTD_CMAKE_FIND_LIBRARY_SUFFIXES_BAK ${CMAKE_FIND_LIBRARY_SUFFIXES})
if(WIN32)
  set(CMAKE_FIND_LIBRARY_SUFFIXES .lib .a ${CMAKE_FIND_LIBRARY_SUFFIXES})
  list(INSERT _ZSTD_NAMES 0 zstd_static)
else()
  set(CMAKE_FIND_LIBRARY_SUFFIXES .a)
endif()

find_library(zstd_STATIC_LIBRARY
  NAMES
    ${_ZSTD_NAMES}
  HINTS
    ${PKG_ZSTD_LIBDIR}
    ${PKG_ZSTD_LIBRARY_DIRS}
)
unset(_ZSTD_NAMES)

if(WIN32)
  set(CMAKE_FIND_LIBRARY_SUFFIXES .lib .dll.a ${CMAKE_FIND_LIBRARY_SUFFIXES})
elseif(APPLE)
  set(CMAKE_FIND_LIBRARY_SUFFIXES .dylib)
else()
  set(CMAKE_FIND_LIBRARY_SUFFIXES .so)
endif()

find_library(zstd_SHARED_LIBRARY
  NAMES
    zstd
  HINTS
    ${PKG_ZSTD_LIBDIR}
    ${PKG_ZSTD_LIBRARY_DIRS}
)

if(zstd_SHARED_LIBRARY)
  set(zstd_LIBRARY ${zstd_SHARED_LIBRARY})
elseif(zstd_STATIC_LIBRARY)
  set(zstd_LIBRARY ${zstd_STATIC_LIBRARY})
endif()

set(CMAKE_FIND_LIBRARY_SUFFIXES ${_ZSTD_CMAKE_FIND_LIBRARY_SUFFIXES_BAK})
unset(_ZSTD_CMAKE_FIND_LIBRARY_SUFFIXES_BAK)

if (zstd_INCLUDE_DIR AND NOT zstd_VERSION)
  if(EXISTS "${zstd_INCLUDE_DIR}/zstd.h")
    file(STRINGS "${zstd_INCLUDE_DIR}/zstd.h"
      _ZSTD_VERSION_MAJOR REGEX "^#define ZSTD_VERSION_MAJOR")
    string(REGEX REPLACE "^#define ZSTD_VERSION_MAJOR[ \t]+([0-9]+).*" "\\1"
      ZSTD_VERSION_MAJOR "${_ZSTD_VERSION_MAJOR}")
    file(STRINGS "${zstd_INCLUDE_DIR}/zstd.h"
      _ZSTD_VERSION_MINOR REGEX "^#define ZSTD_VERSION_MINOR")
    string(REGEX REPLACE "^#define ZSTD_VERSION_MINOR[ \t]+([0-9]+).*" "\\1"
      ZSTD_VERSION_MINOR "${_ZSTD_VERSION_MINOR}")
    file(STRINGS "${zstd_INCLUDE_DIR}/zstd.h"
      _ZSTD_VERSION_RELEASE REGEX "^#define ZSTD_VERSION_RELEASE")
    string(REGEX REPLACE "^#define ZSTD_VERSION_RELEASE[ \t]+([0-9]+).*" "\\1"
      ZSTD_VERSION_RELEASE "${_ZSTD_VERSION_RELEASE}")
    if(ZSTD_VERSION_MAJOR MATCHES "^[0-9]+$" AND ZSTD_VERSION_MINOR MATCHES "^[0-9]+$" AND ZSTD_VERSION_RELEASE MATCHES "^[0-9]+$")
      set(zstd_VERSION ${ZSTD_VERSION_MAJOR}.${ZSTD_VERSION_MINOR}.${ZSTD_VERSION_RELEASE})
      # Validate version string
      if (NOT zstd_VERSION VERSION_GREATER_EQUAL "0.0.0")
        message(WARNING "Invalid version ${zstd_VERSION}")
        unset(zstd_VERSION)
      endif()
    endif()
  endif()
endif()

include(FindPackageHandleStandardArgs)
if(NOT zstd_VERSION)
  find_package_handle_standard_args(zstd
    FOUND_VAR
      zstd_FOUND
    REQUIRED_VARS
      zstd_LIBRARY
      zstd_INCLUDE_DIR
  )
else()
  find_package_handle_standard_args(zstd
    FOUND_VAR
      zstd_FOUND
    REQUIRED_VARS
      zstd_LIBRARY
      zstd_INCLUDE_DIR
    VERSION_VAR
      zstd_VERSION
  )
endif()

if (zstd_FOUND)
  if(zstd_SHARED_LIBRARY AND NOT TARGET zstd::libzstd_shared)
    if(TARGET PkgConfig::PKG_ZSTD)
      # Link with PkgConfig target
      add_library(zstd::libzstd_shared INTERFACE IMPORTED)
      target_include_directories(zstd::libzstd_shared INTERFACE "${zstd_INCLUDE_DIR}")
      target_link_libraries(zstd::libzstd_shared INTERFACE PkgConfig::PKG_ZSTD)
    else()
      # Fallback
      add_library(zstd::libzstd_shared SHARED IMPORTED)
      set_target_properties(zstd::libzstd_shared PROPERTIES
        IMPORTED_LOCATION "${zstd_SHARED_LIBRARY}"
        INTERFACE_COMPILE_OPTIONS "${zstd_COMPILE_OPTIONS}"
        INTERFACE_INCLUDE_DIRECTORIES "${zstd_INCLUDE_DIR}"
      )
    endif()
  endif()
  if(zstd_STATIC_LIBRARY AND NOT TARGET zstd::libzstd_static)
    add_library(zstd::libzstd_static STATIC IMPORTED)
    set_target_properties(zstd::libzstd_static PROPERTIES
      IMPORTED_LOCATION "${zstd_STATIC_LIBRARY}"
      INTERFACE_COMPILE_OPTIONS "${zstd_COMPILE_OPTIONS}"
      INTERFACE_INCLUDE_DIRECTORIES "${zstd_INCLUDE_DIR}"
    )
    add_library(zstd::libzstd INTERFACE IMPORTED)
    target_include_directories(zstd::libzstd INTERFACE "${zstd_INCLUDE_DIR}")
    target_link_libraries(zstd::libzstd INTERFACE zstd::libzstd_static)
  endif()
endif()

mark_as_advanced(zstd_LIBRARY zstd_STATIC_LIBRARY zstd_SHARED_LIBRARY zstd_INCLUDE_DIR)

if(zstd_FOUND)
  set(zstd_LIBRARIES ${zstd_LIBRARY})
  set(zstd_INCLUDE_DIRS ${zstd_INCLUDE_DIR})
endif()
