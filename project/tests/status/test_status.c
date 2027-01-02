/*
 * test_status.c — the status of the bridge: what the bridge publishes in it, and what the nodes read from it.
 *
 * Spec: docs/spec/4 - Remote Protocol.md, §9; docs/spec/6 - C API.md, §5.
 * Plan: docs/TEST_PLAN.md §12, STA-01 to STA-09.
 * One Unity test program per module; its exit code is the number of failed tests.
 *
 * The bridge's side runs in the test itself (ib_bridge_measures_*): the numbers are given by the test, and nothing is
 * measured. The times measured by a whole bridge are in test_link.c. The status has one name for the whole machine: this
 * program never runs beside another that hosts it (RESOURCE_LOCK in CMake).
 */

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "ironbark/ironbark.h"
#include "measures/measures.h"
#include "status/status.h"
#include "unity.h"

#define SECOND 1000000000LL

static char folder[PATH_MAX];
static char hosted_name[32];
static char guest_name[32];
static int test_number = 0;

static ib_bridge_measures_t* bridge = NULL;
static ib_node_t* node = NULL;
static ib_node_t* other = NULL;
static ib_topic_t* hosted = NULL;
static ib_topic_t* guest = NULL;

/* ---- Helpers ---- */

static void quiet(sm_err_t code, const char* message, void* user_data) {
    (void)code;
    (void)message;
    (void)user_data;
}

static const char* write_file(const char* file_name, const char* content) {
    static char path[PATH_MAX + 64];

    snprintf(path, sizeof(path), "%s/%s", folder, file_name);

    FILE* file = fopen(path, "w");
    TEST_ASSERT_NOT_NULL_MESSAGE(file, path);
    fputs(content, file);
    fclose(file);
    return path;
}

static const char* write_definition(const char* name) {
    char content[256];

    snprintf(content, sizeof(content), "{ \"version\": 2, \"name\": \"%s\", \"fields\": [{ \"name\": \"tick\", \"type\": \"int\", \"default\": 7 }] }", name);
    return write_file("topic.json", content);
}

/* A node with a topic it hosts and one it is a guest of, whose host is not there. */
static void start_node(void) {
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_create("node", &node));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_host(node, hosted_name, write_definition(hosted_name)));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_guest(node, guest_name));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_topic(node, hosted_name, &hosted));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_topic(node, guest_name, &guest));
}

static void start_bridge(void) { TEST_ASSERT_EQUAL_HEX_MESSAGE(IB_OK, ib_bridge_measures_start(&bridge), ib_last_error_message()); }

static void stop_bridge(void) {
    ib_bridge_measures_stop(bridge);
    bridge = NULL;
}

static double age_of(ib_topic_t* topic) {
    double seconds = -1;

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_topic_age(topic, &seconds));
    return seconds;
}

static double delay_of(ib_topic_t* topic) {
    double seconds = -1;

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_topic_delay(topic, &seconds));
    return seconds;
}

/* The division of ib_topic_delay rounds: equal to the nanosecond. */
static bool is_near(double value, double expected) { return value > expected - 1e-9 && value < expected + 1e-9; }

static void expect_no_number(int line) {
    UNITY_TEST_ASSERT(age_of(hosted) == 0, line, "the age of a hosted topic");
    UNITY_TEST_ASSERT(delay_of(hosted) == 0, line, "the delay of a hosted topic");
    UNITY_TEST_ASSERT(age_of(guest) == 0, line, "the age of a guest topic");
    UNITY_TEST_ASSERT(delay_of(guest) == 0, line, "the delay of a guest topic");
}
#define EXPECT_NO_NUMBER() expect_no_number(__LINE__)

void setUp(void) {
    test_number++;
    snprintf(hosted_name, sizeof(hosted_name), "st%ld_%dh", (long)getpid() % 100000, test_number);
    snprintf(guest_name, sizeof(guest_name), "st%ld_%dg", (long)getpid() % 100000, test_number);
    snprintf(folder, sizeof(folder), "/tmp/ib_status_XXXXXX");
    TEST_ASSERT_NOT_NULL(mkdtemp(folder));
}

void tearDown(void) {
    char command[PATH_MAX + 16];

    ib_node_close(node);
    ib_node_close(other);
    node = NULL;
    other = NULL;
    stop_bridge();

    snprintf(command, sizeof(command), "rm -rf '%s'", folder);
    TEST_ASSERT_EQUAL(0, system(command));
}

/* ---- Tests ---- */

/* STA-01: without a bridge both numbers are 0, for a hosted topic, for a guest topic without its host and with it. */
static void test_without_a_bridge(void) {
    start_node();
    EXPECT_NO_NUMBER();

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_create("other", &other));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_host(other, guest_name, write_definition(guest_name)));
    EXPECT_NO_NUMBER();
}

