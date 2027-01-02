/*
 * test_machine.c — the file of the machine, ~/.ironbark/bridge.json: what is read, and what is refused.
 *
 * Spec: docs/spec/4 - Remote Protocol.md, §2.
 * Plan: docs/TEST_PLAN.md §15, MCH-01 to MCH-06.
 * One Unity test program per module; its exit code is the number of failed tests.
 *
 * Every file is written by the test into a folder of its own, which is also its home folder: the one of the user is never
 * read.
 */

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "ironbark/ironbark.h"
#include "machine/machine.h"
#include "unity.h"

static char folder[64];
static char path[PATH_MAX];
static ib_machine_t* machine = NULL;

/* ---- Helpers ---- */

static void write_file(const char* text) {
    FILE* file = fopen(path, "w");

    TEST_ASSERT_NOT_NULL(file);
    TEST_ASSERT_TRUE(fputs(text, file) >= 0);
    TEST_ASSERT_EQUAL(0, fclose(file));
}

static void read_text(const char* text) {
    ib_machine_free(machine);
    machine = NULL;
    write_file(text);
    TEST_ASSERT_EQUAL_HEX_MESSAGE(IB_OK, ib_machine_read(path, &machine), ib_last_error_message());
    TEST_ASSERT_EQUAL_STRING("", ib_last_error_message());
}

/* The file is refused, and the message names it and says why. */
static void refuse_text(const char* text, const char* why) {
    ib_machine_free(machine);
    machine = NULL;
    write_file(text);
    TEST_ASSERT_EQUAL_HEX_MESSAGE(IB_ERR_INVALID_FILE, ib_machine_read(path, &machine), text);
    TEST_ASSERT_NULL(machine);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(ib_last_error_message(), path), ib_last_error_message());
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(ib_last_error_message(), why), ib_last_error_message());
}

void setUp(void) {
    snprintf(folder, sizeof(folder), "/tmp/ib_machine_XXXXXX");
    TEST_ASSERT_NOT_NULL(mkdtemp(folder));
    snprintf(path, sizeof(path), "%s/bridge.json", folder);
    setenv("HOME", folder, 1);
}

void tearDown(void) {
    ib_machine_free(machine);
    machine = NULL;
    unlink(path);
    rmdir(folder);
}

/* ---- Tests ---- */

/* MCH-01: a group alone; everything else has the value of the spec. */
static void test_a_group_alone(void) {
    read_text("{\"group\": \"robot\"}");
    TEST_ASSERT_EQUAL_STRING("robot", machine->group);
    TEST_ASSERT_NULL(machine->key_file);
    TEST_ASSERT_EQUAL_UINT16(47800, machine->port);
    TEST_ASSERT_EQUAL_size_t(0, machine->peer_count);
    TEST_ASSERT_TRUE(machine->discovery);
    TEST_ASSERT_EQUAL_INT64(10000, machine->stop_after_ms);
}

/* MCH-02: every key, and the limits of the numbers. */
static void test_every_key(void) {
    read_text(
        "{\"stop_after\": 0.5, \"discovery\": false, \"peers\": [\"192.168.1.12\", \"laptop.local:50000\"], \"port\": 50001, "
        "\"key_file\": \"/etc/robot.key\", \"group\": \"robot\"}");
    TEST_ASSERT_EQUAL_STRING("/etc/robot.key", machine->key_file);
    TEST_ASSERT_EQUAL_UINT16(50001, machine->port);
    TEST_ASSERT_EQUAL_size_t(2, machine->peer_count);
    TEST_ASSERT_EQUAL_STRING("192.168.1.12", machine->peers[0]);
    TEST_ASSERT_EQUAL_STRING("laptop.local:50000", machine->peers[1]);
    TEST_ASSERT_FALSE(machine->discovery);
    TEST_ASSERT_EQUAL_INT64(500, machine->stop_after_ms);

    read_text("{\"group\": \"robot\", \"port\": 0, \"peers\": [], \"discovery\": true, \"stop_after\": 0}");
    TEST_ASSERT_EQUAL_UINT16(0, machine->port);
    TEST_ASSERT_EQUAL_size_t(0, machine->peer_count);
    TEST_ASSERT_TRUE(machine->discovery);
    TEST_ASSERT_EQUAL_INT64(0, machine->stop_after_ms);

    read_text("{\"group\": \"robot\", \"port\": 65535, \"stop_after\": 1000000}");
    TEST_ASSERT_EQUAL_UINT16(65535, machine->port);
    TEST_ASSERT_EQUAL_INT64(1000000000, machine->stop_after_ms);
}

