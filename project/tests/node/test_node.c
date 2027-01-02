/*
 * test_node.c — a node: its topics from a file or from calls, all or nothing, and its end.
 *
 * Spec: docs/spec/6 - C API.md, §3 and §4; docs/spec/2 - JSON Files.md.
 * Plan: docs/TEST_PLAN.md §4, NOD-01 to NOD-14.
 * One Unity test program per module; its exit code is the number of failed tests.
 *
 * Each test has topic names of its own, with the number of the process in them. Temporary files go to a folder of the
 * test (TMPDIR), so that a test can check that none is left. No test starts the cleanup utility of SharedMemory.
 */

#include <dirent.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "ironbark/ironbark.h"
#include "unity.h"

static char folder[PATH_MAX];
static char temporary[PATH_MAX + 16];
static char node_path[PATH_MAX + 16];
static char prefix[24]; /* what the names of the topics of the test start with */
static int test_number = 0;

static ib_node_t* node = NULL;
static ib_node_t* other = NULL;

/* ---- Helpers ---- */

/* The name of a topic of the test: the prefix and a letter. */
static const char* topic_name(char letter) {
    static char names[8][32];
    static int next = 0;
    char* name = names[next++ % 8];

    snprintf(name, 32, "%s%c", prefix, letter);
    return name;
}

static void write_file(const char* name, const char* content) {
    char path[PATH_MAX + 64];
    snprintf(path, sizeof(path), "%s/%s", folder, name);

    FILE* file = fopen(path, "w");
    TEST_ASSERT_NOT_NULL_MESSAGE(file, path);
    fputs(content, file);
    fclose(file);
}

/* Write the file of the definition of a topic, with one int field "tick" of default 7; gives its path. */
static const char* write_definition(char letter, const char* named) {
    static char paths[4][PATH_MAX + 64];
    static int next = 0;
    char* path = paths[next++ % 4];
    char content[256];
    char file_name[32];

    snprintf(file_name, sizeof(file_name), "topic_%c.json", letter);
    snprintf(content, sizeof(content), "{ \"version\": 2, \"name\": \"%s\", \"fields\": [{ \"name\": \"tick\", \"type\": \"int\", \"default\": 7 }] }", named);
    write_file(file_name, content);

    snprintf(path, PATH_MAX + 64, "%s/%s", folder, file_name);
    return path;
}

static int count_temporary_files(void) {
    DIR* directory = opendir(temporary);
    TEST_ASSERT_NOT_NULL(directory);

    int count = 0;
    for (struct dirent* entry = readdir(directory); entry; entry = readdir(directory)) {
        if (entry->d_name[0] != '.') count++;
    }
    closedir(directory);
    return count;
}

static void no_warning(sm_err_t code, const char* message, void* user_data) {
    (void)code;
    (void)message;
    (void)user_data;
}

void setUp(void) {
    char made[] = "/tmp/ib_test_node_XXXXXX";

    TEST_ASSERT_NOT_NULL(mkdtemp(made));
    TEST_ASSERT_NOT_NULL(realpath(made, folder));
    snprintf(temporary, sizeof(temporary), "%s/tmp", folder);
    TEST_ASSERT_EQUAL_INT(0, mkdir(temporary, 0700));
    snprintf(node_path, sizeof(node_path), "%s/node.json", folder);

    setenv("SM_CLEANUP_PATH", "", 1);
    setenv("TMPDIR", temporary, 1);
    sm_set_warning_handler(no_warning, NULL);

    snprintf(prefix, sizeof(prefix), "ibn%d_%d_", (int)getpid() % 100000, ++test_number);
    node = NULL;
    other = NULL;
}

void tearDown(void) {
    char command[PATH_MAX + 32];

    ib_node_close(other);
    ib_node_close(node);

    snprintf(command, sizeof(command), "rm -rf '%s'", folder);
    TEST_ASSERT_EQUAL_INT(0, system(command));
}

static ib_topic_t* topic_of(ib_node_t* of, const char* name) {
    ib_topic_t* topic = NULL;

    TEST_ASSERT_EQUAL_HEX_MESSAGE(IB_OK, ib_node_topic(of, name, &topic), name);
    TEST_ASSERT_NOT_NULL(topic);
    return topic;
}

static bool is_available(ib_topic_t* topic) {
    bool available = false;

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_topic_available(topic, &available));
    return available;
}

static void expect_tick(ib_topic_t* topic, int64_t expected) {
    int64_t value = -1;
    bool is_none = true;

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_int(topic, "tick", &value, &is_none));
    TEST_ASSERT_EQUAL_INT64(expected, value);
}

