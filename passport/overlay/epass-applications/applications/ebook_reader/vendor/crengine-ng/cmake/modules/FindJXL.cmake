# Find JXL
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
# JXL::jxl
# JXL::jxl_cms
# JXL::jxl_threads
#
#   Result Variables:
#
# JXL_FOUND
# Boolean indicating whether the (requested version of) JXL library was found.
#
# JXL_VERSION
# The version of the JXL library found.
#
# JXL_INCLUDE_DIRS
# Include directories needed to use JXL library.
#
# JXL_LIBRARIES
# Libraries needed for linking to use JXL.
#
#   Hints
#
# This module accepts the following variables:
#
# JXL_USE_STATIC_LIBS
# Set this variable to ON before calling find_package(JXL) to look for
# static libraries.  Default is OFF.


find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
  pkg_check_modules(PKG_JXL QUIET IMPORTED_TARGET libjxl)
  pkg_check_modules(PKG_JXL_CMS QUIET IMPORTED_TARGET libjxl_cms)
  pkg_check_modules(PKG_JXL_THREADS QUIET IMPORTED_TARGET libjxl_threads)
  set(JXL_COMPILE_OPTIONS ${PKG_JXL_CFLAGS_OTHER})
  set(JXL_CMS_COMPILE_OPTIONS ${PKG_JXL_CMS_CFLAGS_OTHER})
  set(JXL_THREADS_COMPILE_OPTIONS ${PKG_JXL_THREADS_CFLAGS_OTHER})
  set(JXL_VERSION ${PKG_JXL_VERSION})
endif()

find_path(JXL_INCLUDE_DIR
  NAMES
    jxl/decode.h
  HINTS
    ${PKG_JXL_INCLUDEDIR}
    ${PKG_JXL_INCLUDE_DIRS}
)

if(JXL_USE_STATIC_LIBS)
  set(_JXL_CMAKE_FIND_LIBRARY_SUFFIXES_BAK ${CMAKE_FIND_LIBRARY_SUFFIXES})
  if(WIN32)
    set(CMAKE_FIND_LIBRARY_SUFFIXES .lib .a ${CMAKE_FIND_LIBRARY_SUFFIXES})
  else()
    set(CMAKE_FIND_LIBRARY_SUFFIXES .a)
  endif()
endif()

find_library(JXL_LIBRARY
  NAMES
    jxl
  HINTS
    ${PKG_JXL_LIBDIR}
    ${PKG_JXL_LIBRARY_DIRS}
)
find_library(JXL_CMS_LIBRARY
  NAMES
    jxl_cms
  HINTS
    ${PKG_JXL_CMS_LIBDIR}
    ${PKG_JXL_CMS_LIBRARY_DIRS}
)
find_library(JXL_THREADS_LIBRARY
  NAMES
    jxl_threads
  HINTS
    ${PKG_JXL_THREADS_LIBDIR}
    ${PKG_JXL_THREADS_LIBRARY_DIRS}
)

set(JXL_LIBRARY_DEPS)
set(JXL_CMS_LIBRARY_DEPS)

if (JXL_USE_STATIC_LIBS)
  # Locate static dependency libraries
  if (JXL_CMS_LIBRARY)
    find_library(LCMS2_LIBRARY NAMES lcms2)
    if (LCMS2_LIBRARY)
      list(APPEND JXL_CMS_LIBRARY_DEPS ${LCMS2_LIBRARY})
    endif()
  endif()
  if (JXL_LIBRARY)
    find_library(BROTLIENC_LIBRARY NAMES brotlienc)
    if (BROTLIENC_LIBRARY)
      list(APPEND JXL_LIBRARY_DEPS ${BROTLIENC_LIBRARY})
    endif()
    find_library(BROTLIDEC_LIBRARY NAMES brotlidec)
    if (BROTLIDEC_LIBRARY)
      list(APPEND JXL_LIBRARY_DEPS ${BROTLIDEC_LIBRARY})
    endif()
    find_library(BROTLICOMMON_LIBRARY NAMES brotlicommon)
    if (BROTLICOMMON_LIBRARY)
      list(APPEND JXL_LIBRARY_DEPS ${BROTLICOMMON_LIBRARY})
    endif()
    find_library(HWY_LIBRARY NAMES hwy)
    if (HWY_LIBRARY)
      list(APPEND JXL_LIBRARY_DEPS ${HWY_LIBRARY})
    endif()
  endif()
