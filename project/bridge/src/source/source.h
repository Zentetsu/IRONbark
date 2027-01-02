/*
 * source.h — on the machine of the host: a topic that the bridge reads as a guest, to send it to another machine.
 *
 * Spec: docs/spec/4 - Remote Protocol.md, §1 and §5.
 * Internal: not installed.
 */
#ifndef IB_BRIDGE_SOURCE_H
#define IB_BRIDGE_SOURCE_H

#include <stddef.h>
#include <stdint.h>

#include "ironbark/ironbark.h"

typedef struct ib_bridge_source ib_bridge_source_t;

/**
 * Open a topic of this machine as a guest, with one look.
 * @param name The name of the topic.
 * @param source The source; to end with ib_bridge_source_close. Left untouched when the function fails.
 * @return IB_ERR_HOST_ABSENT when no host has the topic on this machine; IB_ERR_SHAREDMEMORY; IB_ERR_NO_MEMORY.
 */
ib_err_t ib_bridge_source_open(const char* name, ib_bridge_source_t** source);

/**
 * End a source.
 * @param source NULL is accepted.
 */
void ib_bridge_source_close(ib_bridge_source_t* source);

/**
 * Give the definition of the topic: what the other machine makes its copy from.
 * @param source The source.
 * @param length The length of the text.
 * @return The JSON text, ended by a zero; good until ib_bridge_source_close.
 */
const char* ib_bridge_source_definition(const ib_bridge_source_t* source, size_t* length);

/**
 * Read the values of the topic, all from the same moment, as one block (values.h).
 * @param source The source.
 * @param bytes The block; good until the next call on the source.
 * @param size Its size.
 * @return IB_OK; IB_ERR_HOST_ABSENT when the host is gone, or came back with other fields: the source is to close, and
 *         to open again; IB_ERR_SHAREDMEMORY.
 */
ib_err_t ib_bridge_source_read(ib_bridge_source_t* source, const uint8_t** bytes, size_t* size);

/**
 * Read the values of the topic, all from the same moment, and give as one block those the other machine does not hold
 * yet (ib_bridge_values_changes): at the first call, every field that is not none.
 * @param source The source.
 * @param bytes The block; good until the next call on the source.
 * @param size Its size.
 * @param any true when the block has at least one value: it is to be sent.
 * @return As ib_bridge_source_read.
 */
ib_err_t ib_bridge_source_changes(ib_bridge_source_t* source, const uint8_t** bytes, size_t* size, bool* any);

/**
 * Forget what the other machine holds: the next ib_bridge_source_changes gives every field that is not none.
 * @param source The source.
 */
void ib_bridge_source_forget(ib_bridge_source_t* source);

/**
 * Write values into the topic: those a guest of another machine wrote on its copy (spec 4 §6).
 * @param source The source.
 * @param bytes The block.
 * @param size Its size.
 * @return As ib_bridge_values_write.
 */
ib_err_t ib_bridge_source_write(ib_bridge_source_t* source, const uint8_t* bytes, size_t size);

#endif /* IB_BRIDGE_SOURCE_H */
