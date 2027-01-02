/*
 * error.h — internal: turns a code of SharedMemory into a code of IRONBark, and keeps the last code of SharedMemory of
 * the thread.
 *
 * Spec: docs/spec/5 - Error Definition.md, §3 and §4.
 * Internal: not installed.
 */
#ifndef IB_SRC_ERROR_H
#define IB_SRC_ERROR_H

#include "ironbark/ironbark.h"

/** The longest message kept, its final zero included; a longer one is cut. */
#define IB_ERROR_MESSAGE_SIZE 512

/**
 * Keep a code of SharedMemory as the last one of this thread: what ib_last_sm_error gives.
 * @param code The code of SharedMemory.
 */
void ib_error_keep_sm(sm_err_t code);

/**
 * Turn the code a function of SharedMemory returned into the code IRONBark gives (spec 5 §4). When the result is
 * IB_ERR_SHAREDMEMORY, the code of SharedMemory is kept for ib_last_sm_error; otherwise what is kept does not change.
 * @param code The code of SharedMemory.
 * @return IB_OK for SM_ERR_OK; IB_ERR_HOST_ABSENT when the producer is not there (not found, not initialized, closed,
 *         abandoned, restarting); IB_ERR_ALREADY_HOSTED; IB_ERR_UNKNOWN_FIELD; IB_ERR_SHAREDMEMORY for every other code.
 */
ib_err_t ib_error_from_sm(sm_err_t code);

/**
 * Keep a message that says why a call is refused, as the last one of this thread (what ib_last_error_message gives),
 * and give back the code: written
 * `return ib_error_refuse(IB_ERR_INVALID_FILE, "...", ...);`.
 * @param code The code the caller returns.
 * @param format The message, as for printf.
 * @return code.
 */
ib_err_t ib_error_refuse(ib_err_t code, const char* format, ...) __attribute__((format(printf, 2, 3)));

/**
 * Forget the message of this thread: called at the start of a function that may refuse.
 */
void ib_error_clear_message(void);

#endif /* IB_SRC_ERROR_H */
