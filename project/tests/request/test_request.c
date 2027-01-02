/*
 * test_request.c — the request list: the lines a node writes in it, and what the bridge reads from it.
 *
 * Spec: docs/spec/4 - Remote Protocol.md, §5.
 * Plan: docs/TEST_PLAN.md §7, REQ-01 to REQ-15.
 * One Unity test program per module; its exit code is the number of failed tests.
 *
 * The bridge's side runs in the test itself (ib_bridge_requests_*): no program is started. The list has one name for
 * the whole machine: this program never runs beside another that hosts it (RESOURCE_LOCK in CMake). Each test has topic
 * names of its own. No test starts the cleanup utility of SharedMemory.
 */

#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "ironbark/ironbark.h"
#include "request/request.h"
#include "requests/requests.h"
#include "unity.h"

#define LINE_ABSENT 0
#define LINE_TRUE 1
#define LINE_NONE 2
#define LINE_OTHER 3

static char folder[PATH_MAX];
static char prefix[24]; /* what the names of the topics of the test start with */
static int test_number = 0;

static ib_bridge_requests_t* bridge = NULL;
static ib_node_t* node = NULL;
static ib_node_t* other = NULL;
static ib_node_t* host = NULL;
static sm_t* raw = NULL; /* the list, opened with SharedMemory itself: to look at its lines and to write wrong ones */

static uint8_t bytes[IB_BRIDGE_REQUESTS_SIZE];

/* ---- Helpers ---- */

static void quiet(sm_err_t code, const char* message, void* user_data) {
    (void)code;
    (void)message;
    (void)user_data;
}

/* The name of a topic of the test: the prefix and a letter. */
static const char* topic_name(char letter) {
    static char names[8][32];
    static int next = 0;
    char* name = names[next++ % 8];

    snprintf(name, 32, "%s%c", prefix, letter);
    return name;
}

static const char* write_file(const char* file_name, const char* content) {
    static char paths[4][PATH_MAX + 64];
    static int next = 0;
    char* path = paths[next++ % 4];

    snprintf(path, PATH_MAX + 64, "%s/%s", folder, file_name);

    FILE* file = fopen(path, "w");
    TEST_ASSERT_NOT_NULL_MESSAGE(file, path);
    fputs(content, file);
    fclose(file);
    return path;
}

/* Host a topic with one int field "tick", in the node `host`. */
static void start_host(char letter) {
    char content[256];

    snprintf(content, sizeof(content), "{ \"version\": 2, \"name\": \"%s\", \"fields\": [{ \"name\": \"tick\", \"type\": \"int\", \"default\": 7 }] }", topic_name(letter));

    if (!host) TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_create("host", &host));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_host(host, topic_name(letter), write_file("topic.json", content)));
}

static void stop_host(void) {
    ib_node_close(host);
    host = NULL;
}

static void start_bridge(void) { TEST_ASSERT_EQUAL_HEX_MESSAGE(IB_OK, ib_bridge_requests_start(&bridge), ib_last_error_message()); }

static void stop_bridge(void) {
    ib_bridge_requests_stop(bridge);
    bridge = NULL;
}

/* A node with one guest topic. */
static ib_node_t* guest_of(char letter) {
    ib_node_t* result = NULL;

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_create("guest", &result));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_guest(result, topic_name(letter)));
    return result;
}

/* Read a topic as a program does; gives the code. */
static ib_err_t read_tick(ib_node_t* of, char letter) {
    ib_topic_t* topic = NULL;
    int64_t tick = 0;
    bool is_none = false;

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_topic(of, topic_name(letter), &topic));
    return ib_read_int(topic, "tick", &tick, &is_none);
}

/* What the bridge reads now. */
static ib_bridge_wanted_t wanted_now(void) {
    ib_bridge_wanted_t wanted = {0};

    TEST_ASSERT_EQUAL_HEX_MESSAGE(IB_OK, ib_bridge_requests_read(bridge, &wanted), ib_last_error_message());
    return wanted;
}

