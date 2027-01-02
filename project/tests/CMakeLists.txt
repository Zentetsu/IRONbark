# -----------------------------------------------------------------------------
# One test program per module: project/tests/<module>/test_<module>.c
#
# Each links the static library, so it can call the module's internal functions.
# A Unity program's exit code is its number of failed tests; CTest uses it as is,
# so a failure is never hidden (no output matching).
# -----------------------------------------------------------------------------
# A test never starts the real cleanup utility of SharedMemory, nor a bridge with the settings of the user. Each program
# says it too, for who runs it without CTest.
set(IB_TEST_ENVIRONMENT "SM_CLEANUP_PATH=;IB_BRIDGE_PATH=")

set(IB_TEST_MODULES
    error
    file
    machine
    presence
    topic
    node
    api
)

find_package(Threads REQUIRED)

foreach(module IN LISTS IB_TEST_MODULES)
    add_executable(test_${module} ${CMAKE_CURRENT_SOURCE_DIR}/${module}/test_${module}.c)
    target_link_libraries(test_${module} PRIVATE ironbark_static unity Threads::Threads)
    add_test(NAME test_${module} COMMAND test_${module})
    set_tests_properties(test_${module} PROPERTIES TIMEOUT 180 ENVIRONMENT "${IB_TEST_ENVIRONMENT}")
endforeach()

# The digests, the messages and the connection of the bridge: bytes and local sockets only, no request list.
foreach(module IN ITEMS digest wire connection)
    add_executable(test_${module} ${CMAKE_CURRENT_SOURCE_DIR}/${module}/test_${module}.c)
    target_link_libraries(test_${module} PRIVATE ironbark_bridge ironbark_static unity)
    add_test(NAME test_${module} COMMAND test_${module})
    set_tests_properties(test_${module} PROPERTIES TIMEOUT 180 ENVIRONMENT "${IB_TEST_ENVIRONMENT}")
endforeach()

# -----------------------------------------------------------------------------
# The tests that host the request list or the status of the bridge: one of each per machine, so
# they never run at the same time (RESOURCE_LOCK).
#   request — the node's side and the bridge's side together, in one process
#   bridge  — the ib_bridge program, started by the test
#   auto    — the same, started by the nodes of the test
#   copy    — a topic read on one side and copied on the other, and the two with the list
#   link    — one bridge in the test, which is the other bridge itself, on a socket
#   status  — the two sides of the status together, in one process
# -----------------------------------------------------------------------------
foreach(module IN ITEMS request bridge auto copy link status)
    add_executable(test_${module} ${CMAKE_CURRENT_SOURCE_DIR}/${module}/test_${module}.c)
    target_link_libraries(test_${module} PRIVATE ironbark_bridge ironbark_static unity Threads::Threads)
    add_test(NAME test_${module} COMMAND test_${module})
    set_tests_properties(test_${module} PROPERTIES TIMEOUT 180 ENVIRONMENT "${IB_TEST_ENVIRONMENT}" RESOURCE_LOCK request_list)
endforeach()

foreach(module IN ITEMS bridge auto)
    target_compile_definitions(test_${module} PRIVATE IB_BRIDGE_PROGRAM="$<TARGET_FILE:ib_bridge>")
    add_dependencies(test_${module} ib_bridge)
endforeach()

# -----------------------------------------------------------------------------
# install — `cmake --install` in a folder of the build, then a project of its own built from what was installed
# (install/test_install.cmake). That project is built as IRONBark was: a library with the sanitizers needs a program
# with them.
# -----------------------------------------------------------------------------
set(ib_install_flags "")
if(CMAKE_BUILD_TYPE STREQUAL "Debug")
    set(ib_install_flags "-fsanitize=address,undefined")
endif()

add_test(NAME test_install COMMAND ${CMAKE_COMMAND}
    -DBUILD=${CMAKE_BINARY_DIR}
    -DSOURCE=${CMAKE_SOURCE_DIR}
    -DCONFIG=$<CONFIG>
    -DGENERATOR=${CMAKE_GENERATOR}
    -DCOMPILER=${CMAKE_C_COMPILER}
    -DFLAGS=${ib_install_flags}
    -DLIBDIR=${CMAKE_INSTALL_LIBDIR}
    -DLIBRARY=$<TARGET_FILE_NAME:ironbark>
    -DVERSION=${PROJECT_VERSION}
    -DPULLED=${IB_SHAREDMEMORY_IS_PULLED}
    -DSHAREDMEMORY_DIR=${SharedMemory_DIR}
    -P ${CMAKE_CURRENT_SOURCE_DIR}/install/test_install.cmake
)
set_tests_properties(test_install PROPERTIES TIMEOUT 180 ENVIRONMENT "${IB_TEST_ENVIRONMENT}" RESOURCE_LOCK request_list)
