/*
 * error.c — turns a code of SharedMemory into a code of IRONBark, and keeps the last code of SharedMemory of the thread.
 *
 * Spec: docs/spec/5 - Error Definition.md, §3 and §4.
 */
#include "error/error.h"

#include <stdarg.h>
#include <stdio.h>

/* One per thread: a node is used by one thread (D-11), and two threads with a node each must not mix their codes. */
static _Thread_local sm_err_t last_sm_error = SM_ERR_OK;
static _Thread_local char last_message[IB_ERROR_MESSAGE_SIZE] = "";

/* ---- Internal ---- */

void ib_error_keep_sm(sm_err_t code) { last_sm_error = code; }

ib_err_t ib_error_from_sm(sm_err_t code) {
    switch (code) {
        case SM_ERR_OK:
            return IB_OK;

        /* The five ways a producer is missing are one case for a program: the host is not there (D-04). */
        case SM_ERR_NOT_FOUND:
        case SM_ERR_NOT_INITIALIZED:
        case SM_ERR_CLOSED:
        case SM_ERR_ABANDONED:
        case SM_ERR_RESTARTING:
            return IB_ERR_HOST_ABSENT;

        case SM_ERR_ALREADY_EXISTS:
            return IB_ERR_ALREADY_HOSTED;

        case SM_ERR_FIELD_NOT_FOUND:
            return IB_ERR_UNKNOWN_FIELD;

        default:
            ib_error_keep_sm(code);
            return IB_ERR_SHAREDMEMORY;
    }
}

ib_err_t ib_error_refuse(ib_err_t code, const char* format, ...) {
    va_list args;

    va_start(args, format);
    vsnprintf(last_message, sizeof(last_message), format, args);
    va_end(args);

    return code;
}

void ib_error_clear_message(void) { last_message[0] = '\0'; }

/* ---- Public ---- */

sm_err_t ib_last_sm_error(void) { return last_sm_error; }

const char* ib_last_error_message(void) { return last_message; }
