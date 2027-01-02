# -----------------------------------------------------------------------------
# INS-01 to INS-06 (docs/TEST_PLAN.md §19): `cmake --install`, in a folder of the build, and a project of its own that
# is built from what was installed.
#
# Run by CTest: cmake -D<name>=<value>... -P test_install.cmake
#   BUILD, SOURCE        the build folder and the sources of IRONBark
#   CONFIG, GENERATOR, COMPILER, FLAGS   how IRONBark was built: the other project is built the same way
#   LIBDIR, LIBRARY      the folder of the libraries under the prefix, the file name of IRONBark's
#   VERSION              the version of IRONBark
#   PULLED               ON when SharedMemory was pulled: it is installed with IRONBark
#   SHAREDMEMORY_DIR     otherwise, where the installed one is
# -----------------------------------------------------------------------------

# A script has no rules of its own: without this line, an older CMake reads it with the rules of its first version.
cmake_minimum_required(VERSION 3.18)

set(work ${BUILD}/install_test)
set(prefix ${work}/prefix)

function(run)
    execute_process(COMMAND ${ARGN} RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE output)
    set(result ${result} PARENT_SCOPE)
    set(output "${output}" PARENT_SCOPE)
endfunction()

function(run_well)
    run(${ARGN})
    if(NOT result EQUAL 0)
        string(REPLACE ";" " " command "${ARGN}")
        message(FATAL_ERROR "${command}\n${output}")
    endif()
    set(output "${output}" PARENT_SCOPE)
endfunction()

file(REMOVE_RECURSE ${work})
file(MAKE_DIRECTORY ${work})

# ---- INS-01: what is installed ----

run_well(${CMAKE_COMMAND} --install ${BUILD} --config ${CONFIG} --prefix ${prefix})