/* STA-02: a missing argument is refused, and the place of the answer is left untouched. */
static void test_missing_arguments(void) {
    double seconds = 1234;

    start_node();
    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_ARGUMENT, ib_topic_age(NULL, &seconds));
    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_ARGUMENT, ib_topic_delay(NULL, &seconds));
    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_ARGUMENT, ib_topic_age(guest, NULL));
    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_ARGUMENT, ib_topic_delay(hosted, NULL));
    TEST_ASSERT_TRUE(seconds == 1234);
}

/* STA-03: the numbers published are the ones read, each by the topic it is about; a topic that is not given again is no
 * longer there. A hosted topic has no age, whatever the status says. */
static void test_numbers(void) {
    start_node();
    start_bridge();
    EXPECT_NO_NUMBER();

    int64_t now = ib_status_now();
    ib_bridge_measures_heard(bridge, "zzz", now);
    ib_bridge_measures_heard(bridge, guest_name, now - 20 * SECOND);
    ib_bridge_measures_heard(bridge, hosted_name, now - 30 * SECOND);
    ib_bridge_measures_heard(bridge, "a", now);
    ib_bridge_measures_delay(bridge, hosted_name, SECOND / 4);
    EXPECT_NO_NUMBER(); /* not before the publication */
    ib_bridge_measures_publish(bridge);

    double age = age_of(guest);
    TEST_ASSERT_TRUE(age >= 20 && age < 25);
    TEST_ASSERT_TRUE(age_of(guest) >= age); /* it grows by itself */
    TEST_ASSERT_TRUE(age_of(hosted) == 0);
    TEST_ASSERT_TRUE(is_near(delay_of(hosted), 0.25));
    TEST_ASSERT_TRUE(delay_of(guest) == 0);

    ib_bridge_measures_heard(bridge, guest_name, ib_status_now() + 100 * SECOND); /* a time to come: never below 0 */
    ib_bridge_measures_publish(bridge);
    EXPECT_NO_NUMBER();

    ib_bridge_measures_heard(bridge, guest_name, 1);
    ib_bridge_measures_publish(bridge);
    ib_bridge_measures_publish(bridge);
    EXPECT_NO_NUMBER();
}

/* STA-04: of a topic sent to several peers, the longest delay is the one read, in whatever order they are given. */
static void test_the_slowest_guest(void) {
    start_node();
    start_bridge();

    for (int slowest = 0; slowest < 3; slowest++) {
        for (int i = 0; i < 3; i++) ib_bridge_measures_delay(bridge, hosted_name, i == slowest ? 2 * SECOND : i + 1);
        ib_bridge_measures_publish(bridge);
        TEST_ASSERT_TRUE(is_near(delay_of(hosted), 2));
        ib_bridge_measures_publish(bridge);
        TEST_ASSERT_TRUE(delay_of(hosted) == 0);
    }
}

/* STA-05: the bridge stops, and another starts: the topics follow, without an error. Neither this nor a missing number
 * changes the last error of the program. */
static void test_the_bridge_comes_and_goes(void) {
    start_node();
    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_NAME, ib_node_guest(node, "not a name"));
    char text[256];
    snprintf(text, sizeof(text), "%s", ib_last_error_message());

    for (int turn = 1; turn <= 3; turn++) {
        ib_bridge_measures_t* turned = NULL;
        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_bridge_measures_start(&turned));
        bridge = turned;
        ib_bridge_measures_delay(bridge, hosted_name, turn * SECOND);
        ib_bridge_measures_publish(bridge);
        TEST_ASSERT_TRUE(is_near(delay_of(hosted), turn));
        stop_bridge();
        EXPECT_NO_NUMBER();
    }
    TEST_ASSERT_EQUAL_STRING(text, ib_last_error_message());
}

/* STA-06: more topics than the status holds: it holds the first ones by name, with the longest names too, and the bridge
 * goes on; with fewer topics again, all are there. */
static void test_a_full_status(void) {
    char name[IB_NAME_MAX_LENGTH + 1];

    start_node(); /* "st...": after the "a..." */
    start_bridge();

    for (int extra = 1; extra >= 0; extra--) {
        for (int i = 0; i < IB_STATUS_TOPICS_MAX - 1 + extra; i++) {
            snprintf(name, sizeof(name), "a%024d", i);
            ib_bridge_measures_delay(bridge, name, 1);
            ib_bridge_measures_heard(bridge, name, 1);
        }
        ib_bridge_measures_delay(bridge, hosted_name, SECOND);
        ib_bridge_measures_heard(bridge, guest_name, 1);
        ib_bridge_measures_publish(bridge);

        TEST_ASSERT_TRUE(extra ? delay_of(hosted) == 0 : is_near(delay_of(hosted), 1));
        TEST_ASSERT_TRUE(extra ? age_of(guest) == 0 : age_of(guest) > 0);
    }
}

/* STA-07: a status that is not as expected gives 0 and no error: another shared memory with its name, without its
 * fields, then with numbers of another type. */
