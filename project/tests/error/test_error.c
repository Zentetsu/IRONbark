/*
 * test_error.c — error codes of include/ironbark/error.h, and the last code of SharedMemory.
 *
 * Spec: docs/spec/5 - Error Definition.md.
 * Plan: docs/TEST_PLAN.md §1, ERR-01 to ERR-09.
 * One Unity test program per module; its exit code is the number of failed tests.
 */

#include <pthread.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "error/error.h"
#include "ironbark/ironbark.h"
#include "unity.h"

void setUp(void) {
    ib_error_keep_sm(SM_ERR_OK);
    ib_error_clear_message();
}
void tearDown(void) { /* This is run after EACH TEST */ }

typedef struct {
    const char* name; /* for failure messages */
    ib_err_t code;    /* the value from error.h */
    ib_err_t spec;    /* the value typed from spec 5 */
} err_row_t;

#define ROW(code, spec) {#code, code, spec}

static const err_row_t ROWS[] = {
    ROW(IB_OK, 0x000),
    ROW(IB_ERR_HOST_ABSENT, 0x100),
    ROW(IB_ERR_ALREADY_HOSTED, 0x101),
    ROW(IB_ERR_UNKNOWN_TOPIC, 0x200),
    ROW(IB_ERR_UNKNOWN_FIELD, 0x201),
    ROW(IB_ERR_NAME_MISMATCH, 0x202),
    ROW(IB_ERR_INVALID_FILE, 0x203),
    ROW(IB_ERR_SHAREDMEMORY, 0x300),
    ROW(IB_ERR_TOPIC_EXISTS, 0x204),
    ROW(IB_ERR_INVALID_NAME, 0x205),
    ROW(IB_ERR_NO_MEMORY, 0x400),
    ROW(IB_ERR_INVALID_ARGUMENT, 0x401),
};

#define ROW_COUNT (sizeof(ROWS) / sizeof(ROWS[0]))

/* ERR-01: every code has the value of spec 5. */
static void test_codes_have_the_values_of_the_spec(void) {
    for (size_t i = 0; i < ROW_COUNT; i++) {
        TEST_ASSERT_EQUAL_HEX_MESSAGE(ROWS[i].spec, ROWS[i].code, ROWS[i].name);
    }
}

/* ERR-02: no two codes have the same value. */
static void test_codes_are_all_different(void) {
    for (size_t i = 0; i < ROW_COUNT; i++) {
        for (size_t j = i + 1; j < ROW_COUNT; j++) {
            TEST_ASSERT_NOT_EQUAL_MESSAGE(ROWS[i].code, ROWS[j].code, ROWS[j].name);
        }
    }
}

/* ERR-03: ib_last_sm_error gives SM_ERR_OK at first, then the last code kept. */
static void test_last_sm_error_gives_the_last_code_kept(void) {
    TEST_ASSERT_EQUAL_HEX(SM_ERR_OK, ib_last_sm_error());

    ib_error_keep_sm(SM_ERR_TYPE_MISMATCH);
    TEST_ASSERT_EQUAL_HEX(SM_ERR_TYPE_MISMATCH, ib_last_sm_error());

    ib_error_keep_sm(SM_ERR_INVALID_SCHEMA);
    TEST_ASSERT_EQUAL_HEX(SM_ERR_INVALID_SCHEMA, ib_last_sm_error());
}

static void* other_thread(void* seen) {
    *(sm_err_t*)seen = ib_last_sm_error();
    ib_error_keep_sm(SM_ERR_INVALID_SCHEMA);
    return NULL;
}

/* ERR-04: the code is kept per thread: another thread neither sees the code of this one nor changes it. */
static void test_last_sm_error_is_per_thread(void) {
    pthread_t thread;
    sm_err_t seen = -1;

    ib_error_keep_sm(SM_ERR_TYPE_MISMATCH);

    TEST_ASSERT_EQUAL_INT(0, pthread_create(&thread, NULL, other_thread, &seen));
    TEST_ASSERT_EQUAL_INT(0, pthread_join(thread, NULL));

    TEST_ASSERT_EQUAL_HEX(SM_ERR_OK, seen);
    TEST_ASSERT_EQUAL_HEX(SM_ERR_TYPE_MISMATCH, ib_last_sm_error());
}