string(TOLOWER "${CONFIG}" config)
set(expected
    ${LIBDIR}/${LIBRARY}
    include/ironbark/ironbark.h
    include/ironbark/error.h
    bin/ib_bridge
    ${LIBDIR}/cmake/IRONBark/IRONBarkConfig.cmake
    ${LIBDIR}/cmake/IRONBark/IRONBarkConfigVersion.cmake
    ${LIBDIR}/cmake/IRONBark/IRONBarkTargets.cmake
    ${LIBDIR}/cmake/IRONBark/IRONBarkTargets-${config}.cmake
)
file(GLOB_RECURSE installed RELATIVE ${prefix} ${prefix}/*)
foreach(file IN LISTS expected)
    if(NOT file IN_LIST installed)
        message(FATAL_ERROR "INS-01: '${file}' is not installed. Installed: ${installed}")
    endif()
endforeach()

# Nothing else of IRONBark: no static library, no internal header, no test, nothing of Unity.
list(REMOVE_ITEM installed ${expected})
set(others ${installed})
list(FILTER others EXCLUDE REGEX "^(${LIBDIR}/libsharedmemory\\.|${LIBDIR}/cmake/SharedMemory/|include/sharedmemory/|bin/sm_cleanup$)")
if(others)
    message(FATAL_ERROR "INS-01: installed, and not expected: ${others}")
endif()

# ---- INS-04: the SharedMemory that was pulled comes with it ----

if(PULLED)
    foreach(file IN ITEMS ${LIBDIR}/cmake/SharedMemory/SharedMemoryConfig.cmake include/sharedmemory/sharedmemory.h bin/sm_cleanup)
        if(NOT file IN_LIST installed)
            message(FATAL_ERROR "INS-04: '${file}' of SharedMemory is not installed. Installed: ${installed}")
        endif()
    endforeach()

    # A second time in the same folder: the SharedMemory that is there is the same one.
    run_well(${CMAKE_COMMAND} --install ${BUILD} --config ${CONFIG} --prefix ${prefix})
elseif(installed)
    message(FATAL_ERROR "INS-04: SharedMemory was not pulled, and is installed: ${installed}")
endif()

# ---- INS-03: the installed bridge finds its library ----

run_well(${prefix}/bin/ib_bridge --version)
if(NOT output STREQUAL "ib_bridge ${VERSION}\n")
    message(FATAL_ERROR "INS-03: ib_bridge --version says '${output}'")
endif()

# ---- INS-02: a project of its own ----

set(found -DCMAKE_PREFIX_PATH=${prefix})
if(NOT PULLED)
    list(APPEND found -DSharedMemory_DIR=${SHAREDMEMORY_DIR})
endif()
set(built_as -G ${GENERATOR} -DCMAKE_BUILD_TYPE=${CONFIG} -DCMAKE_C_COMPILER=${COMPILER} -DCMAKE_C_FLAGS=${FLAGS})

run_well(${CMAKE_COMMAND} -S ${SOURCE}/project/tests/install/consumer -B ${work}/consumer ${found} ${built_as})
run_well(${CMAKE_COMMAND} --build ${work}/consumer --config ${CONFIG})

# Built from the installed files, and not from the build folder of IRONBark.
file(STRINGS ${work}/consumer/CMakeCache.txt found_at REGEX "^(IRONBark|SharedMemory)_DIR:")
if(NOT found_at MATCHES "IRONBark_DIR:PATH=${prefix}/")
    message(FATAL_ERROR "INS-02: IRONBark was not found in the installed files: ${found_at}")
endif()
if(PULLED AND NOT found_at MATCHES "SharedMemory_DIR:PATH=${prefix}/")
    message(FATAL_ERROR "INS-04: SharedMemory was not found beside IRONBark: ${found_at}")
endif()

string(RANDOM LENGTH 8 ALPHABET 0123456789 number)
set(topic in${number}_1)
file(WRITE ${work}/battery.json "{\"version\": 2, \"name\": \"${topic}\", \"fields\": [{\"name\": \"level\", \"type\": \"int\", \"default\": 80}]}\n")

find_program(monitor monitor PATHS ${work}/consumer ${work}/consumer/${CONFIG} NO_DEFAULT_PATH)
run_well(${monitor} ${topic} ${work}/battery.json)
if(NOT output STREQUAL "level: 80\n")
    message(FATAL_ERROR "INS-02: the program says '${output}'")
endif()

# ---- INS-05: the version that a project asks for ----

foreach(wanted IN ITEMS 2 2.0 ${VERSION} 1 3 2.1)
    file(WRITE ${work}/versions/CMakeLists.txt "
cmake_minimum_required(VERSION 3.18)
project(versions C)
find_package(IRONBark ${wanted} CONFIG QUIET)
message(STATUS \"found: \${IRONBark_FOUND}\")
")
    file(REMOVE_RECURSE ${work}/versions/build)
    run_well(${CMAKE_COMMAND} -S ${work}/versions -B ${work}/versions/build ${found} ${built_as})

    set(is_right OFF)
    if(wanted MATCHES "^2" AND NOT wanted VERSION_GREATER VERSION)
        set(is_right ON)
    endif()
    if(is_right AND NOT output MATCHES "found: 1" OR NOT is_right AND NOT output MATCHES "found: 0")
        message(FATAL_ERROR "INS-05: IRONBark ${VERSION} asked as ${wanted}:\n${output}")
    endif()
endforeach()

# ---- INS-06: another SharedMemory is never replaced ----

if(PULLED)
    set(other ${work}/other)
    set(theirs ${other}/${LIBDIR}/cmake/SharedMemory/SharedMemoryConfigVersion.cmake)
    file(WRITE ${theirs} "set(PACKAGE_VERSION \"2.9.0\")\n")

    run(${CMAKE_COMMAND} --install ${BUILD} --config ${CONFIG} --prefix ${other})
    file(READ ${theirs} content)
    file(GLOB_RECURSE installed RELATIVE ${other} ${other}/*)
    list(LENGTH installed count)
    # CMake cuts a long message into lines, at a place that depends on its version.
    string(REGEX REPLACE "[ \n]+" " " said "${output}")
    if(result EQUAL 0 OR NOT said MATCHES "it is not replaced" OR NOT content STREQUAL "set(PACKAGE_VERSION \"2.9.0\")\n" OR NOT count EQUAL 1)
        message(FATAL_ERROR "INS-06: installed over another SharedMemory (${result}; there: ${installed}):\n${output}")
    endif()
endif()

message(STATUS "installed and used: ${prefix}")
