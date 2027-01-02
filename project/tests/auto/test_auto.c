/*
 * test_auto.c — the automatic start: a node starts the bridge of its machine, and the bridge stops after the last node.
 *
 * Spec: docs/spec/4 - Remote Protocol.md, §2.
 * Plan: docs/TEST_PLAN.md §17, AUT-01 to AUT-17.
 * One Unity test program per module; its exit code is the number of failed tests.
 *
 * These tests start real bridges. None may be the one of the user: HOME is a folder of the test, so are the file of the
 * machine, the log and the lock of the nodes (IB_NODES_LOCK), and IB_BRIDGE_PATH is the program just built. It is empty
 * outside a test. Each file of the machine asks for any free port and for no discovery: nothing is sent on the network.
 * The request list has one name for the whole machine: this program never runs beside another that hosts it (RESOURCE_LOCK
 * in CMake).
 *
 * A bridge started by a node is no child of the test: its process number is read in its log. It is stopped at the end of
 * each test, failed or not; should the test program itself die, it stops by itself, its nodes being gone.
 */

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "ironbark/ironbark.h"
#include "request/request.h"
#include "unity.h"
#include "wire/wire.h"

/** The longest wait for something that must come. */
#define WAIT_MS 10000
/** How long nothing must happen: several times the start of a bridge. */
#define QUIET_MS 300
/** What every file of the machine of these tests has. */
#define SAFE "\"group\": \"robot\", \"port\": 0, \"discovery\": false"
/** A bridge that goes on without a node longer than any test. */
#define LONG "{" SAFE ", \"stop_after\": 60}"
/** One that stops soon after the last node. */
#define SHORT_MS 500
#define SHORT "{" SAFE ", \"stop_after\": 0.5}"

static char home[64];
static char machine_path[PATH_MAX];
static char log_path[PATH_MAX];
static char topic[32];
static char search_path[8192]; /* PATH, as the test program got it */
static ib_node_t* nodes[2];
static pid_t children[2] = {-1, -1};
static int sockets[2] = {-1, -1};
static int test_number = 0;

/* ---- Helpers ---- */

static void quiet(sm_err_t code, const char* message, void* user_data) {
    (void)code;
    (void)message;
    (void)user_data;
}