typedef struct {
    const char* name; /* for failure messages */
    sm_err_t sm;      /* what SharedMemory returned */
    ib_err_t ib;      /* what IRONBark gives, typed from spec 5 §4 */
} from_sm_row_t;

#define FROM(sm, ib) {#sm, sm, ib}

/* Every code of SharedMemory's error.h that a function can return (the warnings go to a handler, never returned). */
static const from_sm_row_t FROM_SM[] = {
    FROM(SM_ERR_OK, IB_OK),
    FROM(SM_ERR_NOT_FOUND, IB_ERR_HOST_ABSENT),
    FROM(SM_ERR_NOT_INITIALIZED, IB_ERR_HOST_ABSENT),
    FROM(SM_ERR_CLOSED, IB_ERR_HOST_ABSENT),
    FROM(SM_ERR_ABANDONED, IB_ERR_HOST_ABSENT),
    FROM(SM_ERR_RESTARTING, IB_ERR_HOST_ABSENT),
    FROM(SM_ERR_ALREADY_EXISTS, IB_ERR_ALREADY_HOSTED),
    FROM(SM_ERR_FIELD_NOT_FOUND, IB_ERR_UNKNOWN_FIELD),
    FROM(SM_ERR_INVALID_STATE, IB_ERR_SHAREDMEMORY),
    FROM(SM_ERR_PERMISSION, IB_ERR_SHAREDMEMORY),
    FROM(SM_ERR_CLEANUP_FAILED, IB_ERR_SHAREDMEMORY),
    FROM(SM_ERR_SYSTEM, IB_ERR_SHAREDMEMORY),
    FROM(SM_ERR_PID_NAMESPACE, IB_ERR_SHAREDMEMORY),
    FROM(SM_ERR_VERSION_MISMATCH, IB_ERR_SHAREDMEMORY),
    FROM(SM_ERR_HASH_MISMATCH, IB_ERR_SHAREDMEMORY),
    FROM(SM_ERR_INVALID_MAGIC, IB_ERR_SHAREDMEMORY),
    FROM(SM_ERR_INVALID_SCHEMA, IB_ERR_SHAREDMEMORY),
    FROM(SM_ERR_TYPE_MISMATCH, IB_ERR_SHAREDMEMORY),
    FROM(SM_ERR_INVALID_DTYPE, IB_ERR_SHAREDMEMORY),
    FROM(SM_ERR_SHAPE_MISMATCH, IB_ERR_SHAREDMEMORY),
    FROM(SM_ERR_DUPLICATE_FIELD, IB_ERR_SHAREDMEMORY),
    FROM(SM_ERR_INVALID_NAME, IB_ERR_SHAREDMEMORY),
    FROM(SM_ERR_ENDIAN_MISMATCH, IB_ERR_SHAREDMEMORY),
    FROM(SM_ERR_CORRUPTED_HEADER, IB_ERR_SHAREDMEMORY),
    FROM(SM_ERR_CORRUPTED_DATA, IB_ERR_SHAREDMEMORY),
    FROM(SM_ERR_SIZE_OVERFLOW, IB_ERR_SHAREDMEMORY),
    FROM(SM_ERR_LOCK_TIMEOUT, IB_ERR_SHAREDMEMORY),
    FROM(SM_ERR_LOCK_FAILED, IB_ERR_SHAREDMEMORY),
    FROM(SM_ERR_PARTIAL_WRITE, IB_ERR_SHAREDMEMORY),
    FROM(SM_ERR_TORN_READ, IB_ERR_SHAREDMEMORY),
    FROM(SM_ERR_TORN_FIELD, IB_ERR_SHAREDMEMORY),
};

