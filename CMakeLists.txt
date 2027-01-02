cmake_minimum_required(VERSION 3.18)
project(IRONBark
    VERSION 2.0.0
    DESCRIPTION "Communication between programs through SharedMemory 2: C core and Python bindings"
    LANGUAGES C
)

# -----------------------------------------------------------------------------
# Standards and global settings
# -----------------------------------------------------------------------------
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

# Default to Release if not specified
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# -----------------------------------------------------------------------------
# Options
# -----------------------------------------------------------------------------
option(BUILD_TESTS "Build test suite" OFF)

# -----------------------------------------------------------------------------
# Platform detection
# -----------------------------------------------------------------------------
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(IB_PLATFORM_LINUX ON)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    set(IB_PLATFORM_MACOS ON)
else()
    message(FATAL_ERROR "Unsupported platform: ${CMAKE_SYSTEM_NAME}")
endif()

# -----------------------------------------------------------------------------
# Where `cmake --install` puts the files (docs/ARCHITECTURE.md §6)
# -----------------------------------------------------------------------------
include(GNUInstallDirs)

# The folder of a library or of a program once installed, in the words of the system: the other libraries are looked
# for from it, so that the installed files can be moved together.
if(IB_PLATFORM_MACOS)
    set(IB_INSTALL_ORIGIN "@loader_path")
else()
    set(IB_INSTALL_ORIGIN "\$ORIGIN")
endif()

# -----------------------------------------------------------------------------
# SharedMemory: the installed one if its version is right, otherwise pulled and built (D-27)
# -----------------------------------------------------------------------------
include(cmake/SharedMemory.cmake)

# -----------------------------------------------------------------------------
# Compiler warnings
# -----------------------------------------------------------------------------
add_compile_options(
    -Wall
    -Wextra
    -Wpedantic
    -Wno-unused-parameter
    -Wshadow
)

if(CMAKE_BUILD_TYPE STREQUAL "Debug")
    # -fno-sanitize-recover=all: UBSan stops the program at its first report.
    add_compile_options(-g -O0 -fsanitize=address,undefined -fno-sanitize-recover=all)
    add_link_options(-fsanitize=address,undefined -fno-sanitize-recover=all)
else()
    add_compile_options(-O2)
endif()

if(IB_PLATFORM_LINUX)
    # _XOPEN_SOURCE too: realpath (file.c) is of the XSI part of POSIX, which glibc declares only with it.
    add_compile_definitions(_POSIX_C_SOURCE=200809L _XOPEN_SOURCE=700)
elseif(IB_PLATFORM_MACOS)
    add_compile_definitions(_DARWIN_C_SOURCE)
endif()

# -----------------------------------------------------------------------------
# Project structure
# -----------------------------------------------------------------------------
add_subdirectory(project)

# -----------------------------------------------------------------------------
# Tests
# -----------------------------------------------------------------------------
if(BUILD_TESTS)
    enable_testing()
    # Unity has install rules of its own: left out, `cmake --install` installs IRONBark only.
    add_subdirectory(dependencies EXCLUDE_FROM_ALL)
    add_subdirectory(project/tests)
endif()

# -----------------------------------------------------------------------------
# Summary
# -----------------------------------------------------------------------------
message(STATUS "")
message(STATUS "IRONBark v${PROJECT_VERSION}")
message(STATUS "  Build type    : ${CMAKE_BUILD_TYPE}")
message(STATUS "  Platform      : ${CMAKE_SYSTEM_NAME}")
message(STATUS "  SharedMemory  : ${IB_SHAREDMEMORY_FROM}")
message(STATUS "  Build tests   : ${BUILD_TESTS}")
message(STATUS "")
