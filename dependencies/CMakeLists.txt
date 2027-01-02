cmake_minimum_required(VERSION 3.18)

# -----------------------------------------------------------------------------
# Fetch Unity from GitHub
# -----------------------------------------------------------------------------
include(FetchContent)

FetchContent_Declare(
    Unity
    GIT_REPOSITORY https://github.com/ThrowTheSwitch/Unity.git
    GIT_TAG v2.6.1
    SOURCE_DIR ${FETCHCONTENT_BASE_DIR}/Unity/src
    BINARY_DIR ${FETCHCONTENT_BASE_DIR}/Unity/build
)

FetchContent_MakeAvailable(Unity)

if(NOT TARGET unity)
    add_library(unity ALIAS Unity)
endif()