#define FROM_SM_COUNT (sizeof(FROM_SM) / sizeof(FROM_SM[0]))

/* ERR-05: every code of SharedMemory gives the code of spec 5 §4. */
static void test_from_sm_gives_the_code_of_the_spec(void) {
    for (size_t i = 0; i < FROM_SM_COUNT; i++) {
        TEST_ASSERT_EQUAL_HEX_MESSAGE(FROM_SM[i].ib, ib_error_from_sm(FROM_SM[i].sm), FROM_SM[i].name);
    }
}

/* ERR-06: the code of SharedMemory is kept when the result is IB_ERR_SHAREDMEMORY, and only then. */
static void test_from_sm_keeps_the_code_behind_ib_err_sharedmemory_only(void) {
    for (size_t i = 0; i < FROM_SM_COUNT; i++) {
        ib_error_keep_sm(SM_ERR_OK);
        ib_error_from_sm(FROM_SM[i].sm);

        sm_err_t kept = FROM_SM[i].ib == IB_ERR_SHAREDMEMORY ? FROM_SM[i].sm : SM_ERR_OK;
        TEST_ASSERT_EQUAL_HEX_MESSAGE(kept, ib_last_sm_error(), FROM_SM[i].name);
    }
}

/* ERR-07: a code that SharedMemory does not have yet is IB_ERR_SHAREDMEMORY too, and is kept. */
static void test_from_sm_takes_an_unknown_code(void) {
    TEST_ASSERT_EQUAL_HEX(IB_ERR_SHAREDMEMORY, ib_error_from_sm(0x3FF));
    TEST_ASSERT_EQUAL_HEX(0x3FF, ib_last_sm_error());
}

/* ERR-08: ib_last_error_message is empty at first, gives the last message kept, and is empty again once cleared. */
static void test_last_error_message_gives_the_last_message_kept(void) {
    TEST_ASSERT_EQUAL_STRING("", ib_last_error_message());

    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_FILE, ib_error_refuse(IB_ERR_INVALID_FILE, "The file '%s': unknown key \"%s\"", "robot.json", "hots"));
    TEST_ASSERT_EQUAL_STRING("The file 'robot.json': unknown key \"hots\"", ib_last_error_message());

    TEST_ASSERT_EQUAL_HEX(IB_ERR_NAME_MISMATCH, ib_error_refuse(IB_ERR_NAME_MISMATCH, "second"));
    TEST_ASSERT_EQUAL_STRING("second", ib_last_error_message());

    ib_error_clear_message();
    TEST_ASSERT_EQUAL_STRING("", ib_last_error_message());
}

/* ERR-09: a message longer than the limit is cut, and still ends. */
static void test_a_long_message_is_cut(void) {
    char text[2 * IB_ERROR_MESSAGE_SIZE];

    memset(text, 'a', sizeof(text) - 1);
    text[sizeof(text) - 1] = '\0';

    ib_error_refuse(IB_ERR_INVALID_FILE, "%s", text);
    TEST_ASSERT_EQUAL_size_t(IB_ERROR_MESSAGE_SIZE - 1, strlen(ib_last_error_message()));
}

int main(void) {
    setenv("IB_BRIDGE_PATH", "", 1); /* before any node: no test starts a bridge with the settings of the user */
    UNITY_BEGIN();
    RUN_TEST(test_codes_have_the_values_of_the_spec);
    RUN_TEST(test_codes_are_all_different);
    RUN_TEST(test_last_sm_error_gives_the_last_code_kept);
    RUN_TEST(test_last_sm_error_is_per_thread);
    RUN_TEST(test_from_sm_gives_the_code_of_the_spec);
    RUN_TEST(test_from_sm_keeps_the_code_behind_ib_err_sharedmemory_only);
    RUN_TEST(test_from_sm_takes_an_unknown_code);
    RUN_TEST(test_last_error_message_gives_the_last_message_kept);
    RUN_TEST(test_a_long_message_is_cut);
    return UNITY_END();
}