endif()

if(JXL_USE_STATIC_LIBS)
  set(CMAKE_FIND_LIBRARY_SUFFIXES ${_JXL_CMAKE_FIND_LIBRARY_SUFFIXES_BAK})
  unset(_JXL_CMAKE_FIND_LIBRARY_SUFFIXES_BAK)
endif()

if (JXL_INCLUDE_DIR AND NOT JXL_VERSION)
  if(EXISTS "${JXL_INCLUDE_DIR}/jxl/version.h")
    file(STRINGS "${JXL_INCLUDE_DIR}/jxl/version.h" JPEGXL_VERSION_MAJOR_LINE REGEX "^#define[ \t]+JPEGXL_MAJOR_VERSION[ \t]+[0-9]+.*")
    file(STRINGS "${JXL_INCLUDE_DIR}/jxl/version.h" JPEGXL_VERSION_MINOR_LINE REGEX "^#define[ \t]+JPEGXL_MINOR_VERSION[ \t]+[0-9]+.*")
    file(STRINGS "${JXL_INCLUDE_DIR}/jxl/version.h" JPEGXL_VERSION_PATCH_LINE REGEX "^#define[ \t]+JPEGXL_PATCH_VERSION[ \t]+[0-9]+.*")
    string(REGEX REPLACE "^#define[ \t]+JPEGXL_MAJOR_VERSION[ \t]+([0-9]+).*" "\\1" JPEGXL_VERSION_MAJOR "${JPEGXL_VERSION_MAJOR_LINE}")
    string(REGEX REPLACE "^#define[ \t]+JPEGXL_MINOR_VERSION[ \t]+([0-9]+).*" "\\1" JPEGXL_VERSION_MINOR "${JPEGXL_VERSION_MINOR_LINE}")
    string(REGEX REPLACE "^#define[ \t]+JPEGXL_PATCH_VERSION[ \t]+([0-9]+).*" "\\1" JPEGXL_VERSION_PATCH "${JPEGXL_VERSION_PATCH_LINE}")
    if(JPEGXL_VERSION_MAJOR MATCHES "^[0-9]+$" AND JPEGXL_VERSION_MINOR MATCHES "^[0-9]+$" AND JPEGXL_VERSION_PATCH MATCHES "^[0-9]+$")
      set(JXL_VERSION ${JPEGXL_VERSION_MAJOR}.${JPEGXL_VERSION_MINOR}.${JPEGXL_VERSION_PATCH})
      # Validate version string
      if (NOT JXL_VERSION VERSION_GREATER_EQUAL "0.0.0")
        message(WARNING "Invalid version ${JXL_VERSION}")
        unset(JXL_VERSION)
      endif()
    endif()
  endif()
endif()

include(FindPackageHandleStandardArgs)
if(NOT JXL_VERSION)
  find_package_handle_standard_args(JXL
    FOUND_VAR
      JXL_FOUND
    REQUIRED_VARS
      JXL_LIBRARY
      JXL_THREADS_LIBRARY
      JXL_INCLUDE_DIR
  )
else()
  find_package_handle_standard_args(JXL
    FOUND_VAR
      JXL_FOUND
    REQUIRED_VARS
      JXL_LIBRARY
      JXL_THREADS_LIBRARY
      JXL_INCLUDE_DIR
    VERSION_VAR
      JXL_VERSION
  )
endif()

