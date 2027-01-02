/*
 * copy.h — on the machine of a guest: the copy of a topic of another machine, that the bridge hosts and keeps up to date.
 *
 * Spec: docs/spec/4 - Remote Protocol.md, §1 and §5.
 * Internal: not installed.
 */
#ifndef IB_BRIDGE_COPY_H
#define IB_BRIDGE_COPY_H

#include <stddef.h>
#include <stdint.h>

#include "ironbark/ironbark.h"

typedef struct ib_bridge_copy ib_bridge_copy_t;

/**
 * Create the copy of a topic and host it: a shared memory with the name and the fields of the definition. Its fields
 * hold none until values are written.
 * @param definition The definition of the topic, as the machine of its host gave it (ib_bridge_source_definition).
 * @param length The length of the text.
 * @param copy The copy; to end with ib_bridge_copy_stop. Left untouched when the function fails.
 * @return IB_ERR_ALREADY_HOSTED when a host of this machine has the topic: no copy is made; IB_ERR_SHAREDMEMORY for a
 *         definition that SharedMemory refuses; IB_ERR_INVALID_FILE; IB_ERR_NO_MEMORY. ib_last_error_message says why.
 */
ib_err_t ib_bridge_copy_start(const char* definition, size_t length, ib_bridge_copy_t** copy);

/**
 * End a copy: its guests see that the host is not there.
 * @param copy NULL is accepted.
 */
void ib_bridge_copy_stop(ib_bridge_copy_t* copy);

/**
 * Write the values received from the machine of the host, all together (values.h).
 * @param copy The copy.
 * @param bytes The block.
 * @param size Its size.
 * @return As ib_bridge_values_write.
 */
ib_err_t ib_bridge_copy_write(ib_bridge_copy_t* copy, const uint8_t* bytes, size_t size);

/**
 * Read the values of the copy as one block: to find what a guest wrote on it (spec 4 §6).
 * @param copy The copy.
 * @param bytes The block; good until the next call on the copy.
 * @param size Its size.
 * @return As ib_bridge_values_read.
 */
ib_err_t ib_bridge_copy_read(ib_bridge_copy_t* copy, const uint8_t** bytes, size_t* size);

/**
 * Give as one block what the guests wrote on the copy since the last call (ib_bridge_values_changes): neither the
 * values received from the machine of the host, nor what a new copy holds.
 * @param copy The copy.
 * @param bytes The block; good until the next call on the copy.
 * @param size Its size.
 * @param any true when the block has at least one value: it is to be sent.
 * @return As ib_bridge_values_read.
 */
ib_err_t ib_bridge_copy_changes(ib_bridge_copy_t* copy, const uint8_t** bytes, size_t* size, bool* any);

#endif /* IB_BRIDGE_COPY_H */