static void test_a_status_that_cannot_be_read(void) {
    const char* const fields[] = {
        "{ \"name\": \"tick\", \"type\": \"int\", \"default\": 7 }",
        "{ \"name\": \"heard\", \"type\": \"int\", \"default\": 7 }, { \"name\": \"delay\", \"type\": \"dict\", \"max_size\": 64 }",
        "{ \"name\": \"heard\", \"type\": \"dict\", \"max_size\": 99, \"default\": { \"%s\": \"old\" } }, { \"name\": \"delay\", \"type\": \"dict\", \"max_size\": 99, \"default\": { \"%s\": 1.5 } }",
        "{ \"name\": \"heard\", \"type\": \"dict\", \"max_size\": 99, \"default\": { \"%s\": [1] } }, { \"name\": \"delay\", \"type\": \"dict\", \"max_size\": 99, \"default\": { \"%s\": null } }",
    };

    start_node();
    for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); i++) {
        char with_names[512];
        char content[1024];
        sm_t* wrong = NULL;

        snprintf(with_names, sizeof(with_names), fields[i], guest_name, hosted_name);
        snprintf(content, sizeof(content), "{ \"version\": 2, \"name\": \"ironbark_status\", \"fields\": [%s] }", with_names);
        TEST_ASSERT_EQUAL_HEX_MESSAGE(SM_ERR_OK, sm_create(write_file("status.json", content), &wrong), sm_last_error_message());
        EXPECT_NO_NUMBER();
        sm_close(wrong);
    }
}

/* STA-08: no topic may have the name of the status, by a call or in a node file; a name that looks like it may be used. */
static void test_the_name_is_reserved(void) {
    char content[256];

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_create("node", &node));
    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_NAME, ib_node_guest(node, "ironbark_status"));
    TEST_ASSERT_NOT_NULL(strstr(ib_last_error_message(), "status"));
    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_NAME, ib_node_host(node, "ironbark_status", write_definition("ironbark_status")));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_guest(node, "ironbark_statu"));

    snprintf(content, sizeof(content), "{ \"version\": 2, \"name\": \"reader\", \"guest\": [\"ironbark_status\"] }");
    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_FILE, ib_node_load(write_file("guest.json", content), &other));
    snprintf(content, sizeof(content), "{ \"version\": 2, \"name\": \"writer\", \"host\": { \"ironbark_status\": \"topic.json\" } }");
    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_FILE, ib_node_load(write_file("host.json", content), &other));
    TEST_ASSERT_NULL(other);
}

/* STA-09: a node in another process reads the same numbers, its clock being the one of the bridge; it can't write them. */
static void test_another_process(void) {
    start_node();
    start_bridge();
    ib_bridge_measures_heard(bridge, guest_name, ib_status_now() - 20 * SECOND);
    ib_bridge_measures_publish(bridge);

    pid_t child = fork();
    TEST_ASSERT_NOT_EQUAL(-1, child);
    if (child == 0) {
        /* Its own node; no assertion of Unity here: the exit code says what was wrong. */
        sm_open_options_t options = SM_OPEN_OPTIONS_DEFAULT;
        const uint8_t empty[4] = {0};
        ib_node_t* mine = NULL;
        ib_topic_t* topic = NULL;
        sm_t* status = NULL;
        double age = 0;

        options.wait_timeout_ms = 0;
        if (ib_node_create("child", &mine) != IB_OK || ib_node_guest(mine, guest_name) != IB_OK || ib_node_topic(mine, guest_name, &topic) != IB_OK) _exit(1);
        if (ib_topic_age(topic, &age) != IB_OK || !(age >= 20 && age < 25)) _exit(2);
        if (sm_open_name(IB_STATUS_NAME, &options, &status) != SM_ERR_OK) _exit(3);
        if (sm_write_dict(status, IB_STATUS_FIELD_HEARD, empty, sizeof(empty)) != SM_ERR_PERMISSION) _exit(4);
        _exit(0);
    }

    int state = 0;
    TEST_ASSERT_EQUAL(child, waitpid(child, &state, 0));
    TEST_ASSERT_TRUE(WIFEXITED(state));
    TEST_ASSERT_EQUAL(0, WEXITSTATUS(state));
    TEST_ASSERT_TRUE(age_of(guest) >= 20);
}

int main(void) {
    setenv("IB_BRIDGE_PATH", "", 1); /* before any node: no test starts a bridge with the settings of the user */
    setenv("SM_CLEANUP_PATH", "", 1);
    sm_set_warning_handler(quiet, NULL);

    UNITY_BEGIN();
    RUN_TEST(test_without_a_bridge);
    RUN_TEST(test_missing_arguments);
    RUN_TEST(test_numbers);
    RUN_TEST(test_the_slowest_guest);
    RUN_TEST(test_the_bridge_comes_and_goes);
    RUN_TEST(test_a_full_status);
    RUN_TEST(test_a_status_that_cannot_be_read);
    RUN_TEST(test_the_name_is_reserved);
    RUN_TEST(test_another_process);
    return UNITY_END();
}
