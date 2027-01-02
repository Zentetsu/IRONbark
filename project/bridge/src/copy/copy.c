/*
 * copy.c — on the machine of a guest: the copy of a topic of another machine, that the bridge hosts and keeps up to date.
 *
 * Spec: docs/spec/4 - Remote Protocol.md, §1 and §5.
 */
#include "copy/copy.h"

#include <stdlib.h>

#include "definition/definition.h"
#include "error/error.h"
#include "values/values.h"

struct ib_bridge_copy {
    sm_t* sm;
    ib_bridge_values_t* values;
};

ib_err_t ib_bridge_copy_start(const char* definition, size_t length, ib_bridge_copy_t** copy) {
    ib_error_clear_message();

    ib_bridge_copy_t* result = calloc(1, sizeof(*result));
    if (!result) return ib_error_refuse(IB_ERR_NO_MEMORY, "The copy of a topic: not enough memory");

    const uint8_t* bytes = NULL;
    size_t size = 0;
    bool any = false;

    ib_err_t err = ib_bridge_definition_create(definition, length, &result->sm);
    if (err == IB_OK) err = ib_bridge_values_plan(result->sm, &result->values);
    /* A numpy field of a new copy holds zeros, not none: taken as known, they are never sent as the write of a guest. */
    if (err == IB_OK) err = ib_bridge_copy_changes(result, &bytes, &size, &any);
    if (err != IB_OK) {
        ib_bridge_copy_stop(result);
        return err;
    }

    *copy = result;
    return IB_OK;
}

void ib_bridge_copy_stop(ib_bridge_copy_t* copy) {
    if (!copy) return;

    ib_bridge_values_free(copy->values);
    sm_close(copy->sm);
    free(copy);
}

ib_err_t ib_bridge_copy_write(ib_bridge_copy_t* copy, const uint8_t* bytes, size_t size) { return ib_bridge_values_write(copy->values, copy->sm, bytes, size); }

ib_err_t ib_bridge_copy_read(ib_bridge_copy_t* copy, const uint8_t** bytes, size_t* size) { return ib_bridge_values_read(copy->values, copy->sm, bytes, size); }

ib_err_t ib_bridge_copy_changes(ib_bridge_copy_t* copy, const uint8_t** bytes, size_t* size, bool* any) { return ib_bridge_values_changes(copy->values, copy->sm, bytes, size, any); }
