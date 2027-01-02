/*
 * test_file.c — the node file: what is read from it, and what is refused.
 *
 * Spec: docs/spec/2 - JSON Files.md.
 * Plan: docs/TEST_PLAN.md §2, FIL-01 to FIL-20.
 * One Unity test program per module; its exit code is the number of failed tests.
 *
 * Every file is written by the test into a folder of its own, made in setUp and removed in tearDown.
 */

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "error/error.h"
#include "file/file.h"
#include "unity.h"

static char folder[PATH_MAX]; /* the folder of the test, as an absolute path without links */
static char node_path[PATH_MAX + 32];

/* ---- Helpers ---- */

static void write_file(const char* name, const char* content) {
    char path[PATH_MAX + 64];
    snprintf(path, sizeof(path), "%s/%s", folder, name);

    FILE* file = fopen(path, "w");
    TEST_ASSERT_NOT_NULL_MESSAGE(file, path);
    fputs(content, file);
    fclose(file);
}

/* Write the node file and read it: gives the code, and the description when it is read. */
static ib_err_t read_node(const char* content, ib_file_t** file) {
    write_file("node.json", content);
    return ib_file_read(node_path, file);
}

/* Check that a node file is refused with a code, with a message, and that the result is left untouched. */
static void expect_refused(ib_err_t code, const char* content) {
    ib_file_t* untouched = (ib_file_t*)&folder;
    ib_file_t* file = untouched;

    TEST_ASSERT_EQUAL_HEX_MESSAGE(code, read_node(content, &file), content);
    TEST_ASSERT_EQUAL_PTR_MESSAGE(untouched, file, content);
    TEST_ASSERT_NOT_EQUAL_MESSAGE('\0', ib_last_error_message()[0], content);
}

void setUp(void) {
    char made[] = "/tmp/ib_test_file_XXXXXX";

    TEST_ASSERT_NOT_NULL(mkdtemp(made));
    TEST_ASSERT_NOT_NULL(realpath(made, folder));
    mkdir("/tmp/ib_test_file_elsewhere", 0700); /* may be there already */

    char topics[PATH_MAX + 32];
    snprintf(topics, sizeof(topics), "%s/topics", folder);
    TEST_ASSERT_EQUAL_INT(0, mkdir(topics, 0700));

    snprintf(node_path, sizeof(node_path), "%s/node.json", folder);
}

void tearDown(void) {
    char command[PATH_MAX + 32];

    snprintf(command, sizeof(command), "rm -rf '%s'", folder);
    TEST_ASSERT_EQUAL_INT(0, system(command));
    rmdir("/tmp/ib_test_file_elsewhere");
}

/* ---- What is read ---- */

/* FIL-01: the example of spec 2: the name, an inline topic, a topic by path, a guest, in the order of the file. */
static void test_the_example_of_the_spec_is_read(void) {
    ib_file_t* file = NULL;
    char expected[PATH_MAX + 64];

    write_file("topics/camera.json", "{ \"version\": 2, \"name\": \"camera\", \"fields\": [{ \"name\": \"tick\", \"type\": \"int\", \"default\": 0 }] }");

    TEST_ASSERT_EQUAL_HEX(IB_OK, read_node("{ \"version\": 2, \"name\": \"test\","
                                           "  \"host\": {"
                                           "    \"sender_1\": { \"fields\": [{ \"name\": \"tick\", \"type\": \"int\", \"default\": 0 }] },"
                                           "    \"camera\": \"topics/camera.json\" },"
                                           "  \"guest\": [\"other_topic\"] }",
                                           &file));
    TEST_ASSERT_NOT_NULL(file);
    TEST_ASSERT_EQUAL_STRING("", ib_last_error_message());

    TEST_ASSERT_EQUAL_STRING("test", file->name);
    TEST_ASSERT_EQUAL_size_t(2, file->host_count);
    TEST_ASSERT_EQUAL_size_t(1, file->guest_count);

    TEST_ASSERT_EQUAL_STRING("sender_1", file->hosts[0].name);
    TEST_ASSERT_NULL(file->hosts[0].path);
    TEST_ASSERT_EQUAL_STRING("{\"fields\":[{\"name\":\"tick\",\"type\":\"int\",\"default\":0}],\"name\":\"sender_1\",\"version\":2}", file->hosts[0].definition);

    snprintf(expected, sizeof(expected), "%s/topics/camera.json", folder);
    TEST_ASSERT_EQUAL_STRING("camera", file->hosts[1].name);
    TEST_ASSERT_NULL(file->hosts[1].definition);
    TEST_ASSERT_EQUAL_STRING(expected, file->hosts[1].path);

    TEST_ASSERT_EQUAL_STRING("other_topic", file->guests[0]);

    ib_file_free(file);
}

