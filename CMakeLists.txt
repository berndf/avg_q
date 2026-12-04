# Copyright (C) 2006-2014,2016,2018-2021,2023-2026 Bernd Feige
# This file is part of avg_q and released under the GPL v3 (see avg_q/COPYING).
# Top-level build configuration for avg_q.
# Targets C17/C++17 and modern CMake (>= 3.21).
cmake_minimum_required(VERSION 3.21...4.3)

project(avg_q
 VERSION 6.3.0
 LANGUAGES C CXX
 DESCRIPTION "Multichannel (EEG/MEG) data processing tool"
)

# Include the local signature file before anything that might depend on it.
include("${CMAKE_CURRENT_SOURCE_DIR}/Signatures/Signature.GPL")

# ---------------------------------------------------------------------------
# Build options
# ---------------------------------------------------------------------------
option(AVG_Q_BUILD_DEBUG "Build avg_q in debug mode" OFF)
option(AVG_Q_ENABLE_ASAN "Enable AddressSanitizer in debug builds" OFF)
option(AVG_Q_WITH_POSPLOT "Build the posplot method (requires vogl)" ON)
option(AVG_Q_WITH_AVG_Q_UI "Build the GTK GUI avg_q_ui" ON)

# Legacy names used by subdirectory CMakeLists.txt files.
set(WITH_POSPLOT ${AVG_Q_WITH_POSPLOT})
set(WITH_AVG_Q_UI ${AVG_Q_WITH_AVG_Q_UI})

# ---------------------------------------------------------------------------
# C / C++ language standards
# ---------------------------------------------------------------------------
set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# ---------------------------------------------------------------------------
# Build type and shared/static library choice
# ---------------------------------------------------------------------------
if(AVG_Q_BUILD_DEBUG)
 set(CMAKE_BUILD_TYPE Debug CACHE STRING "Build type" FORCE)
elseif(NOT CMAKE_BUILD_TYPE)
 set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# The original build forced static libraries for Debug builds.
# Preserve that behaviour; otherwise build shared libraries (including on Windows).
if(CMAKE_BUILD_TYPE STREQUAL Debug)
 set(BUILD_SHARED_LIBS OFF CACHE BOOL "Build shared libraries" FORCE)
else()
 set(BUILD_SHARED_LIBS ON CACHE BOOL "Build shared libraries" FORCE)
endif()

# ---------------------------------------------------------------------------
# Packaging
# ---------------------------------------------------------------------------
set(CPACK_GENERATOR TBZ2)
set(CPACK_PACKAGE_VERSION_MAJOR ${PROJECT_VERSION_MAJOR})
set(CPACK_PACKAGE_VERSION_MINOR ${PROJECT_VERSION_MINOR})
set(CPACK_PACKAGE_VERSION_PATCH ${PROJECT_VERSION_PATCH})
include(CPack)

# ---------------------------------------------------------------------------
# Platform-specific defaults
# ---------------------------------------------------------------------------
if(CMAKE_SYSTEM_NAME STREQUAL Windows)
 unset(CMAKE_INSTALL_PREFIX)
 set(CMAKE_INSTALL_PREFIX "${CMAKE_BINARY_DIR}" CACHE PATH "Installation prefix" FORCE)
 set(CMAKE_EXECUTABLE_SUFFIX ".exe")
 set(INSTALLDIR "bin")
 set(VOGL_LIBS vogl)
else()
 set(X11_LIBS X11)
 set(VOGL_LIBS vogl ${X11_LIBS})
 execute_process(COMMAND uname -m
  OUTPUT_VARIABLE UNAME
  OUTPUT_STRIP_TRAILING_WHITESPACE
 )
 if(UNAME STREQUAL "x86_64")
  set(INSTALLDIR distrib/avg_q64)
  set(C_FLAGS_ARCHITECTURE "-march=core2")
 else()
  set(INSTALLDIR distrib/avg_q32)
  # -D_FILE_OFFSET_BITS=64 is necessary to have working fstat() on CIFS mounts
  set(C_FLAGS_ARCHITECTURE "-march=i686")
 endif()
endif()

# ---------------------------------------------------------------------------
# External dependencies
# ---------------------------------------------------------------------------
find_package(LAPACK)
if(LAPACK_FOUND)
 set(ICA_LIBS ${LAPACK_LIBRARIES})
