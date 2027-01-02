/*
 * definition.c — the definition of a topic as a text: taken from an open shared memory, and made into a new one.
 *
 * Spec: docs/spec/4 - Remote Protocol.md, §5.
 */
#include "definition/definition.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "error/error.h"

ib_err_t ib_bridge_definition_of(sm_t* sm, char** text, size_t* length) {
    size_t needed = 0;

    /* Asked once for its length, then for the text. */
    sm_err_t code = sm_definition(sm, NULL, 0, &needed);
    if (code != SM_ERR_SIZE_OVERFLOW && code != SM_ERR_OK) return ib_error_refuse(ib_error_from_sm(code), "The definition of a topic can't be read");

    char* result = malloc(needed + 1);
    if (!result) return ib_error_refuse(IB_ERR_NO_MEMORY, "The definition of a topic: not enough memory");

    code = sm_definition(sm, result, needed + 1, &needed);
    if (code != SM_ERR_OK) {
        free(result);
        return ib_error_refuse(ib_error_from_sm(code), "The definition of a topic can't be read");
    }

    *text = result;
    *length = needed;
    return IB_OK;
}

ib_err_t ib_bridge_definition_create(const char* text, size_t length, sm_t** sm) {
    const char* folder = getenv("TMPDIR");
    char path[PATH_MAX];

    if (!folder || !folder[0]) folder = "/tmp";
    if (snprintf(path, sizeof(path), "%s/ironbark_XXXXXX", folder) >= (int)sizeof(path)) return ib_error_refuse(IB_ERR_INVALID_FILE, "The folder of temporary files has too long a name");

    int descriptor = mkstemp(path);
    if (descriptor == -1) return ib_error_refuse(IB_ERR_INVALID_FILE, "No temporary file can be made in '%s': %s", folder, strerror(errno));

    size_t written = 0;
    while (written < length) {
        ssize_t count = write(descriptor, text + written, length - written);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) break;
        written += (size_t)count;
    }
    bool complete = close(descriptor) == 0 && written == length;

    sm_t* result = NULL;
    sm_err_t code = complete ? sm_create(path, &result) : SM_ERR_OK;
    unlink(path);

    if (!complete) return ib_error_refuse(IB_ERR_INVALID_FILE, "The temporary file '%s' can't be written", path);
    if (code == SM_ERR_ALREADY_EXISTS) return ib_error_refuse(IB_ERR_ALREADY_HOSTED, "A running host has this name already");
    if (code != SM_ERR_OK) return ib_error_refuse(ib_error_from_sm(code), "The definition is refused: %s", sm_last_error_message());

    *sm = result;
    return IB_OK;
}