/* FIL-02: an inline definition that has its name and its version keeps them: nothing is added twice. */
static void test_an_inline_definition_keeps_its_own_name_and_version(void) {
    ib_file_t* file = NULL;

    TEST_ASSERT_EQUAL_HEX(IB_OK, read_node("{ \"version\": 2, \"name\": \"n\", \"host\": { \"legs\": { \"version\": 2, \"name\": \"legs\", \"fields\": [] } } }", &file));
    TEST_ASSERT_EQUAL_STRING("{\"version\":2,\"name\":\"legs\",\"fields\":[]}", file->hosts[0].definition);
    ib_file_free(file);
}

/* FIL-03: a file with neither "host" nor "guest", or with both empty, gives a node with no topic. */
static void test_a_file_without_topics_is_accepted(void) {
    const char* contents[] = {
        "{ \"version\": 2, \"name\": \"alone\" }",
        "{ \"version\": 2, \"name\": \"alone\", \"host\": {}, \"guest\": [] }",
    };

    for (size_t i = 0; i < 2; i++) {
        ib_file_t* file = NULL;

        TEST_ASSERT_EQUAL_HEX_MESSAGE(IB_OK, read_node(contents[i], &file), contents[i]);
        TEST_ASSERT_EQUAL_STRING("alone", file->name);
        TEST_ASSERT_EQUAL_size_t(0, file->host_count);
        TEST_ASSERT_EQUAL_size_t(0, file->guest_count);
        ib_file_free(file);
    }
}

/* FIL-04: "info" is accepted and not used. */
static void test_info_is_accepted(void) {
    ib_file_t* file = NULL;

    TEST_ASSERT_EQUAL_HEX(IB_OK, read_node("{ \"version\": 2, \"name\": \"n\", \"info\": \"the brain of the robot\" }", &file));
    ib_file_free(file);
}

/* FIL-05: a relative path is relative to the folder of the node file, not to the folder the program is in. */
static void test_a_relative_path_is_relative_to_the_node_file(void) {
    ib_file_t* file = NULL;
    char expected[PATH_MAX + 64];
    char before[PATH_MAX];

    write_file("topics/camera.json", "{ \"name\": \"camera\" }");
    write_file("node.json", "{ \"version\": 2, \"name\": \"n\", \"host\": { \"camera\": \"topics/camera.json\" } }");

    TEST_ASSERT_NOT_NULL(getcwd(before, sizeof(before)));
    TEST_ASSERT_EQUAL_INT(0, chdir("/tmp/ib_test_file_elsewhere"));
    ib_err_t err = ib_file_read(node_path, &file);
    TEST_ASSERT_EQUAL_INT(0, chdir(before));

    TEST_ASSERT_EQUAL_HEX(IB_OK, err);
    snprintf(expected, sizeof(expected), "%s/topics/camera.json", folder);
    TEST_ASSERT_EQUAL_STRING(expected, file->hosts[0].path);
    ib_file_free(file);
}

/* FIL-06: the node file itself may be given by a relative path; the path of its topic is absolute all the same. */
static void test_a_node_file_given_by_a_relative_path(void) {
    ib_file_t* file = NULL;
    char expected[PATH_MAX + 64];
    char before[PATH_MAX];

    write_file("topics/camera.json", "{ \"name\": \"camera\" }");
    write_file("node.json", "{ \"version\": 2, \"name\": \"n\", \"host\": { \"camera\": \"topics/camera.json\" } }");

    TEST_ASSERT_NOT_NULL(getcwd(before, sizeof(before)));
    TEST_ASSERT_EQUAL_INT(0, chdir(folder));
    ib_err_t err = ib_file_read("node.json", &file);
    TEST_ASSERT_EQUAL_INT(0, chdir(before));

    TEST_ASSERT_EQUAL_HEX(IB_OK, err);
    snprintf(expected, sizeof(expected), "%s/topics/camera.json", folder);
    TEST_ASSERT_EQUAL_STRING(expected, file->hosts[0].path);
    ib_file_free(file);
}