endif()

INCLUDE(CheckIncludeFiles)
CHECK_INCLUDE_FILES("f2c.h" F2C_H_AVAILABLE)

find_package(PkgConfig)
if(PkgConfig_FOUND)
 pkg_check_modules(SOX sox)
endif()

# Detect HDF4 in a portable way; build with HDF4 support when found.
#
# pkg-config is preferred because it is the canonical way mingw/MSYS2
# packages advertise themselves, and the mingw toolchain file already sets
# PKG_CONFIG_LIBDIR/PKG_CONFIG_SYSROOT_DIR. MSYS2 ships the module as "hdf",
# Debian/Ubuntu as "hdf4". find_path/find_library are kept as a fallback for
# native builds that lack a matching .pc file.
set(HDF4_FOUND FALSE)
if(PkgConfig_FOUND)
 pkg_check_modules(HDF4_PC hdf)
 if(NOT HDF4_PC_FOUND)
  pkg_check_modules(HDF4_PC hdf4)
 endif()
endif()
if(HDF4_PC_FOUND)
 set(HDF4_FOUND TRUE)
 set(HDF4_LIBS ${HDF4_PC_LIBRARIES})
 # MSYS2 installs the headers under include/hdf4/ but hdf.pc's Cflags only
 # yield -I.../include; avg_q uses #include "mfhdf.h", so append the hdf4
 # subdir to every include prefix returned by pkg-config.
 set(HDF4_INCLUDES ${HDF4_PC_INCLUDE_DIRS})
 foreach(_dir ${HDF4_PC_INCLUDE_DIRS})
  list(APPEND HDF4_INCLUDES "${_dir}/hdf4")
 endforeach()
else()
 # Fallback for native builds without a pkg-config file.
 # Debian/Ubuntu install HDF4 headers under include/hdf/ (to avoid colliding
 # with HDF5's headers), hence the PATH_SUFFIXES. avg_q includes "mfhdf.h".
 find_path(HDF4_INCLUDE_DIR mfhdf.h PATH_SUFFIXES hdf)
 find_library(HDF4_MFHDF_LIBRARY NAMES mfhdf)
 # On Linux the data-format library is "df"; on MSYS2/mingw it is "hdf".
 find_library(HDF4_DF_LIBRARY NAMES df hdf)
 if(HDF4_INCLUDE_DIR AND HDF4_MFHDF_LIBRARY)
  set(HDF4_FOUND TRUE)
  set(HDF4_LIBS ${HDF4_MFHDF_LIBRARY})
  if(HDF4_DF_LIBRARY)
   list(APPEND HDF4_LIBS ${HDF4_DF_LIBRARY})
  endif()
  set(HDF4_INCLUDES ${HDF4_INCLUDE_DIR})
 endif()
endif()

# Detect HDF5 in a portable way; build with HDF5 support when found.
# Dimension Scales (H5DS*) live in the high-level library libhdf5_hl.
#
# Layouts seen in the wild:
#  * Gentoo/MSYS2: flat layout, headers in include/, libs in lib/; hdf5.pc
#    either pulls in libhdf5_hl via a separate hdf5_hl.pc (Gentoo) or omits
#    it (MSYS2).
#  * Debian/Ubuntu: headers in include/hdf5/serial/, libs in
#    lib/<arch>/hdf5/serial/, plus _serial-suffixed symlinks (libhdf5_serial,
#    libhdf5_serial_hl) in the standard lib dir; the pkg-config module is
#    hdf5-serial.pc, exposed as hdf5.pc via the alternatives system. There is
#    no separate hdf5_hl pkg-config module.
#
# We therefore only require the hdf5 pkg-config module and make sure an HL
# library ends up in the link list. find_path/find_library are kept as a
# fallback for native builds without pkg-config; both try the _serial names
# and the hdf5/serial subdirectory used by Debian/Ubuntu.
set(HDF5_FOUND FALSE)
if(PkgConfig_FOUND)
 pkg_check_modules(HDF5_PC hdf5)
