/*
 * error.h — public API: the error codes (ib_err_t).
 *
 * Spec: docs/spec/5 - Error Definition.md.
 * Public: installed with the library, included by ironbark.h.
 */
#ifndef IB_ERROR_H
#define IB_ERROR_H

/* ---- Success ---- */

#define IB_OK 0x0

/* ---- Category 1: connection ---- */

#define IB_ERR_HOST_ABSENT 0x100
#define IB_ERR_ALREADY_HOSTED 0x101

/* ---- Category 2: definition ---- */

#define IB_ERR_UNKNOWN_TOPIC 0x200
#define IB_ERR_UNKNOWN_FIELD 0x201
#define IB_ERR_NAME_MISMATCH 0x202
#define IB_ERR_INVALID_FILE 0x203
#define IB_ERR_TOPIC_EXISTS 0x204
#define IB_ERR_INVALID_NAME 0x205

/* ---- Category 3: SharedMemory ---- */

#define IB_ERR_SHAREDMEMORY 0x300

/* ---- Category 4: system ---- */

#define IB_ERR_NO_MEMORY 0x400
#define IB_ERR_INVALID_ARGUMENT 0x401

/** An error code of IRONBark: IB_OK, or one of the IB_ERR_ values. */
typedef int ib_err_t;

#endif /* IB_ERROR_H */