/* Check that a node file is refused with a code and a message, and that no node is given. */
static void expect_load_refused(ib_err_t code, const char* content) {
    ib_node_t* untouched = (ib_node_t*)&folder;
    ib_node_t* result = untouched;

    write_file("node.json", content);
    TEST_ASSERT_EQUAL_HEX_MESSAGE(code, ib_node_load(node_path, &result), content);
    TEST_ASSERT_EQUAL_PTR_MESSAGE(untouched, result, content);
    TEST_ASSERT_NOT_EQUAL_MESSAGE('\0', ib_last_error_message()[0], content);
    TEST_ASSERT_EQUAL_INT_MESSAGE(0, count_temporary_files(), content);
}

/* ---- A node with no topic ---- */

/* NOD-01: a node created by its name has no topic; an invalid name is refused. */
static void test_a_node_created_by_its_name(void) {
    ib_topic_t* untouched = (ib_topic_t*)&folder;
    ib_topic_t* topic = untouched;
    ib_node_t* refused = (ib_node_t*)&folder;

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_create("robot", &node));
    TEST_ASSERT_NOT_NULL(node);
    TEST_ASSERT_EQUAL_STRING("", ib_last_error_message());

    TEST_ASSERT_EQUAL_HEX(IB_ERR_UNKNOWN_TOPIC, ib_node_topic(node, "camera", &topic));
    TEST_ASSERT_EQUAL_PTR(untouched, topic);

    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_NAME, ib_node_create("my-robot", &refused));
    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_NAME, ib_node_create("", &refused));
    TEST_ASSERT_EQUAL_PTR((ib_node_t*)&folder, refused);
    TEST_ASSERT_NOT_NULL(strstr(ib_last_error_message(), "name"));
}

/* ---- A node from a file ---- */

/* NOD-02: the topics of a node file: one inline, one by path, one guest whose host is not there. */
static void test_a_node_from_a_file(void) {
    char content[1024];

    write_definition('b', topic_name('b'));
    snprintf(content, sizeof(content),
             "{ \"version\": 2, \"name\": \"robot\","
             "  \"host\": { \"%s\": { \"fields\": [{ \"name\": \"tick\", \"type\": \"int\", \"default\": 3 }] }, \"%s\": \"topic_b.json\" },"
             "  \"guest\": [\"%s\"] }",
             topic_name('a'), topic_name('b'), topic_name('c'));
    write_file("node.json", content);

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_load(node_path, &node));
    TEST_ASSERT_EQUAL_STRING("", ib_last_error_message());

    ib_topic_t* inline_topic = topic_of(node, topic_name('a'));
    ib_topic_t* path_topic = topic_of(node, topic_name('b'));
    ib_topic_t* guest_topic = topic_of(node, topic_name('c'));

    TEST_ASSERT_TRUE(is_available(inline_topic));
    expect_tick(inline_topic, 3);
    TEST_ASSERT_TRUE(is_available(path_topic));
    expect_tick(path_topic, 7);
    TEST_ASSERT_FALSE(is_available(guest_topic));

    TEST_ASSERT_EQUAL_INT_MESSAGE(0, count_temporary_files(), "the temporary file of an inline definition is removed");
}

/* NOD-03: two nodes from two files: the guest of one reads what the host of the other wrote, and writes to it. */
static void test_two_nodes_talk(void) {
    char content[512];

    snprintf(content, sizeof(content), "{ \"version\": 2, \"name\": \"mover\", \"host\": { \"%s\": { \"fields\": [{ \"name\": \"tick\", \"type\": \"int\", \"default\": 0 }] } } }", topic_name('a'));
    write_file("node.json", content);
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_load(node_path, &node));

    snprintf(content, sizeof(content), "{ \"version\": 2, \"name\": \"brain\", \"guest\": [\"%s\"] }", topic_name('a'));
    write_file("node.json", content);
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_load(node_path, &other));

    ib_topic_t* hosted = topic_of(node, topic_name('a'));
    ib_topic_t* guest = topic_of(other, topic_name('a'));

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_int(hosted, "tick", 12));
    expect_tick(guest, 12);
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_int(guest, "tick", 13));
    expect_tick(hosted, 13);
}

/* NOD-04: a node file with no topic gives a node with no topic. */
static void test_a_node_file_without_topics(void) {
    ib_topic_t* topic = NULL;

    write_file("node.json", "{ \"version\": 2, \"name\": \"alone\" }");
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_load(node_path, &node));
    TEST_ASSERT_EQUAL_HEX(IB_ERR_UNKNOWN_TOPIC, ib_node_topic(node, "camera", &topic));
}