static void expect_wanted(const char* first, const char* second, int line) {
    ib_bridge_wanted_t wanted = wanted_now();
    size_t count = (first ? 1 : 0) + (second ? 1 : 0);

    UNITY_TEST_ASSERT_EQUAL_UINT(count, wanted.count, line, "the number of topics wanted");
    if (first) UNITY_TEST_ASSERT_EQUAL_STRING(first, wanted.names[0], line, NULL);
    if (second) UNITY_TEST_ASSERT_EQUAL_STRING(second, wanted.names[1], line, NULL);
}
#define EXPECT_WANTED(first, second) expect_wanted((first), (second), __LINE__)

static sm_t* raw_list(void) {
    if (!raw) {
        sm_open_options_t options = SM_OPEN_OPTIONS_DEFAULT;
        options.wait_timeout_ms = 0;
        TEST_ASSERT_EQUAL_HEX(SM_ERR_OK, sm_open_name(IB_REQUEST_LIST_NAME, &options, &raw));
    }
    return raw;
}

/*
 * Look at the list itself: the state of the first line of a process for a topic, its key, and the number of lines of the
 * list. `key_found` may be NULL, as `pairs`.
 */
static int line_state(long pid, const char* name, uint32_t* pairs, char* key_found) {
    char start[32];
    char key[IB_REQUEST_KEY_SIZE] = "";
    size_t used = 0;
    bool is_none = false;
    bool done = false;
    bool found = false;
    bool looking = true;
    uint32_t count = 0;
    int state = LINE_ABSENT;
    sm_cursor_t cursor;

    snprintf(start, sizeof(start), "%ld.", pid);

    TEST_ASSERT_EQUAL_HEX(SM_ERR_OK, sm_read_dict(raw_list(), IB_REQUEST_FIELD_WANTED, bytes, sizeof(bytes), &used, &is_none));
    TEST_ASSERT_FALSE(is_none);
    TEST_ASSERT_EQUAL_HEX(SM_ERR_OK, sm_cursor_begin(&cursor, bytes, used, SM_TYPE_DICT, &count));

    while (!done) {
        sm_element_t element;

        TEST_ASSERT_EQUAL_HEX(SM_ERR_OK, sm_cursor_next(&cursor, &element, &done));
        if (done || element.depth != 1 || !looking) continue;

        if (element.is_key) {
            found = false;
            if (element.tag != SM_TYPE_STRING || element.size >= sizeof(key)) continue;

            memcpy(key, element.bytes, element.size);
            key[element.size] = '\0';

            const char* slash = strchr(key, '/');
            found = strncmp(key, start, strlen(start)) == 0 && slash && strcmp(slash + 1, name) == 0;
        } else if (found) {
            state = element.tag == SM_TYPE_NONE ? LINE_NONE : element.tag == SM_TYPE_BOOL && element.value.b ? LINE_TRUE : LINE_OTHER;
            if (key_found) snprintf(key_found, IB_REQUEST_KEY_SIZE, "%s", key);
            looking = false;
        }
    }

    if (pairs) *pairs = count;
    return state;
}

static uint64_t list_id(void) {
    uint64_t id = 0;
    bool is_none = false;

    TEST_ASSERT_EQUAL_HEX(SM_ERR_OK, sm_read_uint(raw_list(), IB_REQUEST_FIELD_ID, &id, &is_none));
    return id;
}

/* Write one line with SharedMemory itself, as no node does: any key, and a value true, none, false or the int 1. */
static void write_line(const char* key, char value) {
    uint8_t pair[128];
    size_t used = 0;
    sm_writer_t writer;

    TEST_ASSERT_EQUAL_HEX(SM_ERR_OK, sm_writer_begin(&writer, pair, sizeof(pair), SM_TYPE_DICT, 1));
    sm_put_string(&writer, key, strlen(key));
    if (value == 't') sm_put_bool(&writer, true);
    if (value == 'f') sm_put_bool(&writer, false);
    if (value == 'n') sm_put_none(&writer);
    if (value == 'i') sm_put_int(&writer, SM_DTYPE_INT64, 1);
    TEST_ASSERT_EQUAL_HEX(SM_ERR_OK, sm_writer_end(&writer, &used));
    TEST_ASSERT_EQUAL_HEX(SM_ERR_OK, sm_update_dict(raw_list(), IB_REQUEST_FIELD_WANTED, pair, used));
}

