/*
 * machine.h — internal: reads the file of the machine, ~/.ironbark/bridge.json, and checks it; gives a plain description
 * of it. Starts nothing.
 *
 * Spec: docs/spec/4 - Remote Protocol.md, §2.
 * Internal: not installed. Knows neither SharedMemory nor a socket (docs/ARCHITECTURE.md). Used by the node, which tells
 * that the file is wrong, and by the program ib_bridge, which does what it says.
 */
#ifndef IB_SRC_MACHINE_H
#define IB_SRC_MACHINE_H

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ironbark/error.h"

/* ---- Defines ---- */

/** The folder of IRONBark in the home folder of the user. */
#define IB_MACHINE_FOLDER ".ironbark"
/** The file of the machine, in this folder. */
#define IB_MACHINE_FILE "bridge.json"
/** The size of a path, its final zero included. */
#define IB_MACHINE_PATH_SIZE PATH_MAX

/** The TCP port of a bridge, when nobody gives one. */
#define IB_MACHINE_DEFAULT_PORT 47800
/** How long a bridge that a node started goes on without a node, in seconds (D-41), and the longest that can be asked. */
#define IB_MACHINE_DEFAULT_STOP_AFTER 10
#define IB_MACHINE_STOP_AFTER_MAX 1000000
/** The longest name of a machine of the network, its final zero included. */
#define IB_MACHINE_HOST_SIZE 254

/* ---- Types ---- */

/** What the file of the machine says. */
typedef struct {
    char* group;
    char* key_file; /* an absolute path, if the home folder is one; NULL: the group has no key */
    uint16_t port;
    char** peers; /* each "<host>[:<port>]" */
    size_t peer_count;
    bool discovery;
    int64_t stop_after_ms;
} ib_machine_t;

/* ---- Functions ---- */

/**
 * Give the path of a file of the folder of IRONBark: $HOME/.ironbark/<name>.
 * @param name The name of the file.
 * @param path The path.
 * @return false when HOME is not set, or too long: there is no such file.
 */
bool ib_machine_path(const char* name, char path[IB_MACHINE_PATH_SIZE]);

/**
 * Read the file of the machine and check it. The key file is not looked at.
 * @param path The path of the file. A "key_file" that is relative is relative to its folder.
 * @param machine The description; to end with ib_machine_free. Left untouched when the function fails.
 * @return IB_ERR_INVALID_FILE for a file that is missing, unreadable, badly formed, or that breaks a rule of spec 4 §2;
 *         IB_ERR_NO_MEMORY. ib_last_error_message says why, with the path of the file.
 */
ib_err_t ib_machine_read(const char* path, ib_machine_t** machine);

/**
 * End a description.
 * @param machine The description; NULL is accepted.
 */
void ib_machine_free(ib_machine_t* machine);

/**
 * Read the address of a bridge, as the user writes it: "<host>[:<port>]". Only the text is looked at.
 * @param text The text.
 * @param default_port The port when the text has none.
 * @param host The IPv4 address or the name of the machine; left untouched when the function fails.
 * @param port Its port; left untouched when the function fails.
 * @return IB_OK; IB_ERR_INVALID_ARGUMENT. ib_last_error_message says why.
 */
ib_err_t ib_machine_read_address(const char* text, uint16_t default_port, char host[IB_MACHINE_HOST_SIZE], uint16_t* port);

#endif /* IB_SRC_MACHINE_H */