endif()
if(HDF5_PC_FOUND)
 set(HDF5_FOUND TRUE)
 set(HDF5_INCLUDES ${HDF5_PC_INCLUDE_DIRS})
 # Resolve the HDF5 libraries to full paths using pkg-config's library
 # dirs as hints. On Debian/Ubuntu the libraries live in a subdirectory
 # (e.g. lib/<arch>/hdf5/serial/) that is not in the linker's default
 # search path; hdf5.pc's Libs line carries a -L flag for it, but
 # HDF5_PC_LIBRARIES (bare names) drops that -L, so linking with -lhdf5
 # alone fails with "cannot find -lhdf5". find_library + HINTS preserves
 # the directory information by yielding full paths.
 find_library(HDF5_MAIN_LIBRARY
  NAMES hdf5 hdf5_serial
  HINTS ${HDF5_PC_LIBRARY_DIRS})
 find_library(HDF5_HL_LIBRARY
  NAMES hdf5_hl hdf5_serial_hl
  HINTS ${HDF5_PC_LIBRARY_DIRS})
 if(HDF5_MAIN_LIBRARY)
  set(HDF5_LIBS ${HDF5_MAIN_LIBRARY})
  if(HDF5_HL_LIBRARY)
   list(APPEND HDF5_LIBS ${HDF5_HL_LIBRARY})
  endif()
 else()
  # find_library failed; fall back to raw LDFLAGS (includes -L paths).
  set(HDF5_LIBS ${HDF5_PC_LDFLAGS})
 endif()
else()
 # Fallback for native builds without pkg-config.
 # Debian/Ubuntu install HDF5 headers under include/hdf5/serial/ and ship
 # _serial-suffixed library symlinks in the standard lib directory.
 find_path(HDF5_INCLUDE_DIR hdf5.h PATH_SUFFIXES hdf5 hdf5/serial)
 find_library(HDF5_LIBRARY NAMES hdf5 hdf5_serial)
 find_library(HDF5_HL_LIBRARY NAMES hdf5_hl hdf5_serial_hl)
 if(HDF5_INCLUDE_DIR AND HDF5_LIBRARY AND HDF5_HL_LIBRARY)
  set(HDF5_FOUND TRUE)
  set(HDF5_LIBS ${HDF5_HL_LIBRARY} ${HDF5_LIBRARY})
  set(HDF5_INCLUDES ${HDF5_INCLUDE_DIR})
 endif()
endif()

# ---------------------------------------------------------------------------
# Compiler flags
# ---------------------------------------------------------------------------
# NOTE: Do not use -ffast-math because it breaks NaN handling (e.g. in recode).
set(C_FLAGS_COMMON "${C_FLAGS_ARCHITECTURE} -O3 -fomit-frame-pointer")

set(C_FLAGS_WARNINGS
 -Wall
 -Wshadow
 -Wpointer-arith
 -Wstrict-prototypes
 -Wmissing-prototypes
 -Wmissing-declarations
 -Wnested-externs
 -Winline
)

set(CXX_FLAGS_WARNINGS
 -Wall
 -Wshadow
 -Wpointer-arith
)

find_package(OpenMP)
if(OpenMP_C_FOUND)
 set(C_FLAGS_COMMON "${C_FLAGS_COMMON} ${OpenMP_C_FLAGS}")
endif()

# Apply flags via CMake variables so that the legacy subdirectory builds pick
# them up automatically. New code should prefer target-specific options.
string(REPLACE ";" " " C_FLAGS_WARNINGS_STR "${C_FLAGS_WARNINGS}")
string(REPLACE ";" " " CXX_FLAGS_WARNINGS_STR "${CXX_FLAGS_WARNINGS}")

set(CMAKE_C_FLAGS_RELEASE "${C_FLAGS_COMMON} ${C_FLAGS_WARNINGS_STR}")
set(CMAKE_CXX_FLAGS_RELEASE "${C_FLAGS_COMMON} ${CXX_FLAGS_WARNINGS_STR}")

set(CMAKE_C_FLAGS_DEBUG "-g ${C_FLAGS_WARNINGS_STR}")
set(CMAKE_CXX_FLAGS_DEBUG "-g ${CXX_FLAGS_WARNINGS_STR}")

if(AVG_Q_ENABLE_ASAN)
 set(CMAKE_C_FLAGS_DEBUG "${CMAKE_C_FLAGS_DEBUG} -fsanitize=address")
 set(CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG} -fsanitize=address")
 set(CMAKE_EXE_LINKER_FLAGS_DEBUG "${CMAKE_EXE_LINKER_FLAGS_DEBUG} -fsanitize=address")
endif()

