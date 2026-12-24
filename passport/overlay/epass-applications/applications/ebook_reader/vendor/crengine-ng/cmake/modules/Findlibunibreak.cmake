# Find libunibreak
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
# libunibreak::libunibreak
#
#   Result Variables:
#
# libunibreak_FOUND
# Boolean indicating whether the (requested version of) libunibreak library was found.
#
# libunibreak_VERSION
# The version of the libunibreak library found.
#
# libunibreak_INCLUDE_DIRS
# Include directories needed to use libunibreak library.
#
# libunibreak_LIBRARIES
# Libraries needed for linking to use libunibreak.
#
#   Hints
#
# This module accepts the following variables:
#
# libunibreak_USE_STATIC_LIBS
# Set this variable to ON before calling find_package(libunibreak) to look for
# static libraries.  Default is OFF.


find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
  pkg_check_modules(PKG_LIBUNIBREAK QUIET IMPORTED_TARGET libunibreak)
  set(libunibreak_COMPILE_OPTIONS ${PKG_LIBUNIBREAK_CFLAGS_OTHER})
  set(libunibreak_VERSION ${PKG_LIBUNIBREAK_VERSION})
endif()

find_path(libunibreak_INCLUDE_DIR
  NAMES
    linebreak.h
  HINTS
    ${PKG_LIBUNIBREAK_INCLUDEDIR}
    ${PKG_LIBUNIBREAK_INCLUDE_DIRS}
)

if(libunibreak_USE_STATIC_LIBS)
  set(_LIBUNIBREAK_CMAKE_FIND_LIBRARY_SUFFIXES_BAK ${CMAKE_FIND_LIBRARY_SUFFIXES})
  if(WIN32)
    set(CMAKE_FIND_LIBRARY_SUFFIXES .lib .a ${CMAKE_FIND_LIBRARY_SUFFIXES})
  else()
    set(CMAKE_FIND_LIBRARY_SUFFIXES .a)
  endif()
endif()

find_library(libunibreak_LIBRARY
  NAMES
    unibreak
  HINTS
    ${PKG_LIBUNIBREAK_LIBDIR}
    ${PKG_LIBUNIBREAK_LIBRARY_DIRS}
)

if(libunibreak_USE_STATIC_LIBS)
  set(CMAKE_FIND_LIBRARY_SUFFIXES ${_LIBUNIBREAK_CMAKE_FIND_LIBRARY_SUFFIXES_BAK})
  unset(_LIBUNIBREAK_CMAKE_FIND_LIBRARY_SUFFIXES_BAK)
endif()

if (libunibreak_INCLUDE_DIR AND NOT libunibreak_VERSION)
  if(EXISTS "${libunibreak_INCLUDE_DIR}/unibreakbase.h")
    file(STRINGS "${libunibreak_INCLUDE_DIR}/unibreakbase.h" _LIBUNIBREAK_VERSION_HEX REGEX "^#define UNIBREAK_VERSION")
    string(REGEX REPLACE ".*(0x[0-9A-F]+).*" "\\1" _LIBUNIBREAK_VERSION_HEX "${_LIBUNIBREAK_VERSION_HEX}")
    if(_LIBUNIBREAK_VERSION_HEX MATCHES "^0x[0-9A-F]+$")
      math(EXPR LIBUNIBREAK_VERSION_MAJOR "${_LIBUNIBREAK_VERSION_HEX} >> 8")
      math(EXPR LIBUNIBREAK_VERSION_MINOR "${_LIBUNIBREAK_VERSION_HEX} & 0xFF")
      set(libunibreak_VERSION ${LIBUNIBREAK_VERSION_MAJOR}.${LIBUNIBREAK_VERSION_MINOR})
      # Validate version string
      if (NOT libunibreak_VERSION VERSION_GREATER_EQUAL "0.0")
        message(WARNING "Invalid version ${libunibreak_VERSION}")
        unset(libunibreak_VERSION)
      endif()
    endif()
  endif()
endif()

include(FindPackageHandleStandardArgs)
if(NOT libunibreak_VERSION)
  find_package_handle_standard_args(libunibreak
    FOUND_VAR
      libunibreak_FOUND
    REQUIRED_VARS
      libunibreak_LIBRARY
      libunibreak_INCLUDE_DIR
  )
else()
  find_package_handle_standard_args(libunibreak
    FOUND_VAR
      libunibreak_FOUND
    REQUIRED_VARS
      libunibreak_LIBRARY
      libunibreak_INCLUDE_DIR
    VERSION_VAR
      libunibreak_VERSION
  )
endif()

if(libunibreak_FOUND AND NOT TARGET libunibreak::libunibreak)
  if (TARGET PkgConfig::PKG_LIBUNIBREAK)
    # Link with PkgConfig target
    add_library(libunibreak::libunibreak INTERFACE IMPORTED)
    target_include_directories(libunibreak::libunibreak INTERFACE "${libunibreak_INCLUDE_DIR}")
    target_link_libraries(libunibreak::libunibreak INTERFACE PkgConfig::PKG_LIBUNIBREAK)
  else()
    # Fallback
    add_library(libunibreak::libunibreak UNKNOWN IMPORTED)
    set_target_properties(libunibreak::libunibreak PROPERTIES
      IMPORTED_LOCATION "${libunibreak_LIBRARY}"
      INTERFACE_COMPILE_OPTIONS "${libunibreak_COMPILE_OPTIONS}"
      INTERFACE_INCLUDE_DIRECTORIES "${libunibreak_INCLUDE_DIR}"
    )
  endif()
endif()

mark_as_advanced(libunibreak_LIBRARY libunibreak_INCLUDE_DIR)

if(libunibreak_FOUND)
  set(libunibreak_LIBRARIES ${libunibreak_LIBRARY})
  set(libunibreak_INCLUDE_DIRS ${libunibreak_INCLUDE_DIR})
endif()