if(JXL_FOUND)
  if(NOT TARGET JXL::jxl_cms)
    if (JXL_CMS_LIBRARY) # JXL_VERSION VERSION_GREATER_EQUAL "0.9.0"
      if (TARGET PkgConfig::PKG_JXL_CMS)
        # Link with PkgConfig target
        add_library(JXL::jxl_cms INTERFACE IMPORTED)
        target_include_directories(JXL::jxl_cms INTERFACE "${JXL_INCLUDE_DIR}")
        target_link_libraries(JXL::jxl_cms INTERFACE PkgConfig::PKG_JXL_CMS ${JXL_CMS_LIBRARY_DEPS})
      else()
        # Fallback
        add_library(JXL::jxl_cms UNKNOWN IMPORTED)
        set_target_properties(JXL::jxl_cms PROPERTIES
          IMPORTED_LOCATION "${JXL_CMS_LIBRARY}"
          INTERFACE_COMPILE_OPTIONS "${JXL_CMS_COMPILE_OPTIONS}"
          INTERFACE_INCLUDE_DIRECTORIES "${JXL_INCLUDE_DIR}"
          INTERFACE_LINK_LIBRARIES "${JXL_CMS_LIBRARY_DEPS}"
        )
      endif()
    else()
      # Older versions of libjxl (<0.9.0) do not contain a separate libjxl_cms library
      # Define dummy target
      add_library(JXL::jxl_cms INTERFACE IMPORTED)
    endif()
  endif()
  if(NOT TARGET JXL::jxl)
    if (TARGET PkgConfig::PKG_JXL)
      # Link with PkgConfig target
      add_library(JXL::jxl INTERFACE IMPORTED)
      target_include_directories(JXL::jxl INTERFACE "${JXL_INCLUDE_DIR}")
      target_link_libraries(JXL::jxl INTERFACE PkgConfig::PKG_JXL ${JXL_LIBRARY_DEPS})
    else()
      # Fallback
      add_library(JXL::jxl UNKNOWN IMPORTED)
      set_target_properties(JXL::jxl PROPERTIES
        IMPORTED_LOCATION "${JXL_LIBRARY}"
        INTERFACE_COMPILE_OPTIONS "${JXL_COMPILE_OPTIONS}"
        INTERFACE_INCLUDE_DIRECTORIES "${JXL_INCLUDE_DIR}"
        INTERFACE_LINK_LIBRARIES "JXL::jxl_cms;${JXL_LIBRARY_DEPS}"
      )
    endif()
  endif()
  if(NOT TARGET JXL::jxl_threads)
    if (TARGET PkgConfig::PKG_JXL_THREADS)
      # Link with PkgConfig target
      add_library(JXL::jxl_threads INTERFACE IMPORTED)
      target_include_directories(JXL::jxl_threads INTERFACE "${JXL_INCLUDE_DIR}")
      target_link_libraries(JXL::jxl_threads INTERFACE PkgConfig::PKG_JXL_THREADS)
    else()
      # Fallback
      add_library(JXL::jxl_threads UNKNOWN IMPORTED)
      set_target_properties(JXL::jxl_threads PROPERTIES
        IMPORTED_LOCATION "${JXL_THREADS_LIBRARY}"
        INTERFACE_COMPILE_OPTIONS "${JXL_THREADS_COMPILE_OPTIONS}"
        INTERFACE_INCLUDE_DIRECTORIES "${JXL_INCLUDE_DIR}"
      )
    endif()
  endif()
endif()

mark_as_advanced(
  JXL_LIBRARY
  JXL_CMS_LIBRARY
  JXL_THREADS_LIBRARY
  JXL_LIBRARY_DEPS
  JXL_CMS_LIBRARY_DEPS
  JXL_INCLUDE_DIR
)

if(JXL_FOUND)
  set(JXL_LIBRARIES)
  list(APPEND JXL_LIBRARIES ${JXL_LIBRARY})
  list(APPEND JXL_LIBRARIES ${JXL_LIBRARY_DEPS})
  list(APPEND JXL_LIBRARIES ${JXL_THREADS_LIBRARY})
  if (JXL_CMS_LIBRARY)
    # Older versions of libjxl (<0.9.0) do not contain a separate libjxl_cms.so
    list(APPEND JXL_LIBRARIES ${JXL_CMS_LIBRARY})
    list(APPEND JXL_LIBRARIES ${JXL_CMS_LIBRARY_DEPS})
  endif()
  set(JXL_INCLUDE_DIRS ${JXL_INCLUDE_DIR})
endif()
