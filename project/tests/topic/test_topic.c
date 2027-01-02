/*
 * test_topic.c — a topic, hosted or guest: the finding of an absent host.
 *
 * Spec: docs/spec/3 - Connection Policy.md.
 * Plan: docs/TEST_PLAN.md §3, TOP-01 to TOP-14.
 * One Unity test program per module; its exit code is the number of failed tests.
 *
 * Each test has a topic name of its own, with the number of the process in it: two runs at once do not meet. A host in
 * "another process" is a child made by fork. No test starts the cleanup utility of SharedMemory.
 */

#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "topic/topic.h"
#include "unity.h"

static char folder[PATH_MAX];
static char name[32]; /* the name of the topic of the test */
/* Wider than the folder by the length of the longest file name, so that the paths always fit. */
static char tick_path[PATH_MAX + 16];  /* its definition: one int field, "tick", default 7 */
static char other_path[PATH_MAX + 16]; /* the same name with other fields: "count" (int, default 3) and "label" (string) */
static int test_number = 0;

static ib_topic_t* host = NULL;
static ib_topic_t* guest = NULL;

/* ---- Helpers ---- */

static void write_definition(const char* path, const char* fields) {
    FILE* file = fopen(path, "w");
    TEST_ASSERT_NOT_NULL_MESSAGE(file, path);
    fprintf(file, "{ \"version\": 2, \"name\": \"%s\", \"fields\": [%s] }", name, fields);
    fclose(file);
}

/* Receive nothing from SharedMemory on stderr: a guest that loses its host gets a warning, which is expected here. */
static void no_warning(sm_err_t code, const char* message, void* user_data) {
    (void)code;
    (void)message;
    (void)user_data;
}

void setUp(void) {
    char made[] = "/tmp/ib_test_topic_XXXXXX";

    setenv("SM_CLEANUP_PATH", "", 1);
    sm_set_warning_handler(no_warning, NULL);

    TEST_ASSERT_NOT_NULL(mkdtemp(made));
    TEST_ASSERT_NOT_NULL(realpath(made, folder));

    snprintf(name, sizeof(name), "ibt%d_%d", (int)getpid() % 100000, ++test_number);
    snprintf(tick_path, sizeof(tick_path), "%s/tick.json", folder);
    snprintf(other_path, sizeof(other_path), "%s/other.json", folder);

    write_definition(tick_path, "{ \"name\": \"tick\", \"type\": \"int\", \"default\": 7 }");
    write_definition(other_path, "{ \"name\": \"count\", \"type\": \"int\", \"default\": 3 }, { \"name\": \"label\", \"type\": \"string\", \"max_size\": 16, \"default\": \"x\" }");

    host = NULL;
    guest = NULL;
    ib_error_clear_message();
    ib_error_keep_sm(SM_ERR_OK);
}

void tearDown(void) {
    char command[PATH_MAX + 32];

    ib_topic_close(guest);
    ib_topic_close(host);

    snprintf(command, sizeof(command), "rm -rf '%s'", folder);
    TEST_ASSERT_EQUAL_INT(0, system(command));
}

static bool is_available(ib_topic_t* topic) {
    bool available = false;

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_topic_available(topic, &available));
    return available;
}

/* Read "tick" and check its value. */
static void expect_tick(ib_topic_t* topic, int64_t expected) {
    int64_t value = -1;
    bool is_none = true;

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_int(topic, "tick", &value, &is_none));
    TEST_ASSERT_FALSE(is_none);
    TEST_ASSERT_EQUAL_INT64(expected, value);
}

/* Read and write "tick" on a topic whose host is not there: the error, at once, and nothing touched. */
static void expect_absent(ib_topic_t* topic) {
    int64_t value = 1234;
    bool is_none = true;

    TEST_ASSERT_FALSE(is_available(topic));
    TEST_ASSERT_EQUAL_HEX(IB_ERR_HOST_ABSENT, ib_read_int(topic, "tick", &value, &is_none));
    TEST_ASSERT_EQUAL_INT64_MESSAGE(1234, value, "a failed read leaves the value untouched (D-23)");
    TEST_ASSERT_TRUE_MESSAGE(is_none, "a failed read leaves is_none untouched (D-23)");
    TEST_ASSERT_EQUAL_HEX(IB_ERR_HOST_ABSENT, ib_write_int(topic, "tick", 5));
}

