cmake_minimum_required(VERSION 3.18)

# -----------------------------------------------------------------------------
# The bridge (docs/ARCHITECTURE.md): a static library, for the ib_bridge program
# and for the tests. It uses the internal modules of the node library (the
# errors, the names, the lines of the request list), hence ironbark_static.
# -----------------------------------------------------------------------------
set(BRIDGE_SRC_DIR ${CMAKE_CURRENT_SOURCE_DIR}/src)

add_library(ironbark_bridge STATIC
    # requests — spec 4 §5
    ${BRIDGE_SRC_DIR}/requests/requests.c
    # measures — spec 4 §9: the status
    ${BRIDGE_SRC_DIR}/measures/measures.c
    # definition, values — what two bridges exchange about a topic
    ${BRIDGE_SRC_DIR}/definition/definition.c
    ${BRIDGE_SRC_DIR}/values/values.c
    # source — the topic on the machine of its host
    ${BRIDGE_SRC_DIR}/source/source.c
    # copy — the topic on the machine of a guest
    ${BRIDGE_SRC_DIR}/copy/copy.c
    # digest, proof — spec 4 §3: SHA-256 and HMAC, and what proves the key of a group
    ${BRIDGE_SRC_DIR}/digest/digest.c
    ${BRIDGE_SRC_DIR}/proof/proof.c
    # wire — the messages between two bridges, as bytes; spec 4 §8
    ${BRIDGE_SRC_DIR}/wire/wire.c
    # net, connection — the sockets, and the messages that go through one
    ${BRIDGE_SRC_DIR}/net/net.c
    ${BRIDGE_SRC_DIR}/connection/connection.c
    # discovery — spec 4 §4: how bridges find each other
    ${BRIDGE_SRC_DIR}/discovery/discovery.c
    # event — what the program is told
    ${BRIDGE_SRC_DIR}/event/event.c
    # imports, exports — the topics wanted here, the topics wanted by other bridges
    ${BRIDGE_SRC_DIR}/imports/imports.c
    ${BRIDGE_SRC_DIR}/exports/exports.c
    # link — the bridge itself: the peers, and one round of work
    ${BRIDGE_SRC_DIR}/link/link.c
)

target_include_directories(ironbark_bridge PUBLIC ${BRIDGE_SRC_DIR})
target_link_libraries(ironbark_bridge PUBLIC ironbark_static)