# ---------------------------------------------------------------------------
# Permissions for installed files
# ---------------------------------------------------------------------------
set(EXECUTABLE_PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE)
set(FILE_PERMISSIONS OWNER_READ OWNER_WRITE GROUP_READ WORLD_READ)

# ---------------------------------------------------------------------------
# Library definitions and feature configuration
# ---------------------------------------------------------------------------
set(MFX_LIBS mfx)

set(AVG_Q_DEFINES -DLITTLE_ENDIAN)

# Expose POSIX.1-2008/GNU functions such as strdup in strict C17 mode.
if(NOT CMAKE_SYSTEM_NAME STREQUAL Windows)
 list(APPEND AVG_Q_DEFINES -D_GNU_SOURCE)
endif()

if(NOT LAPACK_FOUND)
 message(STATUS "LAPACK libraries not found - compiling without icadecomp")
endif()
if(NOT SOX_FOUND)
 message(STATUS "SOX library not found - compiling without read_sound/write_sound")
endif()
if(NOT HDF4_FOUND)
 message(STATUS "HDF4 library not found - compiling without read_hdf/write_hdf")
endif()
if(NOT HDF5_FOUND)
 message(STATUS "HDF5 library not found - compiling without read_hdf5/write_hdf5")
endif()
if(NOT AVG_Q_WITH_POSPLOT)
 message(STATUS "Compiling without the posplot method.")
endif()
if(NOT AVG_Q_WITH_AVG_Q_UI)
 message(STATUS "Not creating the avg_q_ui GUI.")
endif()

set(AVG_Q_DEFINES ${AVG_Q_DEFINES} -DTRACE -DFP_EXCEPTION -DFOR_AVG_Q)

set(AVG_Q_INCLUDES
 ${CMAKE_SOURCE_DIR}/bf
 ${CMAKE_SOURCE_DIR}/bf/array
 ${CMAKE_SOURCE_DIR}/bf/biomag
 ${CMAKE_SOURCE_DIR}/mfx
 ${CMAKE_SOURCE_DIR}/bf/stat
 ${CMAKE_SOURCE_DIR}/bf/math
 ${CMAKE_SOURCE_DIR}/bf/optimize
 ${CMAKE_SOURCE_DIR}/bf/array
 ${CMAKE_SOURCE_DIR}/bf/biomag
)

# Arranges that shared libs are found in the same dir as the binary
set(CMAKE_INSTALL_RPATH "$ORIGIN")

set(BF_LIBPATH_DYNAMIC)
set(BF_LIBS bf ${MFX_LIBS} m)

if(LAPACK_FOUND)
 list(APPEND BF_LIBS ${LAPACK_LIBRARIES})
endif()

if(SOX_FOUND)
 if(NOT SOX_INCLUDES)
  set(SOX_INCLUDES ${SOX_INCLUDE_DIRS})
 endif()
 list(APPEND AVG_Q_INCLUDES ${SOX_INCLUDES})
 list(APPEND BF_LIBS ${SOX_LIBRARIES})
endif()

if(HDF4_FOUND)
 list(APPEND AVG_Q_INCLUDES ${HDF4_INCLUDES})
 list(APPEND BF_LIBS ${HDF4_LIBS})
endif()

if(HDF5_FOUND)
 list(APPEND AVG_Q_INCLUDES ${HDF5_INCLUDES})
 list(APPEND BF_LIBS ${HDF5_LIBS})
endif()

if(AVG_Q_WITH_POSPLOT)
 list(APPEND AVG_Q_INCLUDES ${CMAKE_SOURCE_DIR}/vogl/src)
 set(BF_LIBS_VGUI ${BF_LIBS} ${VOGL_LIBS} vogl_vgui)
 if(CMAKE_SYSTEM_NAME STREQUAL Windows AND BUILD_SHARED_LIBS)
  # As an OBJECT library the driver object is always pulled into the
  # executable so its constructor registers the (dummy) VGUI driver with
  # libvogl.dll's trampoline (see vogl/src/vgui_hook.c).
  add_library(dummy_vogl_vgui OBJECT avg_q_ui/dummy_vogl_vgui_driver.c)
  target_compile_definitions(dummy_vogl_vgui PRIVATE VOGL_VGUI_USE_HOOK)
 else()
  add_library(dummy_vogl_vgui STATIC avg_q_ui/dummy_vogl_vgui_driver.c)
 endif()
 list(APPEND BF_LIBS ${VOGL_LIBS} dummy_vogl_vgui)