static int64_t now_ms(void) {
    struct timespec now = {0};

    clock_gettime(CLOCK_MONOTONIC, &now);
    return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

static void wait_ms(int duration) { poll(NULL, 0, duration); }

static void write_file(const char* path, const char* text) {
    FILE* file = fopen(path, "w");

    TEST_ASSERT_NOT_NULL_MESSAGE(file, path);
    TEST_ASSERT_TRUE(fputs(text, file) >= 0);
    TEST_ASSERT_EQUAL(0, fclose(file));
}

/* Read a file as a text; empty when it is not there. */
static const char* read_file(const char* path) {
    static char text[16384];
    FILE* file = fopen(path, "r");
    size_t size = file ? fread(text, 1, sizeof(text) - 1, file) : 0;

    if (file) fclose(file);
    text[size] = '\0';
    return text;
}

static size_t count(const char* text, const char* part) {
    size_t found = 0;

    for (const char* at = strstr(text, part); at; at = strstr(at + 1, part)) found++;
    return found;
}

/* ---- Helpers: the bridge ---- */

static bool wait_list(bool is_there) {
    for (int64_t end = now_ms() + WAIT_MS; ib_request_list_is_there() != is_there && now_ms() < end;) wait_ms(10);
    return ib_request_list_is_there() == is_there;
}

/* The process of the bridge whose lines are in the log; 0 when it has none yet. */
static pid_t logged_process(void) {
    long process = 0;

    return sscanf(read_file(log_path), "process: %ld", &process) == 1 ? (pid_t)process : 0;
}

/* Tell whether a bridge that a node started is still there, whatever it is doing: it holds its log. */
static bool log_is_held(void) {
    int file = open(log_path, O_RDONLY | O_CLOEXEC);
    if (file < 0) return false;

    bool is_held = flock(file, LOCK_SH | LOCK_NB) != 0;
    close(file);
    return is_held;
}

/* A bridge has started and has printed its lines; gives its process. */
static pid_t expect_bridge(int line) {
    UNITY_TEST_ASSERT(wait_list(true), line, "no bridge came");
    for (int64_t end = now_ms() + WAIT_MS; !strstr(read_file(log_path), "key file") && !strstr(read_file(log_path), "secret key") && now_ms() < end;) wait_ms(10);

    pid_t process = logged_process();
    UNITY_TEST_ASSERT(process > 1, line, read_file(log_path));
    return process;
}
#define EXPECT_BRIDGE() expect_bridge(__LINE__)

/* No bridge comes. */
static void expect_no_bridge(int line) {
    wait_ms(QUIET_MS);
    UNITY_TEST_ASSERT(!ib_request_list_is_there(), line, "there is a bridge");
    UNITY_TEST_ASSERT(access(log_path, F_OK) != 0, line, "a bridge has made its log");
}
#define EXPECT_NO_BRIDGE() expect_no_bridge(__LINE__)

/* The bridge has stopped by itself. */
static void expect_stopped(int line) {
    UNITY_TEST_ASSERT(wait_list(false), line, "the bridge is still there");
    for (int64_t end = now_ms() + WAIT_MS; log_is_held() && now_ms() < end;) wait_ms(10);
    UNITY_TEST_ASSERT(!log_is_held(), line, "the process of the bridge is still there");
}
#define EXPECT_STOPPED() expect_stopped(__LINE__)

/* Stop the bridge of the test, if there is one. Its process number is its own as long as it holds the log, or the list. */
static bool stop_bridge(void) {
    for (int64_t end = now_ms() + WAIT_MS; (log_is_held() || ib_request_list_is_there()) && now_ms() < end;) {
        pid_t process = logged_process();
        if (process > 1) kill(process, SIGTERM);
        wait_ms(20);
    }
    return !log_is_held() && !ib_request_list_is_there();
}

/* ---- Helpers: the nodes ---- */

static ib_node_t* make_node(int i) {
    TEST_ASSERT_EQUAL_HEX_MESSAGE(IB_OK, ib_node_create("robot", &nodes[i]), ib_last_error_message());
    return nodes[i];
}

static void close_node(int i) {
    ib_node_close(nodes[i]);
    nodes[i] = NULL;
}

/* In a process of its own: make a node that hosts a topic and one that is its guest, and use them. */
static bool nodes_work(void) {
    char path[PATH_MAX];
    ib_node_t* host = NULL;
    ib_node_t* guest = NULL;
    ib_topic_t* read = NULL;
    int64_t value = 0;
    bool is_none = true;

    snprintf(path, sizeof(path), "%s/topic.json", home);
    FILE* file = fopen(path, "w");
    if (!file) return false;
    fprintf(file, "{\"version\": 2, \"name\": \"%s\", \"fields\": [{\"name\": \"i\", \"type\": \"int\", \"default\": 5}]}", topic);
    fclose(file);

    bool is_good = ib_node_create("host", &host) == IB_OK && ib_last_error_message()[0] == '\0' && ib_node_host(host, topic, path) == IB_OK;
    is_good = is_good && ib_node_create("guest", &guest) == IB_OK && ib_node_guest(guest, topic) == IB_OK && ib_node_topic(guest, topic, &read) == IB_OK;
    is_good = is_good && ib_read_int(read, "i", &value, &is_none) == IB_OK && !is_none && value == 5;
    ib_node_close(guest);
    ib_node_close(host);
    return is_good;
}

/* Run nodes_work in a new process, which has given no warning yet; gives what it printed on its errors. */
static const char* errors_of_nodes(int line) {
    static char errors[16384];
    size_t size = 0;
    ssize_t got = 0;
    int ends[2];
    int status = 0;

    UNITY_TEST_ASSERT(pipe(ends) == 0, line, "pipe");
    children[0] = fork();
    UNITY_TEST_ASSERT(children[0] >= 0, line, "fork");
    if (children[0] == 0) {
        dup2(ends[1], STDERR_FILENO);
        close(ends[0]);
        close(ends[1]);
        _exit(nodes_work() ? 0 : 1);
    }
    close(ends[1]);
    while ((got = read(ends[0], errors + size, sizeof(errors) - 1 - size)) > 0) size += (size_t)got;
    close(ends[0]);
    errors[size] = '\0';

    waitpid(children[0], &status, 0);
    children[0] = -1;
    UNITY_TEST_ASSERT(WIFEXITED(status) && WEXITSTATUS(status) == 0, line, errors);
    return errors;
}

/* Two nodes work, and the two together gave one warning, which says these two things. */
static void expect_warning(const char* first, const char* second, int line) {
    const char* errors = errors_of_nodes(line);

    UNITY_TEST_ASSERT_EQUAL_INT(1, count(errors, "ironbark: warning: "), line, errors);
    UNITY_TEST_ASSERT_EQUAL_INT(1, count(errors, "\n"), line, errors);
    UNITY_TEST_ASSERT(strstr(errors, first), line, errors);
    UNITY_TEST_ASSERT(strstr(errors, second), line, errors);
}
#define EXPECT_WARNING(first, second) expect_warning((first), (second), __LINE__)

/* A program in the place of the bridge: it says that it was started, waits for the file `go`, then becomes the bridge. */
static void hold_the_bridge(void) {
    char path[PATH_MAX];
    char text[4 * PATH_MAX];

    snprintf(path, sizeof(path), "%s/held", home);
    snprintf(text, sizeof(text), "#!/bin/sh\necho $$ >> '%s/started'\nwhile [ ! -e '%s/go' ]; do [ -d '%s' ] || exit 1; sleep 0.02; done\nexec '%s' \"$@\"\n", home, home, home, IB_BRIDGE_PROGRAM);
    write_file(path, text);
    TEST_ASSERT_EQUAL(0, chmod(path, 0700));
    setenv("IB_BRIDGE_PATH", path, 1);
}

static void let_go(void) {
    char path[PATH_MAX];

    snprintf(path, sizeof(path), "%s/go", home);
    write_file(path, "");
}

/* Run the program by hand to its end; gives its exit code and all that it printed. */
static int run(char* const argv[], char* text, size_t size) {
    int ends[2];
    int status = 0;
    size_t length = 0;
    ssize_t got = 0;

    TEST_ASSERT_EQUAL(0, pipe(ends));
    children[0] = fork();
    TEST_ASSERT_TRUE(children[0] >= 0);
    if (children[0] == 0) {
        dup2(ends[1], STDOUT_FILENO);
        dup2(ends[1], STDERR_FILENO);
        close(ends[0]);
        close(ends[1]);
        execv(IB_BRIDGE_PROGRAM, argv);
        _exit(127);
    }
    close(ends[1]);
    while ((got = read(ends[0], text + length, size - 1 - length)) > 0) length += (size_t)got;
    close(ends[0]);
    text[length] = '\0';
    waitpid(children[0], &status, 0);
    children[0] = -1;
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

/* Start a child that makes a node, then waits to be killed. In a group of its own, as a program of a terminal. */
static void start_node_process(void) {
    int ready[2];
    char byte = 0;

    TEST_ASSERT_EQUAL(0, pipe(ready));
    children[0] = fork();
    TEST_ASSERT_TRUE(children[0] >= 0);
    if (children[0] == 0) {
        ib_node_t* node = NULL;
        setpgid(0, 0);
        if (ib_node_create("robot", &node) == IB_OK && write(ready[1], "y", 1) == 1) {
            for (;;) pause();
        }
        _exit(1);
    }
    close(ready[1]);
    ssize_t got = read(ready[0], &byte, 1);
    close(ready[0]);
    TEST_ASSERT_EQUAL_MESSAGE(1, got, "the child made no node");
}

void setUp(void) {
    char path[PATH_MAX];

    test_number++;
    snprintf(topic, sizeof(topic), "au%ld_%d", (long)getpid() % 100000, test_number);
    snprintf(home, sizeof(home), "/tmp/ib_auto_XXXXXX");
    TEST_ASSERT_NOT_NULL(mkdtemp(home));
    snprintf(path, sizeof(path), "%s/.ironbark", home);
    TEST_ASSERT_EQUAL(0, mkdir(path, 0700));
    snprintf(machine_path, sizeof(machine_path), "%s/.ironbark/bridge.json", home);
    snprintf(log_path, sizeof(log_path), "%s/.ironbark/bridge.log", home);

    /* The home folder and the lock first: a bridge can be started from the last line on. */
    setenv("HOME", home, 1);
    snprintf(path, sizeof(path), "%s/nodes", home);
    setenv("IB_NODES_LOCK", path, 1);
    setenv("IB_BRIDGE_PATH", IB_BRIDGE_PROGRAM, 1);
}

void tearDown(void) {
    char command[PATH_MAX];

    setenv("IB_BRIDGE_PATH", "", 1);
    setenv("PATH", search_path, 1);
    for (int i = 0; i < 2; i++) {
        close_node(i);
        if (children[i] > 0) {
            kill(children[i], SIGTERM);
            waitpid(children[i], NULL, 0);
        }
        children[i] = -1;
        if (sockets[i] >= 0) close(sockets[i]);
        sockets[i] = -1;
    }

    /* Before the folder is removed: a bridge that can't see the lock of the nodes goes on for ever. */
    bool is_stopped = stop_bridge();
    TEST_ASSERT_TRUE_MESSAGE(is_stopped, "a bridge of the test is still there");

    snprintf(command, sizeof(command), "rm -rf '%s'", home);
    TEST_ASSERT_EQUAL(0, system(command));
}

/* ---- Tests: the start ---- */

/* AUT-01: with a file and no bridge, a node starts one: it appears, its lines are in the log. A second node starts none. */
static void test_a_node_starts_the_bridge(void) {
    write_file(machine_path, LONG);
    make_node(0);
    TEST_ASSERT_EQUAL_STRING("", ib_last_error_message());

    pid_t process = EXPECT_BRIDGE();
    TEST_ASSERT_NOT_NULL(strstr(read_file(log_path), "\ngroup: robot\nlistening: "));
    TEST_ASSERT_NOT_NULL(strstr(read_file(log_path), "\nkey: no\n"));
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(read_file(log_path), "(\"key_file\" in '"), read_file(log_path));

    make_node(1);
    wait_ms(QUIET_MS);
    TEST_ASSERT_EQUAL(process, logged_process());
    TEST_ASSERT_EQUAL_size_t_MESSAGE(1, count(read_file(log_path), "group: robot"), read_file(log_path));
    TEST_ASSERT_NULL(strstr(read_file(log_path), "already"));
}

/* AUT-02: no file, no HOME, or IB_BRIDGE_PATH empty: no bridge, and no warning. */
static void test_no_start(void) {
    TEST_ASSERT_EQUAL_STRING("", errors_of_nodes(__LINE__));
    EXPECT_NO_BRIDGE();

    write_file(machine_path, LONG);
    setenv("IB_BRIDGE_PATH", "", 1);
    TEST_ASSERT_EQUAL_STRING("", errors_of_nodes(__LINE__));
    EXPECT_NO_BRIDGE();

    setenv("IB_BRIDGE_PATH", IB_BRIDGE_PROGRAM, 1);
    unsetenv("HOME");
    const char* errors = errors_of_nodes(__LINE__);
    setenv("HOME", home, 1);
    TEST_ASSERT_EQUAL_STRING("", errors);
    EXPECT_NO_BRIDGE();
}

/* AUT-03: a program that is not there, can't be executed, or is not in PATH: the nodes work, and one warning names it. */
static void test_no_program(void) {
    char path[PATH_MAX];

    write_file(machine_path, LONG);
    setenv("IB_BRIDGE_PATH", "/nowhere/ib_bridge", 1);
    EXPECT_WARNING("'/nowhere/ib_bridge', given by IB_BRIDGE_PATH", strerror(ENOENT));

    snprintf(path, sizeof(path), "%s/ib_bridge", home);
    write_file(path, "");
    setenv("IB_BRIDGE_PATH", path, 1);
    EXPECT_WARNING(path, strerror(EACCES));
    unlink(path);

    unsetenv("IB_BRIDGE_PATH");
    setenv("PATH", home, 1);
    EXPECT_WARNING("'ib_bridge' can't be started", home);
    setenv("PATH", search_path, 1);
    EXPECT_NO_BRIDGE();
}

/* AUT-17: the node that starts a bridge without a key says so on its errors, once, where its user is: the bridge says it
 * in its log only. A program that starts no bridge says nothing, and neither does one whose group has a key. */
static void test_the_warning_without_a_key(void) {
    char key_path[PATH_MAX];

    write_file(machine_path, LONG);
    const char* errors = errors_of_nodes(__LINE__);
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, count(errors, "ironbark: warning: "), errors);
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, count(errors, "\n"), errors);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(errors, "without a key"), errors);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(errors, "read and write the topics"), errors);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(errors, machine_path), errors);
    EXPECT_BRIDGE();

    /* The bridge is there: these nodes start none. */
    TEST_ASSERT_EQUAL_STRING("", errors_of_nodes(__LINE__));
    TEST_ASSERT_TRUE(stop_bridge());

    snprintf(key_path, sizeof(key_path), "%s/.ironbark/robot.key", home);
    write_file(key_path, "the key of the test\n");
    write_file(machine_path, "{" SAFE ", \"stop_after\": 60, \"key_file\": \"robot.key\"}");
    TEST_ASSERT_EQUAL_STRING("", errors_of_nodes(__LINE__));
    EXPECT_BRIDGE();

    /* The bridge writes its lines one after the other: this one may come a moment after the first. */
    for (int64_t end = now_ms() + 2000; !strstr(read_file(log_path), "\nkey: yes\n") && now_ms() < end;) wait_ms(10);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(read_file(log_path), "\nkey: yes\n"), read_file(log_path));
}