/* FIL-07: an absolute path is used as it is. */
static void test_an_absolute_path_is_used_as_it_is(void) {
    ib_file_t* file = NULL;
    char absolute[PATH_MAX + 64];
    char content[2 * PATH_MAX];

    write_file("camera.json", "{ \"name\": \"camera\" }");
    snprintf(absolute, sizeof(absolute), "%s/camera.json", folder);
    snprintf(content, sizeof(content), "{ \"version\": 2, \"name\": \"n\", \"host\": { \"camera\": \"%s\" } }", absolute);

    TEST_ASSERT_EQUAL_HEX(IB_OK, read_node(content, &file));
    TEST_ASSERT_EQUAL_STRING(absolute, file->hosts[0].path);
    ib_file_free(file);
}

/* ---- What is refused: the file ---- */

/* FIL-08: a file that is missing. */
static void test_a_missing_file_is_refused(void) {
    ib_file_t* untouched = (ib_file_t*)&folder;
    ib_file_t* file = untouched;

    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_FILE, ib_file_read(node_path, &file));
    TEST_ASSERT_EQUAL_PTR(untouched, file);
    TEST_ASSERT_NOT_NULL(strstr(ib_last_error_message(), "node.json"));
}

/* FIL-09: a file that is not one well-formed JSON object. */
static void test_a_badly_formed_file_is_refused(void) {
    expect_refused(IB_ERR_INVALID_FILE, "");
    expect_refused(IB_ERR_INVALID_FILE, "{ \"version\": 2, \"name\": \"n\"");
    expect_refused(IB_ERR_INVALID_FILE, "{ \"version\": 2, \"name\": \"n\" } more");
    expect_refused(IB_ERR_INVALID_FILE, "[]");
    expect_refused(IB_ERR_INVALID_FILE, "\"node\"");
}

/* FIL-10: a file larger than the limit. */
static void test_a_file_too_large_is_refused(void) {
    FILE* file = fopen(node_path, "w");
    TEST_ASSERT_NOT_NULL(file);

    /* Valid JSON all along: a text of spaces, then the object. Only the size refuses it. */
    char spaces[4096];
    memset(spaces, ' ', sizeof(spaces));
    for (size_t written = 0; written <= IB_FILE_MAX_SIZE; written += sizeof(spaces)) fwrite(spaces, 1, sizeof(spaces), file);
    fputs("{ \"version\": 2, \"name\": \"n\" }", file);
    fclose(file);

    ib_file_t* result = NULL;
    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_FILE, ib_file_read(node_path, &result));
    TEST_ASSERT_NULL(result);
}

/* ---- What is refused: the keys of the node ---- */

/* FIL-11: "version" is required and is 2. A file of IRONbark 1 has none, and is known by its keys "sender" and
 * "listener": the message says so, and not "unknown key". */
static void test_a_wrong_version_is_refused(void) {
    expect_refused(IB_ERR_INVALID_FILE, "{ \"name\": \"n\", \"sender\": {}, \"listener\": {} }");
    TEST_ASSERT_NOT_NULL(strstr(ib_last_error_message(), "IRONbark 1"));
    expect_refused(IB_ERR_INVALID_FILE, "{ \"version\": 2, \"name\": \"n\", \"listener\": {} }");
    TEST_ASSERT_NOT_NULL(strstr(ib_last_error_message(), "IRONbark 1"));

    expect_refused(IB_ERR_INVALID_FILE, "{ \"name\": \"n\" }");
    expect_refused(IB_ERR_INVALID_FILE, "{ \"version\": 1, \"name\": \"n\" }");
    expect_refused(IB_ERR_INVALID_FILE, "{ \"version\": 3, \"name\": \"n\" }");
    expect_refused(IB_ERR_INVALID_FILE, "{ \"version\": 2.5, \"name\": \"n\" }");
    expect_refused(IB_ERR_INVALID_FILE, "{ \"version\": \"2\", \"name\": \"n\" }");
}

/* FIL-12: "name" is required and follows the pattern of a SharedMemory name. */
static void test_a_wrong_node_name_is_refused(void) {
    expect_refused(IB_ERR_INVALID_FILE, "{ \"version\": 2 }");
    expect_refused(IB_ERR_INVALID_FILE, "{ \"version\": 2, \"name\": 5 }");
    expect_refused(IB_ERR_INVALID_FILE, "{ \"version\": 2, \"name\": \"\" }");
    expect_refused(IB_ERR_INVALID_FILE, "{ \"version\": 2, \"name\": \"1robot\" }");
    expect_refused(IB_ERR_INVALID_FILE, "{ \"version\": 2, \"name\": \"my-robot\" }");
    expect_refused(IB_ERR_INVALID_FILE, "{ \"version\": 2, \"name\": \"abcdefghijklmnopqrstuvwxyz\" }");
}

