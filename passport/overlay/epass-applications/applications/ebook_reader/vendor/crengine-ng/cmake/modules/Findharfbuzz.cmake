# Find HarfBuzz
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
# harfbuzz::harfbuzz
#
#   Result Variables:
#
# harfbuzz_FOUND
# Boolean indicating whether the (requested version of) HarfBuzz library was found.
#
# harfbuzz_VERSION
# The version of the HarfBuzz library found.
#
# harfbuzz_INCLUDE_DIRS
# Include directories needed to use HarfBuzz library.
#
# harfbuzz_LIBRARIES
# Libraries needed for linking to use HarfBuzz.
#
#   Hints
#
# This module accepts the following variables:
#
# harfbuzz_USE_STATIC_LIBS
# Set this variable to ON before calling find_package(harfbuzz) to look for
# static libraries.  Default is OFF.


find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
  pkg_check_modules(PKG_HARFBUZZ QUIET IMPORTED_TARGET harfbuzz)
  set(harfbuzz_COMPILE_OPTIONS ${PKG_HARFBUZZ_CFLAGS_OTHER})
  set(harfbuzz_VERSION ${PKG_HARFBUZZ_VERSION})
endif()

find_path(harfbuzz_INCLUDE_DIR
  NAMES
    hb.h
  PATH_SUFFIXES
    harfbuzz
  HINTS
    ${PKG_HARFBUZZ_INCLUDEDIR}
    ${PKG_HARFBUZZ_INCLUDE_DIRS}
)

if(harfbuzz_USE_STATIC_LIBS)
  set(_HARFBUZZ_CMAKE_FIND_LIBRARY_SUFFIXES_BAK ${CMAKE_FIND_LIBRARY_SUFFIXES})
  if(WIN32)
    set(CMAKE_FIND_LIBRARY_SUFFIXES .lib .a ${CMAKE_FIND_LIBRARY_SUFFIXES})
  else()
    set(CMAKE_FIND_LIBRARY_SUFFIXES .a)
  endif()
endif()

find_library(harfbuzz_LIBRARY
  NAMES
      harfbuzz
  HINTS
    ${PKG_HARFBUZZ_LIBDIR}
    ${PKG_HARFBUZZ_LIBRARY_DIRS}
)

if(harfbuzz_USE_STATIC_LIBS)
  set(CMAKE_FIND_LIBRARY_SUFFIXES ${_HARFBUZZ_CMAKE_FIND_LIBRARY_SUFFIXES_BAK})
  unset(_HARFBUZZ_CMAKE_FIND_LIBRARY_SUFFIXES_BAK)
endif()

if (harfbuzz_INCLUDE_DIR AND NOT harfbuzz_VERSION)
  set(_hb_version_header)
  if(EXISTS "${harfbuzz_INCLUDE_DIR}/hb-version.h")
    set(_hb_version_header "${harfbuzz_INCLUDE_DIR}/hb-version.h")
  elseif(EXISTS "${harfbuzz_INCLUDE_DIR}/harfbuzz/hb-version.h")
    set(_hb_version_header "${harfbuzz_INCLUDE_DIR}/harfbuzz/hb-version.h")
  endif()

  if(_hb_version_header)
    file(STRINGS "${_hb_version_header}"
      _HARFBUZZ_VERSION_MAJOR REGEX "^#define HB_VERSION_MAJOR")
    string(REGEX REPLACE "^#define HB_VERSION_MAJOR[ \t]+([0-9]+)" "\\1"
      HARFBUZZ_VERSION_MAJOR "${_HARFBUZZ_VERSION_MAJOR}")
    file(STRINGS "${_hb_version_header}"
      _HARFBUZZ_VERSION_MINOR REGEX "^#define HB_VERSION_MINOR")
    string(REGEX REPLACE "^#define HB_VERSION_MINOR[ \t]+([0-9]+)" "\\1"
      HARFBUZZ_VERSION_MINOR "${_HARFBUZZ_VERSION_MINOR}")
    file(STRINGS "${_hb_version_header}"
      _HARFBUZZ_VERSION_MICRO REGEX "^#define HB_VERSION_MICRO")
    string(REGEX REPLACE "^#define HB_VERSION_MICRO[ \t]+([0-9]+)" "\\1"
      HARFBUZZ_VERSION_MICRO "${_HARFBUZZ_VERSION_MICRO}")
    # Validate version string
    if(HARFBUZZ_VERSION_MAJOR MATCHES "^[0-9]+$" AND HARFBUZZ_VERSION_MINOR MATCHES "^[0-9]+$" AND HARFBUZZ_VERSION_MICRO MATCHES "^[0-9]+$")
      set(harfbuzz_VERSION ${HARFBUZZ_VERSION_MAJOR}.${HARFBUZZ_VERSION_MINOR}.${HARFBUZZ_VERSION_MICRO})
      if (NOT harfbuzz_VERSION VERSION_GREATER_EQUAL "0.0.0")
        message(WARNING "Invalid version ${harfbuzz_VERSION}")
        unset(harfbuzz_VERSION)
      endif()
    endif()
  endif()
  unset(_hb_version_header)
endif()

include(FindPackageHandleStandardArgs)
if(NOT harfbuzz_VERSION)
  find_package_handle_standard_args(harfbuzz
    FOUND_VAR
      harfbuzz_FOUND
    REQUIRED_VARS
      harfbuzz_LIBRARY
      harfbuzz_INCLUDE_DIR
  )
else()
  find_package_handle_standard_args(harfbuzz
    FOUND_VAR
      harfbuzz_FOUND
    REQUIRED_VARS
      harfbuzz_LIBRARY
      harfbuzz_INCLUDE_DIR
    VERSION_VAR
      harfbuzz_VERSION
  )
endif()

if(harfbuzz_FOUND AND NOT TARGET harfbuzz::harfbuzz)
  if (TARGET PkgConfig::PKG_HARFBUZZ)
    # Link with PkgConfig target
    add_library(harfbuzz::harfbuzz INTERFACE IMPORTED)
    target_include_directories(harfbuzz::harfbuzz INTERFACE ${harfbuzz_INCLUDE_DIR})
    target_link_libraries(harfbuzz::harfbuzz INTERFACE PkgConfig::PKG_HARFBUZZ)
  else()
    # Fallback
    add_library(harfbuzz::harfbuzz UNKNOWN IMPORTED)
    set_target_properties(harfbuzz::harfbuzz PROPERTIES
      IMPORTED_LOCATION "${harfbuzz_LIBRARY}"
      INTERFACE_COMPILE_OPTIONS "${harfbuzz_COMPILE_OPTIONS}"
      INTERFACE_INCLUDE_DIRECTORIES "${harfbuzz_INCLUDE_DIR}"
    )
  endif()
endif()

if(harfbuzz_FOUND)
  set(harfbuzz_LIBRARIES ${harfbuzz_LIBRARY})
  set(harfbuzz_INCLUDE_DIRS ${harfbuzz_INCLUDE_DIR})
endif()