/*
 * Start a host of the topic in another process. The child creates the topic, writes `tick`, tells the parent, then
 * waits to be killed. Gives the number of the child, or -1 when the child could not host: `code` then holds its error.
 */
static pid_t host_in_another_process(int64_t tick, ib_err_t* code) {
    int ready[2];
    TEST_ASSERT_EQUAL_INT(0, pipe(ready));

    pid_t child = fork();
    TEST_ASSERT_NOT_EQUAL(-1, child);

    if (child == 0) {
        ib_topic_t* topic = NULL;
        ib_err_t err = ib_topic_host(name, tick_path, &topic);

        if (err == IB_OK) err = ib_write_int(topic, "tick", tick);
        close(ready[0]);
        if (write(ready[1], &err, sizeof(err)) != (ssize_t)sizeof(err)) _exit(2);
        if (err != IB_OK) _exit(1);

        for (;;) pause(); /* until the parent kills it: it never closes its topic */
    }

    close(ready[1]);
    ib_err_t err = IB_ERR_NO_MEMORY;
    TEST_ASSERT_EQUAL_INT((int)sizeof(err), (int)read(ready[0], &err, sizeof(err)));
    close(ready[0]);

    if (code) *code = err;
    if (err != IB_OK) {
        waitpid(child, NULL, 0);
        return -1;
    }
    return child;
}

static void kill_process(pid_t child) {
    TEST_ASSERT_EQUAL_INT(0, kill(child, SIGKILL));
    TEST_ASSERT_EQUAL_INT(child, waitpid(child, NULL, 0));
}

/* ---- A hosted topic ---- */

/* TOP-01: a hosted topic is available, holds its defaults, and is read and written by its host. */
static void test_a_hosted_topic_is_read_and_written(void) {
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_topic_host(name, tick_path, &host));
    TEST_ASSERT_NOT_NULL(host);
    TEST_ASSERT_EQUAL_STRING(name, ib_topic_name(host));
    TEST_ASSERT_EQUAL_STRING("", ib_last_error_message());

    TEST_ASSERT_TRUE(is_available(host));
    expect_tick(host, 7);
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_int(host, "tick", 12));
    expect_tick(host, 12);
}

/* TOP-02: a topic that a running host has can't be hosted again (D-06); the result is left untouched. */
static void test_a_topic_is_hosted_once(void) {
    ib_topic_t* untouched = (ib_topic_t*)&folder;
    ib_topic_t* second = untouched;

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_topic_host(name, tick_path, &host));

    TEST_ASSERT_EQUAL_HEX(IB_ERR_ALREADY_HOSTED, ib_topic_host(name, tick_path, &second));
    TEST_ASSERT_EQUAL_PTR(untouched, second);
    TEST_ASSERT_NOT_NULL(strstr(ib_last_error_message(), name));

    /* The first host is not disturbed. */
    expect_tick(host, 7);
}

/* TOP-03: the same from another process: the second host is refused while the first runs. */
static void test_a_topic_hosted_in_another_process_is_refused(void) {
    ib_err_t code = IB_OK;

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_topic_host(name, tick_path, &host));
    TEST_ASSERT_EQUAL_INT(-1, host_in_another_process(1, &code));
    TEST_ASSERT_EQUAL_HEX(IB_ERR_ALREADY_HOSTED, code);
}

/* TOP-04: a definition that SharedMemory refuses: IB_ERR_SHAREDMEMORY, its code kept, and a message that says why. */
static void test_a_refused_definition(void) {
    ib_topic_t* untouched = (ib_topic_t*)&folder;
    ib_topic_t* topic = untouched;

    write_definition(tick_path, "{ \"name\": \"tick\", \"type\": \"no_such_type\" }");

    TEST_ASSERT_EQUAL_HEX(IB_ERR_SHAREDMEMORY, ib_topic_host(name, tick_path, &topic));
    TEST_ASSERT_EQUAL_PTR(untouched, topic);
    TEST_ASSERT_EQUAL_HEX(SM_ERR_INVALID_SCHEMA, ib_last_sm_error());
    TEST_ASSERT_NOT_NULL(strstr(ib_last_error_message(), name));
    TEST_ASSERT_TRUE(strlen(ib_last_error_message()) > strlen("The topic '' can't be created: ") + strlen(name));
}

