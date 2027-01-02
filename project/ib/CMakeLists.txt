cmake_minimum_required(VERSION 3.18)

include(CMakePackageConfigHelpers)

set(SRC_DIR ${CMAKE_CURRENT_SOURCE_DIR}/src)
set(INCLUDE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/include)

# -----------------------------------------------------------------------------
# Sources — one block per module (docs/ARCHITECTURE.md)
# -----------------------------------------------------------------------------
set(IB_SOURCES
    # error — spec 5
    ${SRC_DIR}/error/error.c
    # public API
    ${SRC_DIR}/ironbark.c
    # node — spec 6
    ${SRC_DIR}/node/node.c
    # topic — spec 3
    ${SRC_DIR}/topic/topic.c
    # request — spec 4 §5
    ${SRC_DIR}/request/request.c
    # status — spec 4 §9
    ${SRC_DIR}/status/status.c
    # file — spec 2
    ${SRC_DIR}/file/file.c
    # machine, presence, starter — spec 4 §2: the start of the bridge
    ${SRC_DIR}/machine/machine.c
    ${SRC_DIR}/presence/presence.c
    ${SRC_DIR}/starter/starter.c
    # vendored
    ${SRC_DIR}/vendor/cjson/cJSON.c
)

# The same two definitions as SharedMemory gives its own copy: numbers read the same whatever the locale of the
# program, and a nesting limit that costs little stack.
set_source_files_properties(${SRC_DIR}/vendor/cjson/cJSON.c PROPERTIES
    COMPILE_FLAGS "-w"
    COMPILE_DEFINITIONS "ENABLE_LOCALES;CJSON_NESTING_LIMIT=128"
)

# -----------------------------------------------------------------------------
# Every source is compiled once ...
# -----------------------------------------------------------------------------
add_library(ironbark_objects OBJECT ${IB_SOURCES})

set_target_properties(ironbark_objects PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    C_VISIBILITY_PRESET hidden            # only functions marked IB_API are exported
)

target_include_directories(ironbark_objects PRIVATE
    ${INCLUDE_DIR}
    ${SRC_DIR}
    ${SRC_DIR}/vendor/cjson
)
target_link_libraries(ironbark_objects PRIVATE SharedMemory::sharedmemory)

# -----------------------------------------------------------------------------
# ... and packaged twice
# -----------------------------------------------------------------------------
# The shared library programs link: public headers only.
add_library(ironbark SHARED $<TARGET_OBJECTS:ironbark_objects>)

target_include_directories(ironbark PUBLIC
    $<BUILD_INTERFACE:${INCLUDE_DIR}>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
target_link_libraries(ironbark PUBLIC SharedMemory::sharedmemory)

# Once installed, SharedMemory is looked for beside the library, where it is when it was installed with IRONBark, then
# where it was found when IRONBark was built.
set_target_properties(ironbark PROPERTIES
    INSTALL_RPATH "${IB_INSTALL_ORIGIN}"
    INSTALL_RPATH_USE_LINK_PATH ON
)

# A static library for the tests: internal headers reachable. Not installed.
add_library(ironbark_static STATIC $<TARGET_OBJECTS:ironbark_objects>)

target_include_directories(ironbark_static PUBLIC
    ${INCLUDE_DIR}
    ${SRC_DIR}
)
target_link_libraries(ironbark_static PUBLIC SharedMemory::sharedmemory)

# -----------------------------------------------------------------------------
# CMake package config
# -----------------------------------------------------------------------------
configure_package_config_file(
    ${CMAKE_SOURCE_DIR}/cmake/IRONBarkConfig.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/IRONBarkConfig.cmake
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/IRONBark
    PATH_VARS CMAKE_INSTALL_INCLUDEDIR
)

write_basic_package_version_file(
    ${CMAKE_CURRENT_BINARY_DIR}/IRONBarkConfigVersion.cmake
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion
)

install(FILES
    ${CMAKE_CURRENT_BINARY_DIR}/IRONBarkConfig.cmake
    ${CMAKE_CURRENT_BINARY_DIR}/IRONBarkConfigVersion.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/IRONBark
)

# -----------------------------------------------------------------------------
# Install rules
# -----------------------------------------------------------------------------
install(TARGETS ironbark
    EXPORT IRONBarkTargets
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)

# Public headers: ironbark.h and error.h only
install(DIRECTORY ${INCLUDE_DIR}/ironbark
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
)

# CMake export targets — allows find_package(IRONBark)
install(EXPORT IRONBarkTargets
    FILE IRONBarkTargets.cmake
    NAMESPACE IRONBark::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/IRONBark
)
