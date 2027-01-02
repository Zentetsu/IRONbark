/*
 * test_presence.c — how a bridge knows that a node is left: the lock that each node holds.
 *
 * Spec: docs/spec/4 - Remote Protocol.md, §2.
 * Plan: docs/TEST_PLAN.md §16, PRS-01 to PRS-05.
 * One Unity test program per module; its exit code is the number of failed tests.
 *
 * The file of the lock is in a folder of the test: the nodes of the user are not seen, and no bridge of the user sees those
 * of the test.
 */

#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/wait.h>
#include <unistd.h>

#include "ironbark/ironbark.h"
#include "presence/presence.h"
#include "unity.h"

static char folder[64];
static char path[PATH_MAX];
static int locks[2] = {-1, -1};
static pid_t child = -1;

static ib_node_t* make_node(void) {
    ib_node_t* node = NULL;

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_create("robot", &node));
    return node;
}

void setUp(void) {
    snprintf(folder, sizeof(folder), "/tmp/ib_presence_XXXXXX");
    TEST_ASSERT_NOT_NULL(mkdtemp(folder));
    snprintf(path, sizeof(path), "%s/nodes", folder);
    setenv(IB_PRESENCE_VARIABLE, path, 1);
}

void tearDown(void) {
    if (child > 0) {
        kill(child, SIGKILL);
        waitpid(child, NULL, 0);
        child = -1;
    }
    for (int i = 0; i < 2; i++) {
        ib_presence_end(locks[i]);
        locks[i] = -1;
    }
    unlink(path);
    rmdir(folder);
}

/* PRS-01: two locks of one process: the place is empty again once both have ended, in any order. */
static void test_two_in_a_process(void) {
    TEST_ASSERT_TRUE(ib_presence_is_empty());
    for (int first = 0; first < 2; first++) {
        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_presence_begin(&locks[0]));
        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_presence_begin(&locks[1]));
        TEST_ASSERT_FALSE(ib_presence_is_empty());

        ib_presence_end(locks[first]);
        locks[first] = -1;
        TEST_ASSERT_FALSE(ib_presence_is_empty());
        ib_presence_end(locks[1 - first]);
        locks[1 - first] = -1;
        TEST_ASSERT_TRUE(ib_presence_is_empty());
        TEST_ASSERT_TRUE(ib_presence_is_empty()); /* a look keeps nothing */
    }
}

/* PRS-02: a node has its lock from its creation to its close, whatever way it is made; a node that is refused has none. */
static void test_a_node(void) {
    char file_path[PATH_MAX];
    ib_node_t* second = NULL;

    ib_node_t* node = make_node();
    TEST_ASSERT_FALSE(ib_presence_is_empty());

    snprintf(file_path, sizeof(file_path), "%s/node.json", folder);
    FILE* file = fopen(file_path, "w");
    TEST_ASSERT_NOT_NULL(file);
    fputs("{\"version\": 2, \"name\": \"second\"}", file);
    fclose(file);
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_load(file_path, &second));
    unlink(file_path);

    ib_node_close(node);
    TEST_ASSERT_FALSE(ib_presence_is_empty());
    ib_node_close(second);
    TEST_ASSERT_TRUE(ib_presence_is_empty());

    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_NAME, ib_node_create("not a name", &node));
    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_FILE, ib_node_load(file_path, &node));
    TEST_ASSERT_TRUE(ib_presence_is_empty());
}

/* PRS-03: a node of another process is seen; killed, it is not there any more. A program that the node starts does not
 * keep its lock. */
static void test_a_killed_process(void) {
    int ready[2];
    char byte = 0;

    TEST_ASSERT_EQUAL(0, pipe(ready));
    child = fork();
    TEST_ASSERT_TRUE(child >= 0);
    if (child == 0) {
        ib_node_t* node = NULL;
        bool is_made = ib_node_create("robot", &node) == IB_OK && system("sleep 3 > /dev/null 2>&1 &") == 0;
        if (write(ready[1], is_made ? "y" : "n", 1) == 1) pause();
        _exit(1);
    }
    TEST_ASSERT_EQUAL(1, read(ready[0], &byte, 1));
    close(ready[0]);
    close(ready[1]);
    TEST_ASSERT_EQUAL('y', byte);
    TEST_ASSERT_FALSE(ib_presence_is_empty());

    kill(child, SIGKILL);
    waitpid(child, NULL, 0);
    child = -1;
    TEST_ASSERT_TRUE(ib_presence_is_empty());
}

/* PRS-04: a file that can't be made: the lock is refused with the name of the file, the node is made all the same with no
 * message left, and the place is never said empty. The same for a link in the place of the file. */
static void test_no_file(void) {
    setenv(IB_PRESENCE_VARIABLE, "/nowhere/nodes", 1);
    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_FILE, ib_presence_begin(&locks[0]));
    TEST_ASSERT_EQUAL(-1, locks[0]);
    TEST_ASSERT_NOT_NULL(strstr(ib_last_error_message(), "/nowhere/nodes"));
    TEST_ASSERT_FALSE(ib_presence_is_empty());

    ib_node_t* node = make_node();
    TEST_ASSERT_EQUAL_STRING("", ib_last_error_message());
    ib_node_close(node);

    setenv(IB_PRESENCE_VARIABLE, path, 1);
    TEST_ASSERT_EQUAL(0, symlink("/dev/null", path));
    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_FILE, ib_presence_begin(&locks[0]));
    TEST_ASSERT_FALSE(ib_presence_is_empty());
}

/* PRS-05: a node that comes while a bridge looks gets its lock a moment later. */
static void test_while_a_bridge_looks(void) {
    int ready[2];
    char byte = 0;

    TEST_ASSERT_EQUAL(0, pipe(ready));
    child = fork();
    TEST_ASSERT_TRUE(child >= 0);
    if (child == 0) {
        FILE* file = fopen(path, "w");
        if (!file || flock(fileno(file), LOCK_EX) != 0 || write(ready[1], "y", 1) != 1) _exit(1);
        poll(NULL, 0, 50);
        _exit(0);
    }
    TEST_ASSERT_EQUAL(1, read(ready[0], &byte, 1));
    close(ready[0]);
    close(ready[1]);
    TEST_ASSERT_EQUAL_HEX_MESSAGE(IB_OK, ib_presence_begin(&locks[0]), ib_last_error_message());
}

int main(void) {
    setenv("SM_CLEANUP_PATH", "", 1);
    setenv("IB_BRIDGE_PATH", "", 1); /* before any node: no test starts a bridge with the settings of the user */
    UNITY_BEGIN();
    RUN_TEST(test_two_in_a_process);
    RUN_TEST(test_a_node);
    RUN_TEST(test_a_killed_process);
    RUN_TEST(test_no_file);
    RUN_TEST(test_while_a_bridge_looks);
    return UNITY_END();
}