/* A process number that no process has: a child that ended and was waited for. */
static long dead_pid(void) {
    pid_t child = fork();
    TEST_ASSERT_TRUE(child >= 0);
    if (child == 0) _exit(0);

    TEST_ASSERT_EQUAL(child, waitpid(child, NULL, 0));
    return (long)child;
}

void setUp(void) {
    test_number++;
    snprintf(prefix, sizeof(prefix), "rq%ld_%d", (long)getpid() % 100000, test_number);

    snprintf(folder, sizeof(folder), "/tmp/ib_request_XXXXXX");
    TEST_ASSERT_NOT_NULL(mkdtemp(folder));
}

void tearDown(void) {
    char command[PATH_MAX + 16];

    ib_node_close(node);
    ib_node_close(other);
    ib_node_close(host);
    node = other = host = NULL;

    sm_close(raw);
    raw = NULL;
    stop_bridge();

    snprintf(command, sizeof(command), "rm -rf '%s'", folder);
    TEST_ASSERT_EQUAL(0, system(command));
}

/* ---- Tests ---- */

/* REQ-01: without a bridge, a guest topic works as before and nothing is created: IRONBark stays local. */
static void test_without_a_bridge(void) {
    sm_open_options_t options = SM_OPEN_OPTIONS_DEFAULT;
    sm_t* list = NULL;

    options.wait_timeout_ms = 0;

    node = guest_of('a');
    TEST_ASSERT_EQUAL_HEX(IB_ERR_HOST_ABSENT, read_tick(node, 'a'));
    /* Not there, or left without a host by a bridge that was killed: never one that works. */
    TEST_ASSERT_NOT_EQUAL(SM_ERR_OK, sm_open_name(IB_REQUEST_LIST_NAME, &options, &list));

    start_host('a');
    TEST_ASSERT_EQUAL_HEX(IB_OK, read_tick(node, 'a'));
}

/* REQ-02: a guest topic that is not on the machine is asked for when it is set up, by a line of its process. */
static void test_a_guest_asks(void) {
    uint32_t pairs = 0;

    start_bridge();
    EXPECT_WANTED(NULL, NULL);

    node = guest_of('a');
    EXPECT_WANTED(topic_name('a'), NULL);
    TEST_ASSERT_EQUAL(LINE_TRUE, line_state((long)getpid(), topic_name('a'), &pairs, NULL));
    TEST_ASSERT_EQUAL_UINT32(1, pairs);
}

/* REQ-03: a topic that is on the machine is not asked for; it is, once a call finds its host absent. */
static void test_a_local_topic_is_not_asked(void) {
    start_bridge();
    start_host('a');

    node = guest_of('a');
    TEST_ASSERT_EQUAL_HEX(IB_OK, read_tick(node, 'a'));
    EXPECT_WANTED(NULL, NULL);

    stop_host();
    EXPECT_WANTED(NULL, NULL); /* no call yet: the node does nothing by itself */

    TEST_ASSERT_EQUAL_HEX(IB_ERR_HOST_ABSENT, read_tick(node, 'a'));
    EXPECT_WANTED(topic_name('a'), NULL);
}