/* MCH-03: "~/" is the home folder; a relative path is relative to the folder of the file, wherever the program is. */
static void test_the_path_of_the_key(void) {
    char expected[PATH_MAX];

    setenv("HOME", "/home/someone", 1);
    read_text("{\"group\": \"robot\", \"key_file\": \"~/.ironbark/robot.key\"}");
    TEST_ASSERT_EQUAL_STRING("/home/someone/.ironbark/robot.key", machine->key_file);

    read_text("{\"group\": \"robot\", \"key_file\": \"keys/robot.key\"}");
    snprintf(expected, sizeof(expected), "%s/keys/robot.key", folder);
    TEST_ASSERT_EQUAL_STRING(expected, machine->key_file);

    read_text("{\"group\": \"robot\", \"key_file\": \"/a/~/robot.key\"}");
    TEST_ASSERT_EQUAL_STRING("/a/~/robot.key", machine->key_file);

    unsetenv("HOME");
    refuse_text("{\"group\": \"robot\", \"key_file\": \"~/robot.key\"}", "HOME is not set");
}

/* MCH-04: each way to be wrong is refused, with the name of the file and the reason. */
static void test_wrong_files(void) {
    const struct {
        const char* text;
        const char* why;
    } wrong[] = {
        {"", "not well-formed JSON"},
        {"{\"group\": \"robot\"", "not well-formed JSON"},
        {"{\"group\": \"robot\"} more", "not well-formed JSON"},
        {"[\"robot\"]", "not a JSON object"},
        {"{}", "has no \"group\""},
        {"{\"key_file\": \"/a\"}", "has no \"group\""},
        {"{\"group\": 5}", "\"group\" is not a valid name"},
        {"{\"group\": \"\"}", "\"group\" is not a valid name"},
        {"{\"group\": \"my robot\"}", "\"group\" is not a valid name"},
        {"{\"group\": \"abcdefghijklmnopqrstuvwxyz\"}", "\"group\" is not a valid name"},
        {"{\"group\": \"robot\", \"keyfile\": \"/a\"}", "unknown key \"keyfile\""},
        {"{\"group\": \"robot\", \"Key_file\": \"/a\"}", "unknown key \"Key_file\""},
        {"{\"group\": \"robot\", \"group\": \"robot\"}", "\"group\" is written twice"},
        {"{\"group\": \"robot\", \"key_file\": \"\"}", "\"key_file\" is not"},
        {"{\"group\": \"robot\", \"key_file\": null}", "\"key_file\" is not"},
        {"{\"group\": \"robot\", \"port\": -1}", "\"port\" is not"},
        {"{\"group\": \"robot\", \"port\": 65536}", "\"port\" is not"},
        {"{\"group\": \"robot\", \"port\": 1.5}", "\"port\" is not"},
        {"{\"group\": \"robot\", \"port\": \"47800\"}", "\"port\" is not"},
        {"{\"group\": \"robot\", \"peers\": \"192.168.1.12\"}", "\"peers\" is not a list"},
        {"{\"group\": \"robot\", \"peers\": [\"a\", 5]}", "an element of \"peers\""},
        {"{\"group\": \"robot\", \"peers\": [\"a\", \"b:0\"]}", "'b:0'"},
        {"{\"group\": \"robot\", \"peers\": [\"a b\"]}", "'a b'"},
        {"{\"group\": \"robot\", \"discovery\": 0}", "\"discovery\" is neither"},
        {"{\"group\": \"robot\", \"stop_after\": -1}", "\"stop_after\" is not"},
        {"{\"group\": \"robot\", \"stop_after\": 1000001}", "\"stop_after\" is not"},
        {"{\"group\": \"robot\", \"stop_after\": \"10\"}", "\"stop_after\" is not"},
    };

    for (size_t i = 0; i < sizeof(wrong) / sizeof(wrong[0]); i++) refuse_text(wrong[i].text, wrong[i].why);

    TEST_ASSERT_EQUAL(0, unlink(path));
    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_FILE, ib_machine_read(path, &machine));
    TEST_ASSERT_NOT_NULL(strstr(ib_last_error_message(), path));
    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_FILE, ib_machine_read(folder, &machine)); /* a folder in its place */
    TEST_ASSERT_NULL(machine);
}