/* FIL-13: the pattern of a name: a letter, then letters, digits or _, 1 to 25 characters. */
static void test_the_pattern_of_a_name(void) {
    TEST_ASSERT_TRUE(ib_file_name_is_valid("a"));
    TEST_ASSERT_TRUE(ib_file_name_is_valid("Robot_2"));
    TEST_ASSERT_TRUE(ib_file_name_is_valid("abcdefghijklmnopqrstuvwxy"));

    TEST_ASSERT_FALSE(ib_file_name_is_valid(NULL));
    TEST_ASSERT_FALSE(ib_file_name_is_valid(""));
    TEST_ASSERT_FALSE(ib_file_name_is_valid("_a"));
    TEST_ASSERT_FALSE(ib_file_name_is_valid("2a"));
    TEST_ASSERT_FALSE(ib_file_name_is_valid("a b"));
    TEST_ASSERT_FALSE(ib_file_name_is_valid("a.b"));
    TEST_ASSERT_FALSE(ib_file_name_is_valid("caf\xC3\xA9"));
    TEST_ASSERT_FALSE(ib_file_name_is_valid("abcdefghijklmnopqrstuvwxyz"));
}

/* FIL-14: an unknown key is refused, and the message names it; so are a key written twice and an "info" that is no text. */
static void test_an_unknown_key_is_refused(void) {
    expect_refused(IB_ERR_INVALID_FILE, "{ \"version\": 2, \"name\": \"n\", \"hots\": {} }");
    TEST_ASSERT_NOT_NULL(strstr(ib_last_error_message(), "hots"));

    expect_refused(IB_ERR_INVALID_FILE, "{ \"version\": 2, \"name\": \"n\", \"Host\": {} }");
    expect_refused(IB_ERR_INVALID_FILE, "{ \"version\": 2, \"name\": \"n\", \"name\": \"n\" }");
    expect_refused(IB_ERR_INVALID_FILE, "{ \"version\": 2, \"name\": \"n\", \"info\": \"a\", \"info\": \"b\" }");
    expect_refused(IB_ERR_INVALID_FILE, "{ \"version\": 2, \"name\": \"n\", \"info\": 5 }");
}

/* ---- What is refused: the topics ---- */

/* FIL-15: "host" is an object whose values are a definition or a path, and whose keys are valid names. */
static void test_a_wrong_host_is_refused(void) {
    expect_refused(IB_ERR_INVALID_FILE, "{ \"version\": 2, \"name\": \"n\", \"host\": [] }");
    expect_refused(IB_ERR_INVALID_FILE, "{ \"version\": 2, \"name\": \"n\", \"host\": { \"legs\": 5 } }");
    expect_refused(IB_ERR_INVALID_FILE, "{ \"version\": 2, \"name\": \"n\", \"host\": { \"legs\": null } }");
    expect_refused(IB_ERR_INVALID_FILE, "{ \"version\": 2, \"name\": \"n\", \"host\": { \"my-legs\": {} } }");
    expect_refused(IB_ERR_INVALID_FILE, "{ \"version\": 2, \"name\": \"n\", \"host\": { \"legs\": {}, \"legs\": {} } }");
}

/* FIL-16: "guest" is a list of valid names, each one once, none of them hosted by the node. */
static void test_a_wrong_guest_is_refused(void) {
    expect_refused(IB_ERR_INVALID_FILE, "{ \"version\": 2, \"name\": \"n\", \"guest\": {} }");
    expect_refused(IB_ERR_INVALID_FILE, "{ \"version\": 2, \"name\": \"n\", \"guest\": \"camera\" }");
    expect_refused(IB_ERR_INVALID_FILE, "{ \"version\": 2, \"name\": \"n\", \"guest\": [5] }");
    expect_refused(IB_ERR_INVALID_FILE, "{ \"version\": 2, \"name\": \"n\", \"guest\": [\"my-camera\"] }");
    expect_refused(IB_ERR_INVALID_FILE, "{ \"version\": 2, \"name\": \"n\", \"guest\": [\"camera\", \"camera\"] }");
    expect_refused(IB_ERR_INVALID_FILE, "{ \"version\": 2, \"name\": \"n\", \"host\": { \"camera\": {} }, \"guest\": [\"camera\"] }");
}