/* AUT-04: without IB_BRIDGE_PATH, the program is found through PATH. */
static void test_through_path(void) {
    char folder[] = IB_BRIDGE_PROGRAM;

    *strrchr(folder, '/') = '\0';
    write_file(machine_path, LONG);
    setenv("PATH", folder, 1);
    unsetenv("IB_BRIDGE_PATH");
    make_node(0);
    EXPECT_BRIDGE();
}

/* AUT-05: a wrong file, or a key file that can't be read: the nodes work, one warning names the file and the reason, and
 * no bridge is started. */
static void test_wrong_files(void) {
    char missing[PATH_MAX];

    write_file(machine_path, "{" SAFE);
    EXPECT_WARNING(machine_path, "not well-formed JSON");
    write_file(machine_path, "{\"port\": 0, \"discovery\": false}");
    EXPECT_WARNING(machine_path, "has no \"group\"");
    write_file(machine_path, "{" SAFE ", \"keyfile\": \"robot.key\"}");
    EXPECT_WARNING(machine_path, "unknown key \"keyfile\"");
    write_file(machine_path, "{" SAFE ", \"key_file\": \"~/.ironbark/robot.key\"}");
    snprintf(missing, sizeof(missing), "its key file '%s/.ironbark/robot.key' can't be read", home);
    EXPECT_WARNING(machine_path, missing);
    EXPECT_NO_BRIDGE();
}