/* REQ-04: the line is written once: the calls that follow, with the host absent, write nothing. */
static void test_the_line_is_written_once(void) {
    start_bridge();
    node = guest_of('a');

    /* A line that the test makes false: a node that wrote again would make it true again. */
    char key[IB_REQUEST_KEY_SIZE];
    TEST_ASSERT_EQUAL(LINE_TRUE, line_state((long)getpid(), topic_name('a'), NULL, key));
    write_line(key, 'f');

    for (int i = 0; i < 10; i++) TEST_ASSERT_EQUAL_HEX(IB_ERR_HOST_ABSENT, read_tick(node, 'a'));

    TEST_ASSERT_EQUAL(LINE_OTHER, line_state((long)getpid(), topic_name('a'), NULL, NULL));
    EXPECT_WANTED(NULL, NULL);
}

/* REQ-05: the topics of a node file are asked for too; the names come sorted, each once. */
static void test_a_node_file(void) {
    char content[512];

    snprintf(content, sizeof(content), "{ \"version\": 2, \"name\": \"reader\", \"guest\": [\"%s\", \"%s\"] }", topic_name('b'), topic_name('a'));

    start_bridge();
    TEST_ASSERT_EQUAL_HEX_MESSAGE(IB_OK, ib_node_load(write_file("node.json", content), &node), ib_last_error_message());
    other = guest_of('a');

    EXPECT_WANTED(topic_name('a'), topic_name('b'));
}

/* REQ-06: a topic is wanted as long as one node wants it, also for two nodes of one process: each guest topic has a
 * line of its own. A node that closes makes its lines none. */
static void test_a_node_that_closes(void) {
    uint32_t pairs = 0;

    start_bridge();
    node = guest_of('a');
    other = guest_of('a');
    EXPECT_WANTED(topic_name('a'), NULL);
    line_state(0, "x", &pairs, NULL);
    TEST_ASSERT_EQUAL_UINT32(2, pairs);

    ib_node_close(node);
    node = NULL;
    EXPECT_WANTED(topic_name('a'), NULL);

    ib_node_close(other);
    other = NULL;
    EXPECT_WANTED(NULL, NULL);
    TEST_ASSERT_EQUAL(LINE_NONE, line_state((long)getpid(), topic_name('a'), &pairs, NULL));
    TEST_ASSERT_EQUAL_UINT32(2, pairs);
}

/* REQ-07: nodes of two processes have a line each: the topic is wanted until the last one closes. */
static void test_two_processes(void) {
    int to_child[2];
    int to_parent[2];
    char byte = 0;

    start_bridge();
    TEST_ASSERT_EQUAL(0, pipe(to_child));
    TEST_ASSERT_EQUAL(0, pipe(to_parent));

    const char* name = topic_name('a');
    pid_t child = fork();
    TEST_ASSERT_TRUE(child >= 0);
    if (child == 0) {
        ib_node_t* mine = NULL;
        bool good = ib_node_create("child", &mine) == IB_OK && ib_node_guest(mine, name) == IB_OK;

        good = write(to_parent[1], "s", 1) == 1 && good; /* set up */
        good = read(to_child[0], &byte, 1) == 1 && good; /* told to close */
        ib_node_close(mine);
        _exit(good ? 0 : 1);
    }

    node = guest_of('a');
    TEST_ASSERT_EQUAL(1, read(to_parent[0], &byte, 1));
    TEST_ASSERT_EQUAL(LINE_TRUE, line_state((long)child, name, NULL, NULL));
    TEST_ASSERT_EQUAL(LINE_TRUE, line_state((long)getpid(), name, NULL, NULL));

    ib_node_close(node);
    node = NULL;
    EXPECT_WANTED(name, NULL);

    int status = 0;
    TEST_ASSERT_EQUAL(1, write(to_child[1], "c", 1));
    TEST_ASSERT_EQUAL(child, waitpid(child, &status, 0));
    TEST_ASSERT_TRUE(WIFEXITED(status) && WEXITSTATUS(status) == 0);

    /* Looked at before the bridge reads: a dead process asks for nothing anyway (REQ-08). */
    TEST_ASSERT_EQUAL(LINE_NONE, line_state((long)child, name, NULL, NULL));
    EXPECT_WANTED(NULL, NULL);

    close(to_child[0]), close(to_child[1]), close(to_parent[0]), close(to_parent[1]);
}