/* MCH-05: the path of a file of the folder of IRONBark; without HOME, or with one too long, there is none. */
static void test_the_folder(void) {
    char found[IB_MACHINE_PATH_SIZE];
    static char longest[2 * PATH_MAX];

    setenv("HOME", "/home/someone", 1);
    TEST_ASSERT_TRUE(ib_machine_path("bridge.json", found));
    TEST_ASSERT_EQUAL_STRING("/home/someone/.ironbark/bridge.json", found);

    setenv("HOME", "", 1);
    TEST_ASSERT_FALSE(ib_machine_path("bridge.json", found));
    unsetenv("HOME");
    TEST_ASSERT_FALSE(ib_machine_path("bridge.json", found));

    memset(longest, 'a', sizeof(longest) - 1);
    setenv("HOME", longest, 1);
    TEST_ASSERT_FALSE(ib_machine_path("bridge.json", found));
}

/* MCH-06: the address of a bridge: an address or a name, then a port or not. What is refused touches nothing. */
static void test_addresses(void) {
    const char* const wrong[] = {"", ":1", "a b", "a:", "a:0", "a:65536", "a:1x", "a:1:2", "a:99999999999999999999", "a/b"};
    char host[IB_MACHINE_HOST_SIZE] = "before";
    char longest[IB_MACHINE_HOST_SIZE + 1];
    uint16_t port = 7;

    for (size_t i = 0; i < sizeof(wrong) / sizeof(wrong[0]); i++) {
        TEST_ASSERT_EQUAL_HEX_MESSAGE(IB_ERR_INVALID_ARGUMENT, ib_machine_read_address(wrong[i], 47800, host, &port), wrong[i]);
    }
    memset(longest, 'a', sizeof(longest));
    longest[IB_MACHINE_HOST_SIZE] = '\0';
    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_ARGUMENT, ib_machine_read_address(longest, 47800, host, &port));
    TEST_ASSERT_EQUAL_STRING("before", host);
    TEST_ASSERT_EQUAL_UINT16(7, port);

    longest[IB_MACHINE_HOST_SIZE - 1] = '\0';
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_machine_read_address(longest, 47800, host, &port));
    TEST_ASSERT_EQUAL_STRING(longest, host);
    TEST_ASSERT_EQUAL_UINT16(47800, port);
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_machine_read_address("my-robot.local:65535", 47800, host, &port));
    TEST_ASSERT_EQUAL_STRING("my-robot.local", host);
    TEST_ASSERT_EQUAL_UINT16(65535, port);
}

int main(void) {
    setenv("IB_BRIDGE_PATH", "", 1); /* before any node: no test starts a bridge with the settings of the user */
    UNITY_BEGIN();
    RUN_TEST(test_a_group_alone);
    RUN_TEST(test_every_key);
    RUN_TEST(test_the_path_of_the_key);
    RUN_TEST(test_wrong_files);
    RUN_TEST(test_the_folder);
    RUN_TEST(test_addresses);
    return UNITY_END();
}
