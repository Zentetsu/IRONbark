# -----------------------------------------------------------------------------
# How IRONBark gets SharedMemory (docs/DECISIONS.md D-27).
#
#   1. An installed SharedMemory of the right version is used.
#   2. An installed SharedMemory of another major version stops the configuration.
#   3. With none installed, the fixed commit below is pulled, built on its own and installed inside the build
#      folder, then found there in the same way. `cmake --install` then installs it with IRONBark (docs/DECISIONS.md D-46).
#
# After this file: the target SharedMemory::sharedmemory, IB_SHAREDMEMORY_FROM for the summary, and
# IB_SHAREDMEMORY_IS_PULLED.
# -----------------------------------------------------------------------------

# The version IRONBark is written for: any 2.x at or above it, never a 3 (SharedMemory's package says SameMajorVersion).
set(IB_SHAREDMEMORY_VERSION 2.0)

# What is pulled when none is installed. A commit, not a tag name: a tag can be moved.
set(IB_SHAREDMEMORY_REPOSITORY https://github.com/Zentetsu/SharedMemory.git)
set(IB_SHAREDMEMORY_COMMIT 708738bc2e8dbbd67869f6bf295facf7276ec562) # v2.0.0rc3

set(IB_SHAREDMEMORY_SOURCE "" CACHE PATH "A folder holding SharedMemory's sources, built in place of the pulled commit (no network)")

set(ib_sm_build ${CMAKE_BINARY_DIR}/_deps/sharedmemory-build)
set(ib_sm_install ${CMAKE_BINARY_DIR}/_deps/sharedmemory-install)

# When this folder is configured again, CMake remembers where SharedMemory was found. The one that this build pulled
# is not an installed one: forgotten, it is looked for again, and built again if the commit changed.
string(FIND "${SharedMemory_DIR}" "${ib_sm_install}/" ib_sm_is_own)
if(ib_sm_is_own EQUAL 0)
    unset(SharedMemory_DIR CACHE)
endif()

find_package(SharedMemory ${IB_SHAREDMEMORY_VERSION} QUIET CONFIG)

if(SharedMemory_FOUND)
    set(IB_SHAREDMEMORY_FROM "installed, ${SharedMemory_VERSION} (${SharedMemory_DIR})")
    set(IB_SHAREDMEMORY_IS_PULLED OFF)
    return()
endif()

if(SharedMemory_CONSIDERED_VERSIONS)
    message(FATAL_ERROR
        "SharedMemory is installed in version ${SharedMemory_CONSIDERED_VERSIONS}, and IRONBark needs a version "
        "${IB_SHAREDMEMORY_VERSION} or later of the same major version. Install a right version, or remove this one "
        "from CMAKE_PREFIX_PATH to let IRONBark pull and build its own.")
endif()

# ---- None installed: get the sources ----

if(IB_SHAREDMEMORY_SOURCE)
    set(ib_sm_source ${IB_SHAREDMEMORY_SOURCE})
    set(ib_sm_origin "built from ${IB_SHAREDMEMORY_SOURCE}")
else()
    include(FetchContent)
    # SOURCE_SUBDIR names a folder without a CMakeLists.txt: the sources are pulled, and not added to this project.
    FetchContent_Declare(ib_sharedmemory
        GIT_REPOSITORY ${IB_SHAREDMEMORY_REPOSITORY}
        GIT_TAG ${IB_SHAREDMEMORY_COMMIT}
        SOURCE_SUBDIR docs
    )
    FetchContent_MakeAvailable(ib_sharedmemory)
    set(ib_sm_source ${ib_sharedmemory_SOURCE_DIR})
    set(ib_sm_origin "pulled, commit ${IB_SHAREDMEMORY_COMMIT}")
endif()

# ---- Build it on its own, as its own project, and install it inside the build folder ----
# Not add_subdirectory: SharedMemory's options (BUILD_TESTS...) and install rules would mix with IRONBark's.

set(ib_sm_args
    -S ${ib_sm_source}
    -B ${ib_sm_build}
    -G ${CMAKE_GENERATOR}
    -DCMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE}
    -DCMAKE_INSTALL_PREFIX=${ib_sm_install}
    -DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}
    # The same folders as IRONBark's, and its cleanup utility: what is there is installed as it is, with IRONBark.
    -DCMAKE_INSTALL_LIBDIR=${CMAKE_INSTALL_LIBDIR}
    -DCMAKE_INSTALL_INCLUDEDIR=${CMAKE_INSTALL_INCLUDEDIR}
    -DCMAKE_INSTALL_BINDIR=${CMAKE_INSTALL_BINDIR}
    -DBUILD_CLEANUP_UTILITY=ON
)
if(CMAKE_TOOLCHAIN_FILE)
    list(APPEND ib_sm_args -DCMAKE_TOOLCHAIN_FILE=${CMAKE_TOOLCHAIN_FILE})
endif()

foreach(step
    "${ib_sm_args}"
    "--build;${ib_sm_build};--target;sharedmemory;sm_cleanup"
    "--install;${ib_sm_build}")
    execute_process(COMMAND ${CMAKE_COMMAND} ${step} RESULT_VARIABLE ib_sm_result OUTPUT_VARIABLE ib_sm_output ERROR_VARIABLE ib_sm_output)
    if(NOT ib_sm_result EQUAL 0)
        message(FATAL_ERROR "SharedMemory could not be built (${ib_sm_origin}):\n${ib_sm_output}")
    endif()
endforeach()

find_package(SharedMemory ${IB_SHAREDMEMORY_VERSION} REQUIRED CONFIG PATHS ${ib_sm_install} NO_DEFAULT_PATH)
set(IB_SHAREDMEMORY_FROM "${ib_sm_origin}, ${SharedMemory_VERSION}")
set(IB_SHAREDMEMORY_IS_PULLED ON)

# ---- Installed with IRONBark ----
# A program that uses the installed IRONBark needs SharedMemory: its header is included by IRONBark's, and its library
# is loaded by IRONBark's. So the one that was pulled goes where IRONBark goes: library, headers, CMake package and
# cleanup utility. Never over another SharedMemory: that one is not IRONBark's to replace.

set(ib_sm_package ${CMAKE_INSTALL_LIBDIR}/cmake/SharedMemory/SharedMemoryConfigVersion.cmake)

install(CODE "
    set(ib_sm_there \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/${ib_sm_package}\")
    if(EXISTS \"\${ib_sm_there}\")
        execute_process(COMMAND \"${CMAKE_COMMAND}\" -E compare_files \"\${ib_sm_there}\" \"${ib_sm_install}/${ib_sm_package}\" RESULT_VARIABLE ib_sm_is_another)
        if(ib_sm_is_another)
            message(FATAL_ERROR \"Nothing is installed: '\${CMAKE_INSTALL_PREFIX}' holds a SharedMemory of another version than the one IRONBark was built with, and it is not replaced. Configure IRONBark again with -DCMAKE_PREFIX_PATH=\${CMAKE_INSTALL_PREFIX}: it is built with that one, which stays as it is.\")
        endif()
    endif()
")
install(DIRECTORY ${ib_sm_install}/ DESTINATION . USE_SOURCE_PERMISSIONS)
