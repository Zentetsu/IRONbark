/*
 * values.h — the values of all the fields of a topic as one block of bytes: read from a shared memory, written to
 * another that has the same definition.
 *
 * Spec: docs/spec/4 - Remote Protocol.md, §8.
 * Internal: not installed.
 *
 * The block (numbers as the machine holds them: little-endian on every machine IRONBark runs on):
 *
 *     uint32  the number of fields
 *     then, for each field, in the order of the definition:
 *         uint8   1: a value follows; 0: the field holds none
 *         uint32  the size of the value in bytes (0 for none)
 *         bytes   the value:
 *                   int             8 bytes, int64 or uint64 as the field is signed or not
 *                   float           8 bytes, a double
 *                   bool            1 byte
 *                   string          its text, without a final zero
 *                   numpy           the data of the array
 *                   list, tuple     with declared elements: its elements, one after the other
 *                   dict, and list or tuple without: the bytes SharedMemory stores (sm_read_dict, sm_read_mixed_*)
 *
 * The baseline: what the other side is known to hold, kept per field. ib_bridge_values_changes gives only the fields that
 * differ from it: a guest that writes one field of a copy must not send back old values of the others. A field that holds
 * a value never holds none again (SharedMemory has no such write), so a block that leaves out the unchanged fields as
 * none says everything.
 */
#ifndef IB_BRIDGE_VALUES_H
#define IB_BRIDGE_VALUES_H

#include <stddef.h>
#include <stdint.h>

#include "ironbark/ironbark.h"

/* ---- Types ---- */

/** What is known of the fields of one shared memory, and the room to read them. */
typedef struct ib_bridge_values ib_bridge_values_t;

/* ---- Functions ---- */

/**
 * Prepare the reading and the writing of the values of a shared memory.
 * @param sm The shared memory.
 * @param values The result; to end with ib_bridge_values_free. Left untouched when the function fails.
 * @return IB_OK; IB_ERR_NO_MEMORY; IB_ERR_SHAREDMEMORY. ib_last_error_message says why.
 */
ib_err_t ib_bridge_values_plan(sm_t* sm, ib_bridge_values_t** values);

/**
 * End what ib_bridge_values_plan made.
 * @param values NULL is accepted.
 */
void ib_bridge_values_free(ib_bridge_values_t* values);

/**
 * Read every field, all from the same moment, as one block.
 * @param values The plan of this shared memory.
 * @param sm The shared memory.
 * @param bytes The block; good until the next call with this plan.
 * @param size Its size.
 * @return IB_OK; IB_ERR_HOST_ABSENT when the host is gone; IB_ERR_SHAREDMEMORY.
 */
ib_err_t ib_bridge_values_read(ib_bridge_values_t* values, sm_t* sm, const uint8_t** bytes, size_t* size);

/**
 * Read every field, all from the same moment, and give as one block those that differ from the baseline; the others
 * have the state 0. What was read becomes the baseline: the block is to be sent. At first the baseline is none in every
 * field.
 * @param values The plan of this shared memory.
 * @param sm The shared memory.
 * @param bytes The block; good until the next call with this plan.
 * @param size Its size.
 * @param any true when at least one field of the block has a value.
 * @return As ib_bridge_values_read. When the function fails, the baseline is left as it was.
 */
ib_err_t ib_bridge_values_changes(ib_bridge_values_t* values, sm_t* sm, const uint8_t** bytes, size_t* size, bool* any);

/**
 * Forget the baseline: none in every field. The next ib_bridge_values_changes gives every field that holds a value.
 * @param values The plan.
 */
void ib_bridge_values_forget(ib_bridge_values_t* values);

/**
 * Write the values of a block, all together. A field that holds none in the block is left as it is. The fields written
 * enter the baseline: the other side, which sent them, knows them.
 * @param values The plan of this shared memory.
 * @param sm The shared memory.
 * @param bytes The block.
 * @param size Its size.
 * @return IB_OK; IB_ERR_INVALID_ARGUMENT for a block that is not one of this definition: nothing is written;
 *         IB_ERR_HOST_ABSENT; IB_ERR_SHAREDMEMORY.
 */
ib_err_t ib_bridge_values_write(ib_bridge_values_t* values, sm_t* sm, const uint8_t* bytes, size_t size);

/**
 * Write the values of a block, as ib_bridge_values_write, into the shared memory that is the reference: the real topic.
 * The fields written are then taken as not known by the other side, so that the next ib_bridge_values_changes carries
 * what the topic holds for them. The other side thus always ends with the values of the topic, also when the host wrote
 * the same field at the same moment (spec 4 §6).
 */
ib_err_t ib_bridge_values_write_to_confirm(ib_bridge_values_t* values, sm_t* sm, const uint8_t* bytes, size_t size);

#endif /* IB_BRIDGE_VALUES_H */