/* AUT-06: every way a node is made starts the bridge; a node that is refused starts none. */
static void test_a_loaded_node(void) {
    char path[PATH_MAX];

    write_file(machine_path, LONG);
    snprintf(path, sizeof(path), "%s/robot.json", home);

    write_file(path, "{\"version\": 2, \"name\": \"robot\", \"guest\": [\"ironbark_requests\"]}");
    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_FILE, ib_node_load(path, &nodes[0]));
    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_NAME, ib_node_create("not a name", &nodes[0]));
    EXPECT_NO_BRIDGE();

    write_file(path, "{\"version\": 2, \"name\": \"robot\"}");
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_load(path, &nodes[0]));
    EXPECT_BRIDGE();
}

/* AUT-07: the bridge is apart from the node that started it: it survives it, a SIGINT sent to the group of the node does
 * not reach it, it is no child of it and has none of its open files; a signal blocked by the node is not by the bridge. */
static void test_apart_from_the_node(void) {
    int ends[2];
    char byte = 0;
    sigset_t blocked;
    sigset_t before;

    write_file(machine_path, LONG);

    /* By this process: what the bridge gets from the one that starts it. */
    TEST_ASSERT_EQUAL(0, pipe(ends));
    sigemptyset(&blocked);
    sigaddset(&blocked, SIGTERM);
    sigprocmask(SIG_BLOCK, &blocked, &before);
    make_node(0);
    sigprocmask(SIG_SETMASK, &before, NULL);
    close(ends[1]);

    struct pollfd waited = {.fd = ends[0], .events = POLLIN};
    TEST_ASSERT_EQUAL_MESSAGE(1, poll(&waited, 1, WAIT_MS), "the bridge has an open file of the node");
    TEST_ASSERT_EQUAL(0, read(ends[0], &byte, 1));
    close(ends[0]);
    TEST_ASSERT_EQUAL(-1, waitpid(-1, NULL, WNOHANG));
    TEST_ASSERT_EQUAL(ECHILD, errno);

    pid_t process = EXPECT_BRIDGE();
    TEST_ASSERT_NOT_EQUAL(getsid(0), getsid(process));
    TEST_ASSERT_EQUAL(0, kill(process, SIGTERM));
    EXPECT_STOPPED();
    close_node(0);

    /* By a child: its end, by a signal to its whole group. */
    start_node_process();
    process = EXPECT_BRIDGE();
    TEST_ASSERT_EQUAL(0, kill(-children[0], SIGINT));
    TEST_ASSERT_EQUAL(children[0], waitpid(children[0], NULL, 0));
    children[0] = -1;
    wait_ms(QUIET_MS);
    TEST_ASSERT_EQUAL(0, kill(process, 0));
    TEST_ASSERT_TRUE(ib_request_list_is_there());
    TEST_ASSERT_NULL_MESSAGE(strstr(read_file(log_path), "stops"), read_file(log_path));
}

