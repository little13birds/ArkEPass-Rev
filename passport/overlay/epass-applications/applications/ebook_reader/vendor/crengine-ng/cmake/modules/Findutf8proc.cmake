# Find utf8proc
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
# utf8proc::utf8proc
#
#   Result Variables:
#
# utf8proc_FOUND
# Boolean indicating whether the (requested version of) utf8proc library was found.
#
# utf8proc_VERSION
# The version of the utf8proc library found.
#
# utf8proc_INCLUDE_DIRS
# Include directories needed to use utf8proc library.
#
# utf8proc_LIBRARIES
# Libraries needed for linking to use utf8proc.
#
#   Hints
#
# This module accepts the following variables:
#
# utf8proc_USE_STATIC_LIBS
# Set this variable to ON before calling find_package(utf8proc) to look for
# static libraries.  Default is OFF.


find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
  pkg_check_modules(PKG_UTF8PROC QUIET IMPORTED_TARGET libutf8proc)
  set(utf8proc_COMPILE_OPTIONS ${PKG_UTF8PROC_CFLAGS_OTHER})
  set(utf8proc_VERSION ${PKG_UTF8PROC_VERSION})
endif()

find_path(utf8proc_INCLUDE_DIR
  NAMES
    utf8proc.h
  HINTS
    ${PKG_UTF8PROC_INCLUDEDIR}
    ${PKG_UTF8PROC_INCLUDE_DIRS}
)

if(utf8proc_USE_STATIC_LIBS)
  set(_UTF8PROC_CMAKE_FIND_LIBRARY_SUFFIXES_BAK ${CMAKE_FIND_LIBRARY_SUFFIXES})
  if(WIN32)
    set(CMAKE_FIND_LIBRARY_SUFFIXES .lib .a ${CMAKE_FIND_LIBRARY_SUFFIXES})
  else()
    set(CMAKE_FIND_LIBRARY_SUFFIXES .a)
  endif()
endif()

find_library(utf8proc_LIBRARY
  NAMES
    utf8proc
  HINTS
    ${PKG_UTF8PROC_LIBDIR}
    ${PKG_UTF8PROC_LIBRARY_DIRS}
)

if(utf8proc_USE_STATIC_LIBS)
  set(CMAKE_FIND_LIBRARY_SUFFIXES ${_UTF8PROC_CMAKE_FIND_LIBRARY_SUFFIXES_BAK})
  unset(_UTF8PROC_CMAKE_FIND_LIBRARY_SUFFIXES_BAK)
endif()

if (utf8proc_INCLUDE_DIR AND NOT utf8proc_VERSION)
  if(EXISTS "${utf8proc_INCLUDE_DIR}/utf8proc.h")
    file(STRINGS "${utf8proc_INCLUDE_DIR}/utf8proc.h" UTF8PROC_VERSION_MAJOR_LINE REGEX "^#define[ \t]+UTF8PROC_VERSION_MAJOR[ \t]+[0-9]+")
    file(STRINGS "${utf8proc_INCLUDE_DIR}/utf8proc.h" UTF8PROC_VERSION_MINOR_LINE REGEX "^#define[ \t]+UTF8PROC_VERSION_MINOR[ \t]+[0-9]+")
    file(STRINGS "${utf8proc_INCLUDE_DIR}/utf8proc.h" UTF8PROC_VERSION_PATCH_LINE REGEX "^#define[ \t]+UTF8PROC_VERSION_PATCH[ \t]+[0-9]+")
    string(REGEX REPLACE "^#define[ \t]+UTF8PROC_VERSION_MAJOR[ \t]+([0-9]+).*" "\\1" UTF8PROC_VERSION_MAJOR "${UTF8PROC_VERSION_MAJOR_LINE}")
    string(REGEX REPLACE "^#define[ \t]+UTF8PROC_VERSION_MINOR[ \t]+([0-9]+).*" "\\1" UTF8PROC_VERSION_MINOR "${UTF8PROC_VERSION_MINOR_LINE}")
    string(REGEX REPLACE "^#define[ \t]+UTF8PROC_VERSION_PATCH[ \t]+([0-9]+).*$" "\\1" UTF8PROC_VERSION_PATCH "${UTF8PROC_VERSION_PATCH_LINE}")
    if(UTF8PROC_VERSION_MAJOR MATCHES "^[0-9]+$" AND UTF8PROC_VERSION_MINOR MATCHES "^[0-9]+$" AND UTF8PROC_VERSION_PATCH MATCHES "^[0-9]+$")
      set(utf8proc_VERSION ${UTF8PROC_VERSION_MAJOR}.${UTF8PROC_VERSION_MINOR}.${UTF8PROC_VERSION_PATCH})
      # Validate version string
      if (NOT utf8proc_VERSION VERSION_GREATER_EQUAL "0.0.0")
        message(WARNING "Invalid version ${utf8proc_VERSION}")
        unset(utf8proc_VERSION)
      endif()
    endif()
  endif()
endif()

include(FindPackageHandleStandardArgs)
if(NOT utf8proc_VERSION)
  find_package_handle_standard_args(utf8proc
    FOUND_VAR
      utf8proc_FOUND
    REQUIRED_VARS
      utf8proc_LIBRARY
      utf8proc_INCLUDE_DIR
  )
else()
  find_package_handle_standard_args(utf8proc
    FOUND_VAR
      utf8proc_FOUND
    REQUIRED_VARS
      utf8proc_LIBRARY
      utf8proc_INCLUDE_DIR
    VERSION_VAR
      utf8proc_VERSION
  )
endif()

if(utf8proc_FOUND AND NOT TARGET utf8proc::utf8proc)
  if(TARGET PkgConfig::PKG_UTF8PROC)
    # Link with PkgConfig target
    add_library(utf8proc::utf8proc INTERFACE IMPORTED)
    target_include_directories(utf8proc::utf8proc INTERFACE "${utf8proc_INCLUDE_DIR}")
    target_link_libraries(utf8proc::utf8proc INTERFACE PkgConfig::PKG_UTF8PROC)
  else()
    # Fallback
    add_library(utf8proc::utf8proc UNKNOWN IMPORTED)
    set_target_properties(utf8proc::utf8proc PROPERTIES
      IMPORTED_LOCATION "${utf8proc_LIBRARY}"
      INTERFACE_COMPILE_OPTIONS "${utf8proc_COMPILE_OPTIONS}"
      INTERFACE_INCLUDE_DIRECTORIES "${utf8proc_INCLUDE_DIR}"
    )
  endif()
endif()

mark_as_advanced(utf8proc_LIBRARY utf8proc_INCLUDE_DIR)

if(utf8proc_FOUND)
  set(utf8proc_LIBRARIES ${utf8proc_LIBRARY})
  set(utf8proc_INCLUDE_DIRS ${utf8proc_INCLUDE_DIR})
endif()
