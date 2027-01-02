/*
 * source.c — on the machine of the host: a topic that the bridge reads as a guest, to send it to another machine.
 *
 * Spec: docs/spec/4 - Remote Protocol.md, §1 and §5.
 */
#include "source/source.h"

#include <stdlib.h>

#include "definition/definition.h"
#include "error/error.h"
#include "values/values.h"

struct ib_bridge_source {
    sm_t* sm;
    char* definition;
    size_t definition_length;
    ib_bridge_values_t* values;
};

/* The codes of SharedMemory that all say, for a guest: the host is not there, or is another one now. */
static ib_err_t host_error(sm_err_t code, const char* what) {
    if (code == SM_ERR_HASH_MISMATCH || code == SM_ERR_INVALID_STATE) return ib_error_refuse(IB_ERR_HOST_ABSENT, "%s: its host is gone", what);
    return ib_error_refuse(ib_error_from_sm(code), "%s", what);
}

ib_err_t ib_bridge_source_open(const char* name, ib_bridge_source_t** source) {
    ib_error_clear_message();

    ib_bridge_source_t* result = calloc(1, sizeof(*result));
    if (!result) return ib_error_refuse(IB_ERR_NO_MEMORY, "The topic '%s': not enough memory", name);

    sm_open_options_t options = SM_OPEN_OPTIONS_DEFAULT;
    options.wait_timeout_ms = 0;
    options.follow_restarts = false;

    sm_err_t code = sm_open_name(name, &options, &result->sm);
    if (code != SM_ERR_OK) {
        result->sm = NULL;
        ib_bridge_source_close(result);
        return host_error(code, "The topic can't be opened");
    }

    ib_err_t err = ib_bridge_definition_of(result->sm, &result->definition, &result->definition_length);
    if (err == IB_OK) err = ib_bridge_values_plan(result->sm, &result->values);
    if (err != IB_OK) {
        ib_bridge_source_close(result);
        return err;
    }

    *source = result;
    return IB_OK;
}

void ib_bridge_source_close(ib_bridge_source_t* source) {
    if (!source) return;

    ib_bridge_values_free(source->values);
    free(source->definition);
    sm_close(source->sm);
    free(source);
}

const char* ib_bridge_source_definition(const ib_bridge_source_t* source, size_t* length) {
    if (length) *length = source->definition_length;
    return source->definition;
}

ib_err_t ib_bridge_source_read(ib_bridge_source_t* source, const uint8_t** bytes, size_t* size) {
    /* One look at the host first: a read of its fields alone may not see that it is gone (spec 3). */
    sm_err_t code = sm_ping(source->sm);
    if (code != SM_ERR_OK) return host_error(code, "The topic can't be read");

    return ib_bridge_values_read(source->values, source->sm, bytes, size);
}

ib_err_t ib_bridge_source_changes(ib_bridge_source_t* source, const uint8_t** bytes, size_t* size, bool* any) {
    sm_err_t code = sm_ping(source->sm);
    if (code != SM_ERR_OK) return host_error(code, "The topic can't be read");

    return ib_bridge_values_changes(source->values, source->sm, bytes, size, any);
}

void ib_bridge_source_forget(ib_bridge_source_t* source) { ib_bridge_values_forget(source->values); }

ib_err_t ib_bridge_source_write(ib_bridge_source_t* source, const uint8_t* bytes, size_t size) {
    sm_err_t code = sm_ping(source->sm);
    if (code != SM_ERR_OK) return host_error(code, "The topic can't be written");

    /* The topic is the reference: what it holds for these fields goes back to the copy. */
    return ib_bridge_values_write_to_confirm(source->values, source->sm, bytes, size);
}