/* AUT-08: two nodes that start at the same time may start two bridges: one is left, and its log is whole. */
static void test_two_at_once(void) {
    char path[PATH_MAX];
    long started[2] = {0};

    write_file(machine_path, LONG);
    hold_the_bridge();
    make_node(0);
    make_node(1);
    snprintf(path, sizeof(path), "%s/started", home);
    for (int64_t end = now_ms() + WAIT_MS; count(read_file(path), "\n") < 2 && now_ms() < end;) wait_ms(10);
    TEST_ASSERT_EQUAL_MESSAGE(2, sscanf(read_file(path), "%ld %ld", &started[0], &started[1]), read_file(path));

    let_go();
    pid_t process = EXPECT_BRIDGE();
    TEST_ASSERT_TRUE(process == started[0] || process == started[1]);
    pid_t other = (pid_t)(process == started[0] ? started[1] : started[0]);
    for (int64_t end = now_ms() + WAIT_MS; kill(other, 0) == 0 && now_ms() < end;) wait_ms(10);
    TEST_ASSERT_EQUAL_MESSAGE(-1, kill(other, 0), "the second bridge is still there");

    wait_ms(QUIET_MS);
    TEST_ASSERT_TRUE(ib_request_list_is_there());
    TEST_ASSERT_EQUAL(process, logged_process());
    TEST_ASSERT_EQUAL_size_t_MESSAGE(1, count(read_file(log_path), "process: "), read_file(log_path));
    TEST_ASSERT_NULL_MESSAGE(strstr(read_file(log_path), "already"), read_file(log_path));
}