/* ---- A guest and its host ---- */

/* TOP-05: a guest and its host read what the other wrote (D-02). */
static void test_a_guest_reads_and_writes(void) {
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_topic_host(name, tick_path, &host));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_topic_guest(name, &guest));
    TEST_ASSERT_EQUAL_STRING(name, ib_topic_name(guest));

    TEST_ASSERT_TRUE(is_available(guest));
    expect_tick(guest, 7);

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_int(host, "tick", 21));
    expect_tick(guest, 21);

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_int(guest, "tick", 22));
    expect_tick(host, 22);
}

/* TOP-06: a guest that starts before its host: the topic exists, every call says the host is absent, then finds it. */
static void test_a_guest_before_its_host(void) {
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_topic_guest(name, &guest));
    TEST_ASSERT_NOT_NULL(guest);

    expect_absent(guest);
    expect_absent(guest);

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_topic_host(name, tick_path, &host));

    /* The first call after the host started finds it: a read here, with no call to available before. */
    expect_tick(guest, 7);
    TEST_ASSERT_TRUE(is_available(guest));
}

/* TOP-07: the same, found by ib_topic_available; and a write as first call. */
static void test_a_late_host_is_found_by_any_call(void) {
    ib_topic_t* second = NULL;

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_topic_guest(name, &guest));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_topic_guest(name, &second));
    expect_absent(guest);
    expect_absent(second);

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_topic_host(name, tick_path, &host));

    TEST_ASSERT_TRUE(is_available(guest));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_int(second, "tick", 30));
    expect_tick(host, 30);

    ib_topic_close(second);
}

/* TOP-08: a call on an absent host answers at once: no wait, at creation nor at a call (spec 3 §2). */
static void test_an_absent_host_answers_at_once(void) {
    struct timespec start;
    struct timespec end;

    clock_gettime(CLOCK_MONOTONIC, &start);
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_topic_guest(name, &guest));
    for (int i = 0; i < 100; i++) expect_absent(guest);
    clock_gettime(CLOCK_MONOTONIC, &end);

    double seconds = (double)(end.tv_sec - start.tv_sec) + (double)(end.tv_nsec - start.tv_nsec) / 1e9;
    TEST_ASSERT_TRUE_MESSAGE(seconds < 2.0, "300 calls on an absent host took more than 2 seconds: something waits");
}

/* TOP-09: the host stops: its guest sees it absent. The host starts again: the guest finds it, with its defaults. */
static void test_a_host_that_stops_and_starts_again(void) {
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_topic_host(name, tick_path, &host));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_topic_guest(name, &guest));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_int(host, "tick", 40));
    expect_tick(guest, 40);

    ib_topic_close(host);
    host = NULL;
    expect_absent(guest);
    expect_absent(guest);

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_topic_host(name, tick_path, &host));
    expect_tick(guest, 7);
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_int(guest, "tick", 41));
    expect_tick(host, 41);
}

/* TOP-10: the host starts again between two reads of a guest: the second read succeeds, the program sees nothing. */
static void test_a_host_replaced_between_two_reads(void) {
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_topic_host(name, tick_path, &host));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_topic_guest(name, &guest));
    expect_tick(guest, 7);

    ib_topic_close(host);
    host = NULL;
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_topic_host(name, tick_path, &host));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_int(host, "tick", 50));

    expect_tick(guest, 50);
}

/* TOP-11: the host is killed: its guest sees it absent, 100 ms later at most. A new host takes the name (D-06), and the guest finds it. */
static void test_a_host_that_is_killed(void) {
    pid_t child = host_in_another_process(60, NULL);
    TEST_ASSERT_NOT_EQUAL(-1, child);

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_topic_guest(name, &guest));
    expect_tick(guest, 60);

    kill_process(child);

    /* SharedMemory checks that a producer is alive at most once every 100 ms: the guest sees the death within it. */
    bool available = true;
    for (int i = 0; i < 200 && available; i++) {
        nanosleep(&(struct timespec){.tv_nsec = 10 * 1000 * 1000}, NULL); /* 10 ms */
        available = is_available(guest);
    }
    expect_absent(guest);

    TEST_ASSERT_EQUAL_HEX_MESSAGE(IB_OK, ib_topic_host(name, tick_path, &host), "a dead host does not keep the name (D-06)");
    expect_tick(guest, 7);
}

