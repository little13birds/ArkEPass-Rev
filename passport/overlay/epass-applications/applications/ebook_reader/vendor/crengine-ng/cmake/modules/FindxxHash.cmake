# Find xxHash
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
# xxHash::xxhash
#
#   Result Variables:
#
# xxHash_FOUND
# Boolean indicating whether the (requested version of) xxHash library was found.
#
# xxHash_VERSION
# The version of the xxHash library found.
#
# xxHash_INCLUDE_DIRS
# Include directories needed to use xxHash library.
#
# xxHash_LIBRARIES
# Libraries needed for linking to use xxHash.
#
#   Hints
#
# This module accepts the following variables:
#
# xxHash_USE_STATIC_LIBS
# Set this variable to ON before calling find_package(xxHash) to look for
# static libraries.  Default is OFF.


find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
  pkg_check_modules(PKG_XXHASH QUIET IMPORTED_TARGET libxxhash xxhash)
  set(xxHash_COMPILE_OPTIONS ${PKG_XXHASH_CFLAGS_OTHER})
  set(xxHash_VERSION ${PKG_XXHASH_VERSION})
endif()

find_path(xxHash_INCLUDE_DIR
  NAMES
    xxhash.h
  HINTS
    ${PKG_XXHASH_INCLUDEDIR}
    ${PKG_XXHASH_INCLUDE_DIRS}
)

if(xxHash_USE_STATIC_LIBS)
  set(_XXHASH_CMAKE_FIND_LIBRARY_SUFFIXES_BAK ${CMAKE_FIND_LIBRARY_SUFFIXES})
  if(WIN32)
    set(CMAKE_FIND_LIBRARY_SUFFIXES .lib .a ${CMAKE_FIND_LIBRARY_SUFFIXES})
  else()
    set(CMAKE_FIND_LIBRARY_SUFFIXES .a)
  endif()
endif()

find_library(xxHash_LIBRARY
  NAMES
    xxhash
  HINTS
    ${PKG_XXHASH_LIBDIR}
    ${PKG_XXHASH_LIBRARY_DIRS}
)

if(xxHash_USE_STATIC_LIBS)
  set(CMAKE_FIND_LIBRARY_SUFFIXES ${_XXHASH_CMAKE_FIND_LIBRARY_SUFFIXES_BAK})
  unset(_XXHASH_CMAKE_FIND_LIBRARY_SUFFIXES_BAK)
endif()

if(xxHash_INCLUDE_DIR AND NOT xxHash_VERSION)
  if(EXISTS "${xxHash_INCLUDE_DIR}/xxhash.h")
    file(STRINGS "${xxHash_INCLUDE_DIR}/xxhash.h" XXHASH_VERSION_MAJOR_LINE REGEX "^#define[ \t]+XXH_VERSION_MAJOR[ \t]+[0-9]+.*")
    file(STRINGS "${xxHash_INCLUDE_DIR}/xxhash.h" XXHASH_VERSION_MINOR_LINE REGEX "^#define[ \t]+XXH_VERSION_MINOR[ \t]+[0-9]+.*")
    file(STRINGS "${xxHash_INCLUDE_DIR}/xxhash.h" XXHASH_VERSION_RELEASE_LINE REGEX "^#define[ \t]+XXH_VERSION_RELEASE[ \t]+[0-9]+.*")
    string(REGEX REPLACE "^#define[ \t]+XXH_VERSION_MAJOR[ \t]+([0-9]+).*" "\\1" XXHASH_VERSION_MAJOR "${XXHASH_VERSION_MAJOR_LINE}")
    string(REGEX REPLACE "^#define[ \t]+XXH_VERSION_MINOR[ \t]+([0-9]+).*" "\\1" XXHASH_VERSION_MINOR "${XXHASH_VERSION_MINOR_LINE}")
    string(REGEX REPLACE "^#define[ \t]+XXH_VERSION_RELEASE[ \t]+([0-9]+).*" "\\1" XXHASH_VERSION_RELEASE "${XXHASH_VERSION_RELEASE_LINE}")
    if(XXHASH_VERSION_MAJOR MATCHES "^[0-9]+$" AND XXHASH_VERSION_MINOR MATCHES "^[0-9]+$" AND XXHASH_VERSION_RELEASE MATCHES "^[0-9]+$")
      set(xxHash_VERSION ${XXHASH_VERSION_MAJOR}.${XXHASH_VERSION_MINOR}.${XXHASH_VERSION_RELEASE})
      # Validate version string
      if (NOT xxHash_VERSION VERSION_GREATER_EQUAL "0.0.0")
        message(WARNING "Invalid version ${xxHash_VERSION}")
        unset(xxHash_VERSION)
      endif()
    endif()
  endif()
endif()

include(FindPackageHandleStandardArgs)
if(NOT xxHash_VERSION)
  find_package_handle_standard_args(xxHash
    FOUND_VAR
      xxHash_FOUND
    REQUIRED_VARS
      xxHash_LIBRARY
      xxHash_INCLUDE_DIR
  )
else()
  find_package_handle_standard_args(xxHash
    FOUND_VAR
      xxHash_FOUND
    REQUIRED_VARS
      xxHash_LIBRARY
      xxHash_INCLUDE_DIR
    VERSION_VAR
      xxHash_VERSION
  )
endif()

if(xxHash_FOUND AND NOT TARGET xxHash::xxhash)
  if (TARGET PkgConfig::PKG_XXHASH)
    # Link with PkgConfig target
    add_library(xxHash::xxhash INTERFACE IMPORTED)
    target_include_directories(xxHash::xxhash INTERFACE "${xxHash_INCLUDE_DIR}")
    target_link_libraries(xxHash::xxhash INTERFACE PkgConfig::PKG_XXHASH)
  else()
    # Fallback
    add_library(xxHash::xxhash UNKNOWN IMPORTED)
    set_target_properties(xxHash::xxhash PROPERTIES
      IMPORTED_LOCATION "${xxHash_LIBRARY}"
      INTERFACE_COMPILE_OPTIONS "${xxHash_COMPILE_OPTIONS}"
      INTERFACE_INCLUDE_DIRECTORIES "${xxHash_INCLUDE_DIR}"
    )
  endif()
endif()

mark_as_advanced(xxHash_LIBRARY xxHash_INCLUDE_DIR)

if(xxHash_FOUND)
  set(xxHash_LIBRARIES ${xxHash_LIBRARY})
  set(xxHash_INCLUDE_DIRS ${xxHash_INCLUDE_DIR})
endif()