/* AUT-09: a bridge that was killed left its list behind: the next node starts another one. */
static void test_after_a_killed_bridge(void) {
    write_file(machine_path, LONG);
    make_node(0);
    pid_t process = EXPECT_BRIDGE();

    TEST_ASSERT_EQUAL(0, kill(process, SIGKILL));
    EXPECT_STOPPED();
    make_node(1);
    for (int64_t end = now_ms() + WAIT_MS; (logged_process() == process || logged_process() == 0) && now_ms() < end;) wait_ms(10);
    TEST_ASSERT_NOT_EQUAL(process, EXPECT_BRIDGE());
}

/* ---- Tests: a topic of another machine ---- */

/* Receive the next message of the bridge that is no PING. */
static void receive_message(int peer, uint8_t* bytes, size_t room, ib_bridge_message_t* message) {
    size_t size = 0;
    size_t used = 0;

    do {
        size = 0;
        used = 0;
        while (used == 0) {
            struct pollfd waited = {.fd = peer, .events = POLLIN};
            TEST_ASSERT_TRUE(size < room);
            TEST_ASSERT_EQUAL_MESSAGE(1, poll(&waited, 1, WAIT_MS), "no message of the bridge");
            TEST_ASSERT_EQUAL(1, read(peer, bytes + size, 1)); /* one byte at a time: nothing of the message after it */
            size++;
            TEST_ASSERT_EQUAL_HEX(IB_OK, ib_bridge_wire_decode(bytes, size, message, &used));
        }
    } while (message->type == IB_BRIDGE_PING);
}

static void send_message(int peer, ib_bridge_message_type_t type, const void* body, size_t size) {
    uint8_t head[IB_BRIDGE_WIRE_HEAD_MAX];
    size_t head_size = ib_bridge_wire_head(head, type, topic, size);

    TEST_ASSERT_EQUAL(head_size, write(peer, head, head_size));
    TEST_ASSERT_EQUAL(size, write(peer, body, size));
}

/* AUT-10: a guest whose first look comes before the bridge it started has its request list: it gets its topic a moment
 * later, by doing nothing but looking again. The test is the bridge of the other machine, given by "peers". */
static void test_a_topic_asked_before_the_bridge(void) {
    struct sockaddr_in address = {.sin_family = AF_INET};
    socklen_t address_size = sizeof(address);
    uint8_t bytes[256];
    char text[512];
    ib_bridge_message_t message;
    ib_topic_t* guest = NULL;
    bool available = true;

    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sockets[0] = socket(AF_INET, SOCK_STREAM, 0);
    TEST_ASSERT_TRUE(sockets[0] >= 0);
    TEST_ASSERT_EQUAL(0, bind(sockets[0], (const struct sockaddr*)&address, sizeof(address)));
    TEST_ASSERT_EQUAL(0, listen(sockets[0], 1));
    TEST_ASSERT_EQUAL(0, getsockname(sockets[0], (struct sockaddr*)&address, &address_size));
    snprintf(text, sizeof(text), "{" SAFE ", \"stop_after\": 60, \"peers\": [\"127.0.0.1:%u\"]}", (unsigned)ntohs(address.sin_port));
    write_file(machine_path, text);

    hold_the_bridge();
    make_node(0);
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_guest(nodes[0], topic));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_topic(nodes[0], topic, &guest));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_topic_available(guest, &available));
    TEST_ASSERT_FALSE(available);
    TEST_ASSERT_FALSE(ib_request_list_is_there());
    let_go();

    struct pollfd waited = {.fd = sockets[0], .events = POLLIN};
    TEST_ASSERT_EQUAL_MESSAGE(1, poll(&waited, 1, WAIT_MS), "the bridge did not connect to its peer");
    sockets[1] = accept(sockets[0], NULL, NULL);
    TEST_ASSERT_TRUE(sockets[1] >= 0);
    receive_message(sockets[1], bytes, sizeof(bytes), &message);
    TEST_ASSERT_EQUAL(IB_BRIDGE_HELLO, message.type);
    size_t size = ib_bridge_wire_hello(bytes, message.id ^ 1, NULL, "robot");
    TEST_ASSERT_EQUAL(size, write(sockets[1], bytes, size));

    /* One more look, and no other until the topic is there. */
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_topic_available(guest, &available));
    receive_message(sockets[1], bytes, sizeof(bytes), &message);
    TEST_ASSERT_EQUAL(IB_BRIDGE_WANT, message.type);
    TEST_ASSERT_EQUAL_STRING(topic, message.name);

    int length = snprintf(text, sizeof(text), "{ \"version\": 2, \"name\": \"%s\", \"fields\": [{ \"name\": \"i\", \"type\": \"int\", \"width\": 64 }] }", topic);
    send_message(sockets[1], IB_BRIDGE_DEFINITION, text, (size_t)length);
    send_message(sockets[1], IB_BRIDGE_VALUES, (const uint8_t[]){1, 0, 0, 0, 1, 8, 0, 0, 0, 42, 0, 0, 0, 0, 0, 0, 0}, 17);

    int64_t value = 0;
    bool is_none = true;
    for (int64_t end = now_ms() + WAIT_MS; (ib_read_int(guest, "i", &value, &is_none) != IB_OK || is_none) && now_ms() < end;) wait_ms(5);
    TEST_ASSERT_FALSE(is_none);
    TEST_ASSERT_EQUAL_INT64(42, value);
}