/* NOD-05: all or nothing: when one topic can't be hosted, the topics created before it are closed again. */
static void test_a_load_is_all_or_nothing(void) {
    char content[1024];

    /* Another node hosts the second topic of the file. */
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_create("first", &other));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_host(other, topic_name('b'), write_definition('b', topic_name('b'))));

    write_definition('a', topic_name('a'));
    snprintf(content, sizeof(content), "{ \"version\": 2, \"name\": \"robot\", \"host\": { \"%s\": \"topic_a.json\", \"%s\": \"topic_b.json\" }, \"guest\": [\"%s\"] }", topic_name('a'),
             topic_name('b'), topic_name('c'));

    expect_load_refused(IB_ERR_ALREADY_HOSTED, content);
    TEST_ASSERT_NOT_NULL(strstr(ib_last_error_message(), topic_name('b')));

    /* The first topic of the file is not hosted any more: the other node can host it. */
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_host(other, topic_name('a'), write_definition('a', topic_name('a'))));
    expect_tick(topic_of(other, topic_name('b')), 7);
}

/* NOD-06: what the file module refuses is refused by the load, with its code. */
static void test_a_refused_file(void) {
    char content[512];

    expect_load_refused(IB_ERR_INVALID_FILE, "{ \"version\": 2, \"name\": \"robot\", \"hots\": {} }");
    expect_load_refused(IB_ERR_INVALID_FILE, "{ \"name\": \"robot\" }");

    snprintf(content, sizeof(content), "{ \"version\": 2, \"name\": \"robot\", \"host\": { \"%s\": { \"name\": \"front_cam\", \"fields\": [] } } }", topic_name('a'));
    expect_load_refused(IB_ERR_NAME_MISMATCH, content);

    ib_node_t* result = NULL;
    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_FILE, ib_node_load("/no/such/folder/node.json", &result));
    TEST_ASSERT_NULL(result);
}

/* NOD-07: an inline definition that SharedMemory refuses: its code is kept, a message says why, no file is left. */
static void test_a_refused_inline_definition(void) {
    char content[512];

    snprintf(content, sizeof(content), "{ \"version\": 2, \"name\": \"robot\", \"host\": { \"%s\": { \"fields\": [{ \"name\": \"tick\", \"type\": \"no_such_type\" }] } } }", topic_name('a'));
    expect_load_refused(IB_ERR_SHAREDMEMORY, content);
    TEST_ASSERT_EQUAL_HEX(SM_ERR_INVALID_SCHEMA, ib_last_sm_error());
}

/* ---- Topics added by calls ---- */

/* NOD-08: a topic hosted by a call, and a guest added by a call in another node. */
static void test_topics_added_by_calls(void) {
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_create("mover", &node));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_create("brain", &other));

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_guest(other, topic_name('a')));
    TEST_ASSERT_FALSE(is_available(topic_of(other, topic_name('a'))));

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_host(node, topic_name('a'), write_definition('a', topic_name('a'))));
    TEST_ASSERT_EQUAL_STRING("", ib_last_error_message());

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_int(topic_of(node, topic_name('a')), "tick", 5));
    expect_tick(topic_of(other, topic_name('a')), 5);
}

/* NOD-09: a name is in a node once: a second addition is refused, hosted or guest, and the first is not disturbed. */
static void test_a_name_is_in_a_node_once(void) {
    const char* hosted = topic_name('a');
    const char* guest = topic_name('b');
    const char* path = write_definition('a', hosted);

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_create("robot", &node));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_host(node, hosted, path));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_guest(node, guest));
    ib_topic_t* first = topic_of(node, hosted);
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_int(first, "tick", 9));

    TEST_ASSERT_EQUAL_HEX(IB_ERR_TOPIC_EXISTS, ib_node_host(node, hosted, path));
    TEST_ASSERT_NOT_NULL(strstr(ib_last_error_message(), hosted));
    TEST_ASSERT_EQUAL_HEX(IB_ERR_TOPIC_EXISTS, ib_node_guest(node, hosted));
    TEST_ASSERT_EQUAL_HEX(IB_ERR_TOPIC_EXISTS, ib_node_guest(node, guest));
    TEST_ASSERT_EQUAL_HEX(IB_ERR_TOPIC_EXISTS, ib_node_host(node, guest, write_definition('b', guest)));

    TEST_ASSERT_EQUAL_PTR(first, topic_of(node, hosted));
    expect_tick(first, 9);
}