/* REQ-08: the line of a process that died without closing asks for nothing. */
static void test_a_dead_process(void) {
    int to_parent[2];
    char byte = 0;

    start_bridge();
    TEST_ASSERT_EQUAL(0, pipe(to_parent));

    const char* name = topic_name('a');
    pid_t child = fork();
    TEST_ASSERT_TRUE(child >= 0);
    if (child == 0) {
        ib_node_t* mine = NULL;
        bool good = ib_node_create("child", &mine) == IB_OK && ib_node_guest(mine, name) == IB_OK;

        good = write(to_parent[1], "s", 1) == 1 && good;
        for (;;) pause();
    }

    TEST_ASSERT_EQUAL(1, read(to_parent[0], &byte, 1));
    EXPECT_WANTED(name, NULL);

    kill(child, SIGKILL);
    TEST_ASSERT_EQUAL(child, waitpid(child, NULL, 0));

    TEST_ASSERT_EQUAL(LINE_TRUE, line_state((long)child, name, NULL, NULL));
    EXPECT_WANTED(NULL, NULL);

    close(to_parent[0]), close(to_parent[1]);
}

/* REQ-09: after the bridge restarted, a node asks again at the first call that finds the host absent, not before. */
static void test_the_bridge_restarts(void) {
    start_bridge();
    node = guest_of('a');
    uint64_t first = ib_bridge_requests_id(bridge);

    sm_close(raw);
    raw = NULL;
    stop_bridge();
    start_bridge();
    TEST_ASSERT_NOT_EQUAL(first, ib_bridge_requests_id(bridge));
    EXPECT_WANTED(NULL, NULL);

    TEST_ASSERT_EQUAL_HEX(IB_ERR_HOST_ABSENT, read_tick(node, 'a'));
    EXPECT_WANTED(topic_name('a'), NULL);
}

/* REQ-10: the bridge stops: the nodes go on, local, and close without an error; a line of the old list is not
 * wanted in a new one. */
static void test_the_bridge_stops(void) {
    start_bridge();
    node = guest_of('a');
    other = guest_of('b');
    stop_bridge();

    TEST_ASSERT_EQUAL_HEX(IB_ERR_HOST_ABSENT, read_tick(node, 'a'));
    start_host('a');
    TEST_ASSERT_EQUAL_HEX(IB_OK, read_tick(node, 'a'));
    ib_node_close(node);
    node = NULL;

    /* The other node wrote nothing in the new list: its close asks for nothing there. */
    start_bridge();
    ib_node_close(other);
    other = NULL;
    TEST_ASSERT_NOT_EQUAL(LINE_TRUE, line_state((long)getpid(), topic_name('b'), NULL, NULL));
    EXPECT_WANTED(NULL, NULL);
}