else()
 set(BF_LIBS_VGUI ${BF_LIBS})
endif()

add_definitions(${AVG_Q_DEFINES})
include_directories(${AVG_Q_INCLUDES})
link_directories(${BF_LIBPATH_DYNAMIC})

# ---------------------------------------------------------------------------
# Subdirectories
# ---------------------------------------------------------------------------
if(AVG_Q_WITH_POSPLOT)
 add_subdirectory(vogl)
endif()

add_subdirectory(mfx)
add_subdirectory(bf)
add_subdirectory(readymade)

add_subdirectory(Documentation)

if(AVG_Q_WITH_AVG_Q_UI)
 add_subdirectory(avg_q_ui)
endif()

# ---------------------------------------------------------------------------
# Executables
# ---------------------------------------------------------------------------
set(PROGRAMS avg_q_vogl extspec)

if(AVG_Q_WITH_POSPLOT)
 list(APPEND PROGRAMS do_posplot_vogl)
endif()

foreach(program ${PROGRAMS})
 if(program STREQUAL avg_q_vogl)
  add_executable(${program} avg_q.c)
 elseif(program STREQUAL do_posplot_vogl)
  add_executable(${program} do_posplot.c)
 else()
  add_executable(${program} ${program}.c)
 endif()
 target_link_libraries(${program} ${BF_LIBS})
endforeach()

# ---------------------------------------------------------------------------
# Testing
# ---------------------------------------------------------------------------
include(CTest)
if(BUILD_TESTING)
 add_test(NAME test_avg_q_vogl COMMAND avg_q_vogl ${CMAKE_CURRENT_SOURCE_DIR}/TestSuite/basic_run_test.script)

 # HDF4 round-trip / append / compress / varying-channels tests.
 # Each script uses relative filenames and is run in its own working
 # directory so the generated .hdf files don't clutter the build tree.
 if(HDF4_FOUND)
  set(HDF4_TESTDIR ${CMAKE_CURRENT_BINARY_DIR}/test_hdf4)
  file(MAKE_DIRECTORY ${HDF4_TESTDIR})
  foreach(testname hdf4_roundtrip hdf4_append hdf4_compress hdf4_varying_channels)
   add_test(NAME ${testname} COMMAND avg_q_vogl ${CMAKE_CURRENT_SOURCE_DIR}/TestSuite/${testname}.script)
   set_tests_properties(${testname} PROPERTIES WORKING_DIRECTORY ${HDF4_TESTDIR})
  endforeach()
 endif()

 # HDF5 equivalents (Dimension Scales based).
 if(HDF5_FOUND)
  set(HDF5_TESTDIR ${CMAKE_CURRENT_BINARY_DIR}/test_hdf5)
  file(MAKE_DIRECTORY ${HDF5_TESTDIR})
  foreach(testname hdf5_roundtrip hdf5_append hdf5_compress hdf5_varying_channels)
   add_test(NAME ${testname} COMMAND avg_q_vogl ${CMAKE_CURRENT_SOURCE_DIR}/TestSuite/${testname}.script)
   set_tests_properties(${testname} PROPERTIES WORKING_DIRECTORY ${HDF5_TESTDIR})
  endforeach()
 endif()

 # interpolate_channels and laplacian tests. These only read their .asc
 # fixtures, so they run in the TestSuite source directory.
 foreach(testname interpolate_channels laplacian)
  add_test(NAME ${testname} COMMAND avg_q_vogl ${CMAKE_CURRENT_SOURCE_DIR}/TestSuite/${testname}.script)
  set_tests_properties(${testname} PROPERTIES WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/TestSuite)
 endforeach()
endif()

# ---------------------------------------------------------------------------
# Installation
# ---------------------------------------------------------------------------
install(
 TARGETS ${PROGRAMS}
 DESTINATION ${INSTALLDIR}
 PERMISSIONS ${EXECUTABLE_PERMISSIONS}
)

if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/avg_q_dump.h)
 add_executable(avg_q_1 avg_q.c avg_q_dump.h)
 target_compile_definitions(avg_q_1 PRIVATE STANDALONE)
 target_link_libraries(avg_q_1 ${BF_LIBS})
endif()