/* ---- Tests: the stop ---- */

/* AUT-11: the bridge stops `stop_after` after the last node ended, and not before: not while a node is left that hosts
 * only, or that has no topic. */
static void test_the_stop(void) {
    char path[PATH_MAX];
    char text[256];

    write_file(machine_path, SHORT);
    make_node(0);
    EXPECT_BRIDGE();
    snprintf(path, sizeof(path), "%s/topic.json", home);
    snprintf(text, sizeof(text), "{\"version\": 2, \"name\": \"%s\", \"fields\": [{\"name\": \"i\", \"type\": \"int\"}]}", topic);
    write_file(path, text);
    TEST_ASSERT_EQUAL_HEX_MESSAGE(IB_OK, ib_node_host(nodes[0], topic, path), ib_last_error_message());

    make_node(1);
    close_node(1);
    wait_ms(3 * SHORT_MS);
    TEST_ASSERT_TRUE_MESSAGE(ib_request_list_is_there(), "stopped while a node hosts a topic");

    int64_t closed_at = now_ms();
    close_node(0);
    EXPECT_STOPPED();
    /* Counted by the bridge from its last look that saw the node, up to two rounds before the close. */
    TEST_ASSERT_TRUE_MESSAGE(now_ms() - closed_at >= SHORT_MS - 250, "stopped too early");
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(read_file(log_path), "no node left: the bridge stops\n"), read_file(log_path));
}

/* AUT-12: a node that was killed has ended: the bridge stops. */
static void test_a_killed_node(void) {
    write_file(machine_path, SHORT);
    start_node_process();
    EXPECT_BRIDGE();
    wait_ms(2 * SHORT_MS);
    TEST_ASSERT_TRUE(ib_request_list_is_there());

    kill(children[0], SIGKILL);
    waitpid(children[0], NULL, 0);
    children[0] = -1;
    EXPECT_STOPPED();
}

/* AUT-13: a node that comes at the very moment the bridge stops, and still sees it, is never left without one. */
static void test_a_node_as_the_bridge_stops(void) {
    write_file(machine_path, "{" SAFE ", \"stop_after\": 0}");

    for (int turn = 0; turn < 20; turn++) {
        make_node(0);
        EXPECT_BRIDGE();
        close_node(0);

        /* It says that it stops, then ends its list, then looks for a node once more. */
        for (int64_t end = now_ms() + WAIT_MS; !strstr(read_file(log_path), "the bridge stops") && now_ms() < end;) {
        }
        make_node(0);
        wait_ms(50);
        TEST_ASSERT_TRUE_MESSAGE(wait_list(true), "a node without a bridge");
        close_node(0);
        EXPECT_STOPPED();
    }
}

/* AUT-14: a bridge started by hand does not stop by itself, whatever the file of the machine says. */
static void test_a_bridge_by_hand(void) {
    write_file(machine_path, "{" SAFE ", \"stop_after\": 0}");
    children[0] = fork();
    TEST_ASSERT_TRUE(children[0] >= 0);
    if (children[0] == 0) {
        int null = open("/dev/null", O_WRONLY);
        dup2(null, STDOUT_FILENO);
        dup2(null, STDERR_FILENO);
        execl(IB_BRIDGE_PROGRAM, "ib_bridge", "--group", "robot", "--port", "0", "--no-discovery", (char*)NULL);
        _exit(127);
    }
    TEST_ASSERT_TRUE(wait_list(true));

    make_node(0); /* and a node starts no other */
    close_node(0);
    wait_ms(1000);
    TEST_ASSERT_EQUAL(0, waitpid(children[0], NULL, WNOHANG));
    TEST_ASSERT_TRUE(ib_request_list_is_there());
    TEST_ASSERT_EQUAL_MESSAGE(-1, access(log_path, F_OK), "a node started a bridge");
}

/* ---- Tests: the program ---- */

/* AUT-15: the program refuses a wrong file with the exit code 1, the name of the file and the reason; above all it never
 * runs without the key that the file asks for. The options and --auto do not go together. */
