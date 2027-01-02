/*
 * definition.h — the definition of a topic as a text: taken from an open shared memory, and made into a new one.
 *
 * Spec: docs/spec/4 - Remote Protocol.md, §5.
 * Internal: not installed.
 */
#ifndef IB_BRIDGE_DEFINITION_H
#define IB_BRIDGE_DEFINITION_H

#include <stddef.h>

#include "ironbark/ironbark.h"

/**
 * Give the definition of an open shared memory: the JSON text of sm_definition.
 * @param sm The shared memory.
 * @param text The text, ended by a zero; to free. Left untouched when the function fails.
 * @param length Its length.
 * @return IB_OK; IB_ERR_NO_MEMORY; IB_ERR_SHAREDMEMORY.
 */
ib_err_t ib_bridge_definition_of(sm_t* sm, char** text, size_t* length);

/**
 * Create a shared memory from the text of its definition and host it. SharedMemory takes the path of a file: the text
 * goes through a temporary one, removed as soon as it is read.
 * @param text The definition.
 * @param length Its length.
 * @param sm The shared memory; to end with sm_close. Left untouched when the function fails.
 * @return IB_ERR_ALREADY_HOSTED when a running host has the name; IB_ERR_SHAREDMEMORY for a text that SharedMemory
 *         refuses; IB_ERR_INVALID_FILE when no temporary file can be made. ib_last_error_message says why.
 */
ib_err_t ib_bridge_definition_create(const char* text, size_t length, sm_t** sm);

#endif /* IB_BRIDGE_DEFINITION_H */