/* NOD-10: a topic hosted by a call is refused for a wrong name, a wrong file, or a running host; the node stays as it was. */
static void test_a_refused_host_by_call(void) {
    const char* name = topic_name('a');
    ib_topic_t* topic = NULL;

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_create("robot", &node));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_create("first", &other));

    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_NAME, ib_node_host(node, "my-camera", write_definition('a', name)));
    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_NAME, ib_node_guest(node, "my-camera"));
    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_FILE, ib_node_host(node, name, "/no/such/file.json"));
    TEST_ASSERT_EQUAL_HEX(IB_ERR_NAME_MISMATCH, ib_node_host(node, name, write_definition('b', "front_cam")));

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_host(other, name, write_definition('a', name)));
    TEST_ASSERT_EQUAL_HEX(IB_ERR_ALREADY_HOSTED, ib_node_host(node, name, write_definition('a', name)));

    TEST_ASSERT_EQUAL_HEX(IB_ERR_UNKNOWN_TOPIC, ib_node_topic(node, name, &topic));
    TEST_ASSERT_EQUAL_HEX(IB_ERR_UNKNOWN_TOPIC, ib_node_topic(node, "my-camera", &topic));

    /* A refusal leaves the name free in the node: it can be a guest of the topic. */
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_guest(node, name));
    expect_tick(topic_of(node, name), 7);
}

/* NOD-11: many topics: a topic given before others were added is still the same, and still works. */
static void test_many_topics(void) {
    char name[32];

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_create("robot", &node));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_host(node, topic_name('a'), write_definition('a', topic_name('a'))));
    ib_topic_t* first = topic_of(node, topic_name('a'));

    for (int i = 0; i < 50; i++) {
        snprintf(name, sizeof(name), "%sg%d", prefix, i);
        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_guest(node, name));
    }

    TEST_ASSERT_EQUAL_PTR(first, topic_of(node, topic_name('a')));
    expect_tick(first, 7);

    snprintf(name, sizeof(name), "%sg%d", prefix, 49);
    TEST_ASSERT_FALSE(is_available(topic_of(node, name)));
}

/* ---- The end of a node ---- */

/* NOD-12: closing a node stops the topics it hosts: a guest of another node sees the host absent, and the name is free. */
static void test_closing_a_node_stops_its_topics(void) {
    const char* name = topic_name('a');
    int64_t value = 0;
    bool is_none = false;

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_create("mover", &node));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_create("brain", &other));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_host(node, name, write_definition('a', name)));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_guest(other, name));
    expect_tick(topic_of(other, name), 7);

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_close(node));
    node = NULL;

    TEST_ASSERT_FALSE(is_available(topic_of(other, name)));
    TEST_ASSERT_EQUAL_HEX(IB_ERR_HOST_ABSENT, ib_read_int(topic_of(other, name), "tick", &value, &is_none));

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_create("mover", &node));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_host(node, name, write_definition('a', name)));
    expect_tick(topic_of(other, name), 7);
}

/* NOD-13: closing nothing is accepted. */
static void test_closing_nothing(void) { TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_close(NULL)); }

/* NOD-14: missing arguments. */
static void test_missing_arguments(void) {
    ib_node_t* result = NULL;
    ib_topic_t* topic = NULL;

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_create("robot", &node));

    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_ARGUMENT, ib_node_create(NULL, &result));
    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_ARGUMENT, ib_node_create("robot", NULL));
    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_ARGUMENT, ib_node_load(NULL, &result));
    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_ARGUMENT, ib_node_load(node_path, NULL));
    TEST_ASSERT_NULL(result);

    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_ARGUMENT, ib_node_host(NULL, "camera", node_path));
    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_ARGUMENT, ib_node_host(node, NULL, node_path));
    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_ARGUMENT, ib_node_host(node, "camera", NULL));
    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_ARGUMENT, ib_node_guest(NULL, "camera"));
    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_ARGUMENT, ib_node_guest(node, NULL));

    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_ARGUMENT, ib_node_topic(NULL, "camera", &topic));
    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_ARGUMENT, ib_node_topic(node, NULL, &topic));
    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_ARGUMENT, ib_node_topic(node, "camera", NULL));
}

int main(void) {
    setenv("IB_BRIDGE_PATH", "", 1); /* before any node: no test starts a bridge with the settings of the user */
    UNITY_BEGIN();
    RUN_TEST(test_a_node_created_by_its_name);
    RUN_TEST(test_a_node_from_a_file);
    RUN_TEST(test_two_nodes_talk);
    RUN_TEST(test_a_node_file_without_topics);
    RUN_TEST(test_a_load_is_all_or_nothing);
    RUN_TEST(test_a_refused_file);
    RUN_TEST(test_a_refused_inline_definition);
    RUN_TEST(test_topics_added_by_calls);
    RUN_TEST(test_a_name_is_in_a_node_once);
    RUN_TEST(test_a_refused_host_by_call);
    RUN_TEST(test_many_topics);
    RUN_TEST(test_closing_a_node_stops_its_topics);
    RUN_TEST(test_closing_nothing);
    RUN_TEST(test_missing_arguments);
    return UNITY_END();
}