static void test_the_program_refuses(void) {
    char* const argv[] = {"ib_bridge", "--auto", NULL};
    char text[4096];
    char expected[PATH_MAX + 128];
    char key_path[PATH_MAX];

    TEST_ASSERT_EQUAL(1, run(argv, text, sizeof(text)));
    snprintf(expected, sizeof(expected), "ib_bridge: The file '%s' can't be opened: %s\n", machine_path, strerror(ENOENT));
    TEST_ASSERT_EQUAL_STRING(expected, text);

    write_file(machine_path, "{" SAFE ", \"keyfile\": \"robot.key\"}");
    TEST_ASSERT_EQUAL(1, run(argv, text, sizeof(text)));
    snprintf(expected, sizeof(expected), "ib_bridge: The file '%s': unknown key \"keyfile\"\n", machine_path);
    TEST_ASSERT_EQUAL_STRING(expected, text);

    write_file(machine_path, "{" SAFE ", \"key_file\": \"robot.key\"}");
    TEST_ASSERT_EQUAL(1, run(argv, text, sizeof(text)));
    snprintf(key_path, sizeof(key_path), "%s/.ironbark/robot.key", home);
    snprintf(expected, sizeof(expected), "ib_bridge: the key file '%s': %s\n", key_path, strerror(ENOENT));
    TEST_ASSERT_EQUAL_STRING(expected, text);
    write_file(key_path, "\n");
    chmod(key_path, 0600);
    TEST_ASSERT_EQUAL(1, run(argv, text, sizeof(text)));
    snprintf(expected, sizeof(expected), "ib_bridge: the key file '%s': its first line is empty\n", key_path);
    TEST_ASSERT_EQUAL_STRING(expected, text);
    TEST_ASSERT_FALSE(ib_request_list_is_there());

    TEST_ASSERT_EQUAL(2, run((char* const[]){"ib_bridge", "--auto", "--group", "robot", NULL}, text, sizeof(text)));
    TEST_ASSERT_EQUAL(2, run((char* const[]){"ib_bridge", "--auto", "--no-discovery", NULL}, text, sizeof(text)));
    TEST_ASSERT_EQUAL(2, run((char* const[]){"ib_bridge", "--group", "robot", "--no-discovery", "--log", NULL}, text, sizeof(text)));

    /* With a good key: it runs with it. */
    write_file(key_path, "the key\n");
    chmod(key_path, 0600);
    make_node(0);
    TEST_ASSERT_TRUE(wait_list(true));
    for (int64_t end = now_ms() + WAIT_MS; !strstr(read_file(log_path), "key: ") && now_ms() < end;) wait_ms(10);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(read_file(log_path), "key: yes\n"), read_file(log_path));
    TEST_ASSERT_NULL(strstr(read_file(log_path), "the key\n"));
}

/* AUT-16: a log that can't be written does not stop the bridge. A lock that a node can't have: the node works, and the
 * warning says what the bridge will not see. */
static void test_no_log_and_no_lock(void) {
    write_file(machine_path, SHORT);
    TEST_ASSERT_EQUAL(0, mkdir(log_path, 0700));
    make_node(0);
    TEST_ASSERT_TRUE(wait_list(true));
    close_node(0);
    TEST_ASSERT_TRUE_MESSAGE(wait_list(false), "the bridge is still there");

    /* No program: a bridge that can't see the lock would go on for ever. */
    setenv("IB_BRIDGE_PATH", "/nowhere/ib_bridge", 1);
    setenv("IB_NODES_LOCK", "/nowhere/nodes", 1);
    EXPECT_WARNING("can't see this node", "/nowhere/nodes");
}

int main(void) {
    setenv("SM_CLEANUP_PATH", "", 1);
    snprintf(search_path, sizeof(search_path), "%s", getenv("PATH") ? getenv("PATH") : "/usr/bin:/bin");
    setenv("IB_BRIDGE_PATH", "", 1); /* but inside a test, whose home folder is its own */
    sm_set_warning_handler(quiet, NULL);

    UNITY_BEGIN();
    /* First: its processes come from this one, which must not have said the warning yet, as it does once it has started a
     * bridge without a key itself. */
    RUN_TEST(test_the_warning_without_a_key);
    RUN_TEST(test_a_node_starts_the_bridge);
    RUN_TEST(test_no_start);
    RUN_TEST(test_no_program);
    RUN_TEST(test_through_path);
    RUN_TEST(test_wrong_files);
    RUN_TEST(test_a_loaded_node);
    RUN_TEST(test_apart_from_the_node);
    RUN_TEST(test_two_at_once);
    RUN_TEST(test_after_a_killed_bridge);
    RUN_TEST(test_a_topic_asked_before_the_bridge);
    RUN_TEST(test_the_stop);
    RUN_TEST(test_a_killed_node);
    RUN_TEST(test_a_node_as_the_bridge_stops);
    RUN_TEST(test_a_bridge_by_hand);
    RUN_TEST(test_the_program_refuses);
    RUN_TEST(test_no_log_and_no_lock);
    return UNITY_END();
}