/* REQ-11: a line that is not one asks for nothing, and does not hide the good ones. */
static void test_wrong_lines(void) {
    char key[IB_REQUEST_KEY_SIZE + 64];
    long me = (long)getpid();

    start_bridge();

    write_line("camera", 't');       /* no process number */
    write_line(".1/camera", 't');    /* an empty one */
    write_line("0.1/camera", 't');   /* no process has 0 */
    write_line("-4.1/camera", 't');  /* nor a negative number */
    write_line("12x.1/camera", 't'); /* not a number */
    write_line("", 't');
    snprintf(key, sizeof(key), "%ld/camera", me);
    write_line(key, 't'); /* no serial */
    snprintf(key, sizeof(key), "%ld./camera", me);
    write_line(key, 't'); /* an empty one */
    snprintf(key, sizeof(key), "%ld.x/camera", me);
    write_line(key, 't'); /* not a number */
    snprintf(key, sizeof(key), "%ld.1/", me);
    write_line(key, 't'); /* no name */
    snprintf(key, sizeof(key), "%ld.1/not a name", me);
    write_line(key, 't');
    snprintf(key, sizeof(key), "%ld.1/abcdefghijklmnopqrstuvwxyz", me);
    write_line(key, 't'); /* 26 characters: one too many */
    snprintf(key, sizeof(key), "%ld.1/%s", me, topic_name('f'));
    write_line(key, 'f'); /* false */
    snprintf(key, sizeof(key), "%ld.1/%s", me, topic_name('i'));
    write_line(key, 'i'); /* 1 is not true */
    snprintf(key, sizeof(key), "99999999999999999999.1/%s", topic_name('l'));
    write_line(key, 't'); /* a number too large */

    /* An int key, and a value that is a dict holding what looks like a line. */
    uint8_t pairs[128];
    size_t used = 0;
    sm_writer_t writer;
    snprintf(key, sizeof(key), "%ld.1/%s", me, topic_name('d'));
    sm_writer_begin(&writer, pairs, sizeof(pairs), SM_TYPE_DICT, 2);
    sm_put_int(&writer, SM_DTYPE_INT64, me);
    sm_put_bool(&writer, true);
    sm_put_string(&writer, "nested", 6);
    sm_put_container(&writer, SM_TYPE_DICT, 1);
    sm_put_string(&writer, key, strlen(key));
    sm_put_bool(&writer, true);
    TEST_ASSERT_EQUAL_HEX(SM_ERR_OK, sm_writer_end(&writer, &used));
    TEST_ASSERT_EQUAL_HEX(SM_ERR_OK, sm_update_dict(raw_list(), IB_REQUEST_FIELD_WANTED, pairs, used));

    EXPECT_WANTED(NULL, NULL);

    node = guest_of('a');
    EXPECT_WANTED(topic_name('a'), NULL);
}

/* REQ-12: when too many lines ask for nothing, the list is cleaned: the good lines stay, under a new id. */
static void test_the_list_is_cleaned(void) {
    char key[IB_REQUEST_KEY_SIZE];
    uint32_t pairs = 0;
    long dead = dead_pid();

    start_bridge();
    node = guest_of('a');
    uint64_t id = list_id();
    TEST_ASSERT_EQUAL_UINT64(id, ib_bridge_requests_id(bridge));

    /* As many as allowed: nothing is cleaned. */
    for (int i = 0; i < IB_BRIDGE_REQUESTS_STALE_MAX; i++) {
        snprintf(key, sizeof(key), "%ld.1/old%d", dead, i);
        write_line(key, i % 2 ? 't' : 'n'); /* a dead process, or a closed node */
    }
    EXPECT_WANTED(topic_name('a'), NULL);
    TEST_ASSERT_EQUAL_UINT64(id, list_id());
    line_state(0, "x", &pairs, NULL);
    TEST_ASSERT_EQUAL_UINT32(IB_BRIDGE_REQUESTS_STALE_MAX + 1, pairs);

    /* One more. */
    snprintf(key, sizeof(key), "%ld.1/last", dead);
    write_line(key, 'n');
    EXPECT_WANTED(topic_name('a'), NULL);

    TEST_ASSERT_NOT_EQUAL(id, list_id());
    TEST_ASSERT_EQUAL_UINT64(list_id(), ib_bridge_requests_id(bridge));
    TEST_ASSERT_EQUAL(LINE_TRUE, line_state((long)getpid(), topic_name('a'), &pairs, NULL));
    TEST_ASSERT_EQUAL_UINT32(1, pairs);
    EXPECT_WANTED(topic_name('a'), NULL);

    /* The node closes after the cleaning, without a call in between: its line, kept under the new id, is made none. */
    ib_node_close(node);
    node = NULL;
    EXPECT_WANTED(NULL, NULL);
}

