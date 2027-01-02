cmake_minimum_required(VERSION 3.18)

# The bridge program: one per machine (docs/spec/4 - Remote Protocol.md).
add_executable(ib_bridge main.c)

target_compile_definitions(ib_bridge PRIVATE IB_BRIDGE_VERSION="${PROJECT_VERSION}")
target_link_libraries(ib_bridge PRIVATE ironbark_bridge)

# Installed: a node finds it through PATH (spec 4 §2). It looks for SharedMemory as the library does.
file(RELATIVE_PATH ib_bridge_to_libraries "/${CMAKE_INSTALL_BINDIR}" "/${CMAKE_INSTALL_LIBDIR}")
set_target_properties(ib_bridge PROPERTIES
    INSTALL_RPATH "${IB_INSTALL_ORIGIN}/${ib_bridge_to_libraries}"
    INSTALL_RPATH_USE_LINK_PATH ON
)

install(TARGETS ib_bridge
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)