/* FIL-17: an inline definition named otherwise than its key is a name mismatch; a name that is no text, an invalid file. */
static void test_an_inline_name_that_differs_is_refused(void) {
    expect_refused(IB_ERR_NAME_MISMATCH, "{ \"version\": 2, \"name\": \"n\", \"host\": { \"camera\": { \"name\": \"front_cam\", \"fields\": [] } } }");
    TEST_ASSERT_NOT_NULL(strstr(ib_last_error_message(), "front_cam"));

    expect_refused(IB_ERR_NAME_MISMATCH, "{ \"version\": 2, \"name\": \"n\", \"host\": { \"camera\": { \"name\": \"Camera\" } } }");
    expect_refused(IB_ERR_INVALID_FILE, "{ \"version\": 2, \"name\": \"n\", \"host\": { \"camera\": { \"name\": 5 } } }");
}

/* FIL-18: a definition by path: its file is there, is a JSON object, has a name, and this name is the key. */
static void test_a_wrong_definition_file_is_refused(void) {
    const char* node = "{ \"version\": 2, \"name\": \"n\", \"host\": { \"camera\": \"topics/cam.json\" } }";

    expect_refused(IB_ERR_INVALID_FILE, node); /* no file */

    write_file("topics/cam.json", "{ \"name\": \"front_cam\" }");
    expect_refused(IB_ERR_NAME_MISMATCH, node);

    write_file("topics/cam.json", "{ \"fields\": [] }");
    expect_refused(IB_ERR_INVALID_FILE, node);

    write_file("topics/cam.json", "[]");
    expect_refused(IB_ERR_INVALID_FILE, node);

    write_file("topics/cam.json", "{ \"name\": ");
    expect_refused(IB_ERR_INVALID_FILE, node);
}

/* FIL-19: ib_file_check_definition, used for a topic hosted by a call. */
static void test_check_definition(void) {
    char path[PATH_MAX + 64];
    snprintf(path, sizeof(path), "%s/camera.json", folder);

    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_FILE, ib_file_check_definition(path, "camera"));
    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_ARGUMENT, ib_file_check_definition(NULL, "camera"));
    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_ARGUMENT, ib_file_check_definition(path, NULL));

    write_file("camera.json", "{ \"version\": 2, \"name\": \"camera\", \"fields\": [] }");
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_file_check_definition(path, "camera"));
    TEST_ASSERT_EQUAL_HEX(IB_ERR_NAME_MISMATCH, ib_file_check_definition(path, "legs"));
}

/* FIL-20: missing arguments are refused, and ending nothing is accepted. */
static void test_missing_arguments(void) {
    ib_file_t* file = NULL;

    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_ARGUMENT, ib_file_read(NULL, &file));
    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_ARGUMENT, ib_file_read(node_path, NULL));
    TEST_ASSERT_NULL(file);
    ib_file_free(NULL);
}

int main(void) {
    setenv("IB_BRIDGE_PATH", "", 1); /* before any node: no test starts a bridge with the settings of the user */
    UNITY_BEGIN();
    RUN_TEST(test_the_example_of_the_spec_is_read);
    RUN_TEST(test_an_inline_definition_keeps_its_own_name_and_version);
    RUN_TEST(test_a_file_without_topics_is_accepted);
    RUN_TEST(test_info_is_accepted);
    RUN_TEST(test_a_relative_path_is_relative_to_the_node_file);
    RUN_TEST(test_a_node_file_given_by_a_relative_path);
    RUN_TEST(test_an_absolute_path_is_used_as_it_is);
    RUN_TEST(test_a_missing_file_is_refused);
    RUN_TEST(test_a_badly_formed_file_is_refused);
    RUN_TEST(test_a_file_too_large_is_refused);
    RUN_TEST(test_a_wrong_version_is_refused);
    RUN_TEST(test_a_wrong_node_name_is_refused);
    RUN_TEST(test_the_pattern_of_a_name);
    RUN_TEST(test_an_unknown_key_is_refused);
    RUN_TEST(test_a_wrong_host_is_refused);
    RUN_TEST(test_a_wrong_guest_is_refused);
    RUN_TEST(test_an_inline_name_that_differs_is_refused);
    RUN_TEST(test_a_wrong_definition_file_is_refused);
    RUN_TEST(test_check_definition);
    RUN_TEST(test_missing_arguments);
    return UNITY_END();
}