/* REQ-13: a line lost by a cleaning is written again at the next call that finds the host absent. */
static void test_a_lost_line_is_written_again(void) {
    char key[IB_REQUEST_KEY_SIZE];
    long dead = dead_pid();

    start_bridge();
    node = guest_of('a');

    /* The line disappears as if it had arrived while the bridge was cleaning: made none, then cleaned away. */
    TEST_ASSERT_EQUAL(LINE_TRUE, line_state((long)getpid(), topic_name('a'), NULL, key));
    write_line(key, 'n');
    for (int i = 0; i < IB_BRIDGE_REQUESTS_STALE_MAX; i++) {
        snprintf(key, sizeof(key), "%ld.1/old%d", dead, i);
        write_line(key, 'n');
    }
    EXPECT_WANTED(NULL, NULL);
    TEST_ASSERT_EQUAL(LINE_ABSENT, line_state((long)getpid(), topic_name('a'), NULL, NULL));

    TEST_ASSERT_EQUAL_HEX(IB_ERR_HOST_ABSENT, read_tick(node, 'a'));
    EXPECT_WANTED(topic_name('a'), NULL);
}

/* REQ-14: no topic may have the name of the request list. */
static void test_the_name_is_reserved(void) {
    char content[256];

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_create("guest", &node));
    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_NAME, ib_node_guest(node, IB_REQUEST_LIST_NAME));
    TEST_ASSERT_NOT_NULL(strstr(ib_last_error_message(), "request list"));

    const char* definition = write_file("list.json", "{ \"version\": 2, \"name\": \"" IB_REQUEST_LIST_NAME "\", \"fields\": [{ \"name\": \"id\", \"type\": \"int\" }] }");
    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_NAME, ib_node_host(node, IB_REQUEST_LIST_NAME, definition));

    snprintf(content, sizeof(content), "{ \"version\": 2, \"name\": \"reader\", \"guest\": [\"%s\"] }", IB_REQUEST_LIST_NAME);
    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_FILE, ib_node_load(write_file("guest.json", content), &other)); /* in a file: spec 5 */
    TEST_ASSERT_NULL(other);

    snprintf(content, sizeof(content), "{ \"version\": 2, \"name\": \"writer\", \"host\": { \"%s\": \"list.json\" } }", IB_REQUEST_LIST_NAME);
    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_FILE, ib_node_load(write_file("host.json", content), &other));
    TEST_ASSERT_NULL(other);
}

/* REQ-15: one bridge per machine: a second list is refused while the first is there, and accepted after. */
static void test_one_list_per_machine(void) {
    ib_bridge_requests_t* second = NULL;

    start_bridge();
    TEST_ASSERT_EQUAL_HEX(IB_ERR_ALREADY_HOSTED, ib_bridge_requests_start(&second));
    TEST_ASSERT_NULL(second);
    TEST_ASSERT_NOT_NULL(strstr(ib_last_error_message(), "already running"));

    stop_bridge();
    start_bridge();
    TEST_ASSERT_NOT_EQUAL(0, ib_bridge_requests_id(bridge));
}

int main(void) {
    setenv("IB_BRIDGE_PATH", "", 1); /* before any node: no test starts a bridge with the settings of the user */
    setenv("SM_CLEANUP_PATH", "", 1);
    sm_set_warning_handler(quiet, NULL);

    UNITY_BEGIN();
    RUN_TEST(test_without_a_bridge);
    RUN_TEST(test_a_guest_asks);
    RUN_TEST(test_a_local_topic_is_not_asked);
    RUN_TEST(test_the_line_is_written_once);
    RUN_TEST(test_a_node_file);
    RUN_TEST(test_a_node_that_closes);
    RUN_TEST(test_two_processes);
    RUN_TEST(test_a_dead_process);
    RUN_TEST(test_the_bridge_restarts);
    RUN_TEST(test_the_bridge_stops);
    RUN_TEST(test_wrong_lines);
    RUN_TEST(test_the_list_is_cleaned);
    RUN_TEST(test_a_lost_line_is_written_again);
    RUN_TEST(test_the_name_is_reserved);
    RUN_TEST(test_one_list_per_machine);
    return UNITY_END();
}
