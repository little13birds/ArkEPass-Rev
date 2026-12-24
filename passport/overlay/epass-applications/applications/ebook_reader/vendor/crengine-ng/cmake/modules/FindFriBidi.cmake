# Find FriBidi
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
# FriBidi::FriBidi
#
#   Result Variables:
#
# FriBidi_FOUND
# Boolean indicating whether the (requested version of) FriBidi library was found.
#
# FriBidi_VERSION
# The version of the FriBidi library found.
#
# FriBidi_INCLUDE_DIRS
# Include directories needed to use FriBidi library.
#
# FriBidi_LIBRARIES
# Libraries needed for linking to use FriBidi.
#
#   Hints
#
# This module accepts the following variables:
#
# FriBidi_USE_STATIC_LIBS
# Set this variable to ON before calling find_package(FriBidi) to look for
# static libraries.  Default is OFF.


find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
  pkg_check_modules(PKG_FRIBIDI QUIET IMPORTED_TARGET fribidi)
  set(FriBidi_COMPILE_OPTIONS ${PKG_FRIBIDI_CFLAGS_OTHER})
  set(FriBidi_VERSION ${PKG_FRIBIDI_VERSION})
endif()

find_path(FriBidi_INCLUDE_DIR
  NAMES
    fribidi/fribidi.h
  HINTS
    ${PKG_FRIBIDI_INCLUDEDIR}
    ${PKG_FRIBIDI_INCLUDE_DIRS}
)

if(FriBidi_USE_STATIC_LIBS)
  set(_FRIBIDI_CMAKE_FIND_LIBRARY_SUFFIXES_BAK ${CMAKE_FIND_LIBRARY_SUFFIXES})
  if(WIN32)
    set(CMAKE_FIND_LIBRARY_SUFFIXES .lib .a ${CMAKE_FIND_LIBRARY_SUFFIXES})
  else()
    set(CMAKE_FIND_LIBRARY_SUFFIXES .a)
  endif()
endif()

find_library(FriBidi_LIBRARY
  NAMES
    fribidi
  HINTS
    ${PKG_FRIBIDI_LIBDIR}
    ${PKG_FRIBIDI_LIBRARY_DIRS}
)

if(FriBidi_USE_STATIC_LIBS)
  set(CMAKE_FIND_LIBRARY_SUFFIXES ${_FRIBIDI_CMAKE_FIND_LIBRARY_SUFFIXES_BAK})
  unset(_FRIBIDI_CMAKE_FIND_LIBRARY_SUFFIXES_BAK)
endif()

if (FriBidi_INCLUDE_DIR AND NOT FriBidi_VERSION)
  if(EXISTS "${FriBidi_INCLUDE_DIR}/fribidi/fribidi-config.h")
    file(STRINGS "${FriBidi_INCLUDE_DIR}/fribidi/fribidi-config.h"
      _FRIBIDI_VERSION_MAJOR REGEX "^#define FRIBIDI_MAJOR_VERSION")
    string(REGEX REPLACE "^#define FRIBIDI_MAJOR_VERSION[ \t]+([0-9]+)" "\\1"
      FRIBIDI_VERSION_MAJOR "${_FRIBIDI_VERSION_MAJOR}")
    file(STRINGS "${FriBidi_INCLUDE_DIR}/fribidi/fribidi-config.h"
      _FRIBIDI_VERSION_MINOR REGEX "^#define FRIBIDI_MINOR_VERSION")
    string(REGEX REPLACE "^#define FRIBIDI_MINOR_VERSION[ \t]+([0-9]+)" "\\1"
      FRIBIDI_VERSION_MINOR "${_FRIBIDI_VERSION_MINOR}")
    file(STRINGS "${FriBidi_INCLUDE_DIR}/fribidi/fribidi-config.h"
      _FRIBIDI_VERSION_MICRO REGEX "^#define FRIBIDI_MICRO_VERSION")
    string(REGEX REPLACE "^#define FRIBIDI_MICRO_VERSION[ \t]+([0-9]+)" "\\1"
      FRIBIDI_VERSION_MICRO "${_FRIBIDI_VERSION_MICRO}")
    if(FRIBIDI_VERSION_MAJOR MATCHES "^[0-9]+$" AND FRIBIDI_VERSION_MINOR MATCHES "^[0-9]+$" AND FRIBIDI_VERSION_MICRO MATCHES "^[0-9]+$")
      set(FriBidi_VERSION ${FRIBIDI_VERSION_MAJOR}.${FRIBIDI_VERSION_MINOR}.${FRIBIDI_VERSION_MICRO})
      # Validate version string
      if (NOT FriBidi_VERSION VERSION_GREATER_EQUAL "0.0.0")
        message(WARNING "Invalid version ${FriBidi_VERSION}")
        unset(FriBidi_VERSION)
      endif()
    endif()
  endif()
endif()

include(FindPackageHandleStandardArgs)
if(NOT FriBidi_VERSION)
  find_package_handle_standard_args(FriBidi
    FOUND_VAR
      FriBidi_FOUND
    REQUIRED_VARS
      FriBidi_LIBRARY
      FriBidi_INCLUDE_DIR
  )
else()
  find_package_handle_standard_args(FriBidi
    FOUND_VAR
      FriBidi_FOUND
    REQUIRED_VARS
      FriBidi_LIBRARY
      FriBidi_INCLUDE_DIR
    VERSION_VAR
      FriBidi_VERSION
  )
endif()

if(FriBidi_FOUND AND NOT TARGET FriBidi::FriBidi)
  if(TARGET PkgConfig::PKG_FRIBIDI)
    # Link with PkgConfig target
    add_library(FriBidi::FriBidi INTERFACE IMPORTED)
    target_include_directories(FriBidi::FriBidi INTERFACE "${FriBidi_INCLUDE_DIR}")
    target_link_libraries(FriBidi::FriBidi INTERFACE PkgConfig::PKG_FRIBIDI)
  else()
    # Fallback
    add_library(FriBidi::FriBidi UNKNOWN IMPORTED)
    set_target_properties(FriBidi::FriBidi PROPERTIES
      IMPORTED_LOCATION "${FriBidi_LIBRARY}"
      INTERFACE_COMPILE_OPTIONS "${FriBidi_COMPILE_OPTIONS}"
      INTERFACE_INCLUDE_DIRECTORIES "${FriBidi_INCLUDE_DIR}"
    )
  endif()
endif()

mark_as_advanced(FriBidi_LIBRARY FriBidi_INCLUDE_DIR)

if(FriBidi_FOUND)
  set(FriBidi_LIBRARIES ${FriBidi_LIBRARY})
  set(FriBidi_INCLUDE_DIRS ${FriBidi_INCLUDE_DIR})
endif()