/* TOP-12: the host comes back with other fields: the guest reads the new ones; an old one is an unknown field. */
static void test_a_host_back_with_other_fields(void) {
    int64_t value = 1234;
    bool is_none = false;

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_topic_host(name, tick_path, &host));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_topic_guest(name, &guest));
    expect_tick(guest, 7);

    ib_topic_close(host);
    host = NULL;
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_topic_host(name, other_path, &host));

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_int(guest, "count", &value, &is_none));
    TEST_ASSERT_EQUAL_INT64(3, value);

    value = 1234;
    TEST_ASSERT_EQUAL_HEX(IB_ERR_UNKNOWN_FIELD, ib_read_int(guest, "tick", &value, &is_none));
    TEST_ASSERT_EQUAL_INT64(1234, value);
    TEST_ASSERT_TRUE(is_available(guest));
}

/* ---- Fields ---- */

/* TOP-13: an unknown field, and a field of another type, on a host and on a guest; the value is left untouched. */
static void test_a_wrong_field(void) {
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_topic_host(name, other_path, &host));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_topic_guest(name, &guest));

    ib_topic_t* topics[] = {host, guest};
    for (size_t i = 0; i < 2; i++) {
        int64_t value = 1234;
        bool is_none = true;

        TEST_ASSERT_EQUAL_HEX(IB_ERR_UNKNOWN_FIELD, ib_read_int(topics[i], "nothing", &value, &is_none));
        TEST_ASSERT_EQUAL_HEX(IB_ERR_UNKNOWN_FIELD, ib_write_int(topics[i], "nothing", 1));

        ib_error_keep_sm(SM_ERR_OK);
        TEST_ASSERT_EQUAL_HEX(IB_ERR_SHAREDMEMORY, ib_read_int(topics[i], "label", &value, &is_none));
        TEST_ASSERT_EQUAL_HEX(SM_ERR_TYPE_MISMATCH, ib_last_sm_error());
        TEST_ASSERT_EQUAL_HEX(IB_ERR_SHAREDMEMORY, ib_write_int(topics[i], "label", 1));

        TEST_ASSERT_EQUAL_INT64(1234, value);
        TEST_ASSERT_TRUE(is_none);
        TEST_ASSERT_TRUE_MESSAGE(is_available(topics[i]), "a wrong field does not disconnect a topic");
    }
}

/* TOP-14: missing arguments. */
static void test_missing_arguments(void) {
    bool available = true;
    int64_t value = 0;
    bool is_none = false;

    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_ARGUMENT, ib_topic_available(NULL, &available));
    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_ARGUMENT, ib_read_int(NULL, "tick", &value, &is_none));
    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_ARGUMENT, ib_write_int(NULL, "tick", 1));
    ib_topic_close(NULL);

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_topic_host(name, tick_path, &host));
    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_ARGUMENT, ib_topic_available(host, NULL));
    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_ARGUMENT, ib_read_int(host, NULL, &value, &is_none));
    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_ARGUMENT, ib_read_int(host, "tick", NULL, &is_none));
    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_ARGUMENT, ib_read_int(host, "tick", &value, NULL));
    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_ARGUMENT, ib_write_int(host, NULL, 1));
}

int main(void) {
    setenv("IB_BRIDGE_PATH", "", 1); /* before any node: no test starts a bridge with the settings of the user */
    UNITY_BEGIN();
    RUN_TEST(test_a_hosted_topic_is_read_and_written);
    RUN_TEST(test_a_topic_is_hosted_once);
    RUN_TEST(test_a_topic_hosted_in_another_process_is_refused);
    RUN_TEST(test_a_refused_definition);
    RUN_TEST(test_a_guest_reads_and_writes);
    RUN_TEST(test_a_guest_before_its_host);
    RUN_TEST(test_a_late_host_is_found_by_any_call);
    RUN_TEST(test_an_absent_host_answers_at_once);
    RUN_TEST(test_a_host_that_stops_and_starts_again);
    RUN_TEST(test_a_host_replaced_between_two_reads);
    RUN_TEST(test_a_host_that_is_killed);
    RUN_TEST(test_a_host_back_with_other_fields);
    RUN_TEST(test_a_wrong_field);
    RUN_TEST(test_missing_arguments);
    return UNITY_END();
}
