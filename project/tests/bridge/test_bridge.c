/*
 * test_bridge.c — the ib_bridge program: its arguments, what it prints, how it stops.
 *
 * Spec: docs/spec/4 - Remote Protocol.md.
 * Plan: docs/TEST_PLAN.md §8, BRG-01 to BRG-09.
 * One Unity test program per module; its exit code is the number of failed tests.
 *
 * The program is started by the test and stopped by it (its own children only). The request list has one name for the
 * whole machine: this program never runs beside another that hosts it (RESOURCE_LOCK in CMake). No test starts the
 * cleanup utility of SharedMemory: the children inherit SM_CLEANUP_PATH="".
 */

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "ironbark/ironbark.h"
#include "proof/proof.h"
#include "unity.h"
#include "wire/wire.h"

#define LIST_NAME "ironbark_requests"
#define WAIT_MS 5000
#define USAGE "usage: ib_bridge --group <name> [--key-file <path>] [--port <n>] [--peer <host>[:<port>]]... [--no-discovery]"
#define NO_KEY_WARNING                                                                                                               \
    "ib_bridge: warning: no key: any machine that can reach this one and knows the name of the group can read and write the topics " \
    "(--key-file gives the group a secret key)"

static pid_t bridge = -1;
static int bridge_output = -1;
static unsigned bridge_port = 0;
static ib_node_t* node = NULL;
static char prefix[24];
static char key_path[64] = ""; /* the key file of the test; "": none */
static int test_number = 0;

/* ---- Helpers ---- */

static void quiet(sm_err_t code, const char* message, void* user_data) {
    (void)code;
    (void)message;
    (void)user_data;
}

/* Start the program with its output in a pipe, and its errors in another one; NULL: in the same. argv ends with NULL. */
static pid_t start_program_apart(char* const argv[], int* output, int* errors) {
    int ends[2];
    int error_ends[2] = {-1, -1};
    TEST_ASSERT_EQUAL(0, pipe(ends));
    if (errors) TEST_ASSERT_EQUAL(0, pipe(error_ends));

    pid_t child = fork();
    TEST_ASSERT_TRUE(child >= 0);
    if (child == 0) {
        dup2(ends[1], STDOUT_FILENO);
        dup2(errors ? error_ends[1] : ends[1], STDERR_FILENO);
        close(ends[0]);
        close(ends[1]);
        if (errors) {
            close(error_ends[0]);
            close(error_ends[1]);
        }
        execv(IB_BRIDGE_PROGRAM, argv);
        _exit(127);
    }

    close(ends[1]);
    *output = ends[0];
    if (errors) {
        close(error_ends[1]);
        *errors = error_ends[0];
    }
    return child;
}

/* The same with its output and its errors together, as in a terminal. */
static pid_t start_program(char* const argv[], int* output) { return start_program_apart(argv, output, NULL); }

/* Read one line of the output, without its end; false when none came in time or the output ended. */
static bool read_line(int output, char* line, size_t size) {
    size_t length = 0;

    while (length + 1 < size) {
        struct pollfd waited = {.fd = output, .events = POLLIN};
        if (poll(&waited, 1, WAIT_MS) <= 0) break;

        char byte = 0;
        if (read(output, &byte, 1) != 1) break;
        if (byte == '\n') {
            line[length] = '\0';
            return true;
        }
        line[length++] = byte;
    }

    line[length] = '\0';
    return false;
}

static void expect_line(int output, const char* expected, int line_number) {
    char line[256];

    UNITY_TEST_ASSERT(read_line(output, line, sizeof(line)), line_number, expected);
    UNITY_TEST_ASSERT_EQUAL_STRING(expected, line, line_number, NULL);
}
#define EXPECT_LINE(output, expected) expect_line((output), (expected), __LINE__)

/* Wait for a program to end; gives its exit code, or -1 when a signal ended it. */
static int exit_code(pid_t child) {
    int status = 0;

    TEST_ASSERT_EQUAL(child, waitpid(child, &status, 0));
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

/* Run the program to its end with these arguments; gives its exit code and the first line it printed. */
static int run(char* const argv[], char* first_line, size_t size) {
    int output = -1;
    pid_t child = start_program(argv, &output);

    read_line(output, first_line, size);

    /* The rest is read to its end, so that the program is never stopped by a full pipe. */
    char rest[256];
    while (read(output, rest, sizeof(rest)) > 0) {
    }
    close(output);
    return exit_code(child);
}

/* Write the key file, for its owner only. */
static void write_key_file(const void* bytes, size_t size) {
    if (key_path[0] == '\0') {
        snprintf(key_path, sizeof(key_path), "/tmp/ib_key_XXXXXX");
        int created = mkstemp(key_path);
        TEST_ASSERT_TRUE(created >= 0);
        close(created);
    }
    FILE* file = fopen(key_path, "wb");
    TEST_ASSERT_NOT_NULL(file);
    TEST_ASSERT_EQUAL_size_t(size, fwrite(bytes, 1, size, file));
    TEST_ASSERT_EQUAL(0, fclose(file));
}

/* On any free port: the default one may be used by a real bridge. Without discovery, as every bridge of this program:
 * a test announces nothing on the network of the machine. With the key file, if there is one. */
static void start_bridge(void) {
    bool has_key = key_path[0] != '\0';
    char* const argv[] = {"ib_bridge", "--group", "robot", "--port", "0", "--no-discovery", has_key ? "--key-file" : NULL, key_path, NULL};
    char line[256];

    bridge = start_program(argv, &bridge_output);
    EXPECT_LINE(bridge_output, "group: robot"); /* printed once the list is there */

    TEST_ASSERT_TRUE(read_line(bridge_output, line, sizeof(line)));
    TEST_ASSERT_EQUAL_MESSAGE(1, sscanf(line, "listening: %u", &bridge_port), line);
    TEST_ASSERT_TRUE(bridge_port > 0 && bridge_port < 65536);
    EXPECT_LINE(bridge_output, has_key ? "key: yes" : "key: no");
    if (!has_key) EXPECT_LINE(bridge_output, NO_KEY_WARNING);
}

static bool list_is_there(void) {
    sm_open_options_t options = SM_OPEN_OPTIONS_DEFAULT;
    sm_t* list = NULL;

    options.wait_timeout_ms = 0;
    if (sm_open_name(LIST_NAME, &options, &list) != SM_ERR_OK) return false;

    bool there = sm_ping(list) == SM_ERR_OK;
    sm_close(list);
    return there;
}

void setUp(void) {
    test_number++;
    snprintf(prefix, sizeof(prefix), "bg%ld_%d", (long)getpid() % 100000, test_number);
}

void tearDown(void) {
    ib_node_close(node);
    node = NULL;

    /* Stopped as a user stops it, so that it removes its list: a killed bridge leaves one that has no host. */
    if (bridge > 0) {
        kill(bridge, SIGTERM);
        waitpid(bridge, NULL, 0);
        bridge = -1;
    }
    if (bridge_output >= 0) close(bridge_output);
    bridge_output = -1;

    if (key_path[0] != '\0') unlink(key_path);
    key_path[0] = '\0';
}

/* ---- Tests ---- */

/* BRG-01: wrong arguments end the program with 2 and the usage; --help and --version with 0. Nothing is created. */
static void test_arguments(void) {
    char line[256];

    TEST_ASSERT_EQUAL(2, run((char* const[]){"ib_bridge", NULL}, line, sizeof(line)));
    TEST_ASSERT_EQUAL_STRING(USAGE, line);
    TEST_ASSERT_EQUAL(2, run((char* const[]){"ib_bridge", "--group", NULL}, line, sizeof(line)));
    TEST_ASSERT_EQUAL(2, run((char* const[]){"ib_bridge", "--group", "a", "--group", "b", NULL}, line, sizeof(line)));
    TEST_ASSERT_EQUAL(2, run((char* const[]){"ib_bridge", "--group", "robot", "more", NULL}, line, sizeof(line)));
    TEST_ASSERT_EQUAL(2, run((char* const[]){"ib_bridge", "--unknown", NULL}, line, sizeof(line)));

    TEST_ASSERT_EQUAL(2, run((char* const[]){"ib_bridge", "--group", "not a name", NULL}, line, sizeof(line)));
    TEST_ASSERT_EQUAL_STRING("ib_bridge: 'not a name' is not a valid name of a group", line);

    const char* const wrong_ports[] = {"", "x", "-1", "1x", "65536", "000001", "99999999999999999999"};
    for (size_t i = 0; i < sizeof(wrong_ports) / sizeof(wrong_ports[0]); i++) {
        TEST_ASSERT_EQUAL_MESSAGE(2, run((char* const[]){"ib_bridge", "--group", "robot", "--port", (char*)wrong_ports[i], NULL}, line, sizeof(line)), wrong_ports[i]);
    }
    TEST_ASSERT_EQUAL_STRING("ib_bridge: '99999999999999999999' is not a port", line);
    TEST_ASSERT_EQUAL(2, run((char* const[]){"ib_bridge", "--group", "robot", "--port", "0", "--port", "0", NULL}, line, sizeof(line)));
    TEST_ASSERT_EQUAL_STRING(USAGE, line);
    TEST_ASSERT_EQUAL(2, run((char* const[]){"ib_bridge", "--group", "robot", "--key-file", NULL}, line, sizeof(line)));
    TEST_ASSERT_EQUAL_STRING(USAGE, line);
    TEST_ASSERT_EQUAL(2, run((char* const[]){"ib_bridge", "--group", "robot", "--key-file", "a", "--key-file", "b", NULL}, line, sizeof(line)));
    TEST_ASSERT_EQUAL_STRING(USAGE, line);
    TEST_ASSERT_EQUAL(2, run((char* const[]){"ib_bridge", "--group", "robot", "--peer", NULL}, line, sizeof(line)));
    TEST_ASSERT_EQUAL_STRING(USAGE, line);
    TEST_ASSERT_EQUAL(2, run((char* const[]){"ib_bridge", "--group", "robot", "--peer", "a", "--peer", "b:0", NULL}, line, sizeof(line)));
    TEST_ASSERT_EQUAL_STRING("ib_bridge: 'b:0' has a wrong port", line);

    TEST_ASSERT_EQUAL(0, run((char* const[]){"ib_bridge", "--help", NULL}, line, sizeof(line)));
    TEST_ASSERT_EQUAL_STRING(USAGE, line);
    TEST_ASSERT_EQUAL(0, run((char* const[]){"ib_bridge", "--version", NULL}, line, sizeof(line)));
    TEST_ASSERT_EQUAL_STRING_LEN("ib_bridge 2.", line, 12);

    TEST_ASSERT_FALSE(list_is_there());
}

/* BRG-02: the program hosts the request list and prints each topic when it starts and when it stops being wanted. */
static void test_wanted_topics_are_printed(void) {
    char name[32];
    char expected[64];

    start_bridge();
    TEST_ASSERT_TRUE(list_is_there());

    snprintf(name, sizeof(name), "%sa", prefix);
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_create("guest", &node));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_guest(node, name));

    snprintf(expected, sizeof(expected), "wanted: %s", name);
    EXPECT_LINE(bridge_output, expected);

    ib_node_close(node);
    node = NULL;

    snprintf(expected, sizeof(expected), "no longer wanted: %s", name);
    EXPECT_LINE(bridge_output, expected);
}

/* BRG-03: SIGTERM and SIGINT stop the program with 0, and the list is not there any more. */
static void test_a_signal_stops_it(void) {
    const int signals[] = {SIGTERM, SIGINT};

    for (int i = 0; i < 2; i++) {
        start_bridge();

        kill(bridge, signals[i]);
        TEST_ASSERT_EQUAL(0, exit_code(bridge));
        bridge = -1;
        close(bridge_output);
        bridge_output = -1;

        TEST_ASSERT_FALSE(list_is_there());
    }
}

/* BRG-04: one bridge per machine: a second one ends with 1 and says why; the first goes on. */
static void test_a_second_bridge(void) {
    char line[256];

    start_bridge();

    TEST_ASSERT_EQUAL(1, run((char* const[]){"ib_bridge", "--group", "robot", "--no-discovery", NULL}, line, sizeof(line)));
    TEST_ASSERT_EQUAL_STRING("ib_bridge: A bridge is already running on this machine", line);

    TEST_ASSERT_TRUE(list_is_there());
    TEST_ASSERT_EQUAL(0, kill(bridge, 0));
}

/* BRG-05: with --port 0 the program prints the port it has; a connection to it is greeted, and greets; the program
 * prints that the peer is connected, its first round trip and no other, then that it is not connected any more. */
static void test_a_peer_connects(void) {
    uint8_t bytes[IB_BRIDGE_WIRE_HELLO_MAX];
    char line[256];
    ib_bridge_message_t message;
    size_t size = 0;
    size_t used = 0;

    start_bridge();

    struct sockaddr_in address = {.sin_family = AF_INET, .sin_port = htons((uint16_t)bridge_port)};
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int peer = socket(AF_INET, SOCK_STREAM, 0);
    TEST_ASSERT_TRUE(peer >= 0);
    TEST_ASSERT_EQUAL(0, connect(peer, (const struct sockaddr*)&address, sizeof(address)));

    while (used == 0) {
        struct pollfd waited = {.fd = peer, .events = POLLIN};
        TEST_ASSERT_EQUAL(1, poll(&waited, 1, WAIT_MS));
        ssize_t count = read(peer, bytes + size, sizeof(bytes) - size);
        TEST_ASSERT_TRUE(count > 0);
        size += (size_t)count;
        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_bridge_wire_decode(bytes, size, &message, &used));
    }
    TEST_ASSERT_EQUAL(IB_BRIDGE_HELLO, message.type);
    TEST_ASSERT_EQUAL_STRING("robot", message.name);

    size = ib_bridge_wire_hello(bytes, message.id ^ 1, NULL, "robot");
    TEST_ASSERT_EQUAL(size, write(peer, bytes, size));
    TEST_ASSERT_TRUE(read_line(bridge_output, line, sizeof(line)));
    TEST_ASSERT_EQUAL_STRING_LEN("peer connected: 127.0.0.1:", line, 26);

    /* Two pings answered: one line. */
    for (int i = 0; i < 2; i++) {
        size = 0;
        while (size < IB_BRIDGE_WIRE_NUMBER_SIZE) {
            struct pollfd waited = {.fd = peer, .events = POLLIN};
            TEST_ASSERT_EQUAL(1, poll(&waited, 1, WAIT_MS));
            ssize_t count = read(peer, bytes + size, IB_BRIDGE_WIRE_NUMBER_SIZE - size);
            TEST_ASSERT_TRUE(count > 0);
            size += (size_t)count;
        }
        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_bridge_wire_decode(bytes, size, &message, &used));
        TEST_ASSERT_EQUAL(IB_BRIDGE_PING, message.type);
        size = ib_bridge_wire_number(bytes, IB_BRIDGE_PONG, message.number);
        TEST_ASSERT_EQUAL(size, write(peer, bytes, size));
    }
    TEST_ASSERT_TRUE(read_line(bridge_output, line, sizeof(line)));
    TEST_ASSERT_EQUAL_STRING_LEN("round trip: 127.0.0.1:", line, 22);

    close(peer);
    TEST_ASSERT_TRUE(read_line(bridge_output, line, sizeof(line)));
    TEST_ASSERT_EQUAL_STRING_LEN("peer disconnected: 127.0.0.1:", line, 29);
}

/* BRG-06: --no-discovery is accepted, in any place, and no line tells of a discovery. What the program prints with it is
 * not tested: it would announce itself on the network of the machine. */
static void test_no_discovery(void) {
    char* const argv[] = {"ib_bridge", "--no-discovery", "--port", "0", "--group", "robot", NULL};
    char line[256];
    char rest[256];

    bridge = start_program(argv, &bridge_output);
    EXPECT_LINE(bridge_output, "group: robot");
    TEST_ASSERT_TRUE(read_line(bridge_output, line, sizeof(line)));
    TEST_ASSERT_EQUAL_STRING_LEN("listening: ", line, 11);
    EXPECT_LINE(bridge_output, "key: no");
    EXPECT_LINE(bridge_output, NO_KEY_WARNING);

    kill(bridge, SIGTERM);
    TEST_ASSERT_EQUAL(0, exit_code(bridge));
    bridge = -1;
    TEST_ASSERT_EQUAL_MESSAGE(0, read(bridge_output, rest, sizeof(rest)), "one line more");
}

/* Receive the next message of the bridge; its body, if any, is in bytes. */
static void receive_message(int peer, uint8_t* bytes, size_t room, ib_bridge_message_t* message) {
    size_t size = 0;
    size_t used = 0;

    while (used == 0) {
        struct pollfd waited = {.fd = peer, .events = POLLIN};
        TEST_ASSERT_TRUE(size < room);
        TEST_ASSERT_EQUAL(1, poll(&waited, 1, WAIT_MS));
        TEST_ASSERT_EQUAL(1, read(peer, bytes + size, 1)); /* one byte at a time: nothing of the message after it */
        size++;
        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_bridge_wire_decode(bytes, size, message, &used));
    }
}

/* BRG-07: --key-file: the key is the first line of the file, without its end; a peer that proves this key is connected,
 * one that has none is refused. The key is in no line. A file that others can read is told, and used. */
static void test_key_file(void) {
    const char key[] = "the key of the robot";
    uint8_t bytes[128];
    uint8_t challenge[IB_BRIDGE_WIRE_CHALLENGE_SIZE] = {1, 2, 3};
    char line[256];
    char expected[256];
    ib_bridge_message_t message;

    write_key_file("the key of the robot\r\nanother line\n", 35);
    start_bridge();

    for (int turn = 0; turn < 2; turn++) {
        struct sockaddr_in address = {.sin_family = AF_INET, .sin_port = htons((uint16_t)bridge_port)};
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        int peer = socket(AF_INET, SOCK_STREAM, 0);
        TEST_ASSERT_TRUE(peer >= 0);
        TEST_ASSERT_EQUAL(0, connect(peer, (const struct sockaddr*)&address, sizeof(address)));
        receive_message(peer, bytes, sizeof(bytes), &message);
        TEST_ASSERT_TRUE(message.has_key);

        const ib_bridge_message_t hello = message;
        size_t size = ib_bridge_wire_hello(bytes, hello.id ^ 1, turn == 0 ? NULL : challenge, "robot");
        TEST_ASSERT_EQUAL(size, write(peer, bytes, size));
        if (turn == 1) {
            const ib_bridge_side_t ourself = {.id = hello.id ^ 1, .challenge = challenge};
            const ib_bridge_side_t other = {.id = hello.id, .challenge = hello.challenge};
            uint8_t proof[IB_BRIDGE_DIGEST_SIZE];

            ib_bridge_proof((const uint8_t*)key, strlen(key), &ourself, &other, "robot", proof);
            size = ib_bridge_wire_proof(bytes, proof);
            TEST_ASSERT_EQUAL(size, write(peer, bytes, size));
        }

        TEST_ASSERT_TRUE(read_line(bridge_output, line, sizeof(line)));
        if (turn == 0) {
            TEST_ASSERT_EQUAL_STRING_LEN("peer refused: 127.0.0.1:", line, 24);
            TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "(it has no key, and this bridge has one)"), line);
        } else {
            TEST_ASSERT_EQUAL_STRING_LEN("peer connected: 127.0.0.1:", line, 26);
        }
        close(peer);
    }

    /* All that is left of the output. */
    kill(bridge, SIGTERM);
    TEST_ASSERT_EQUAL(0, exit_code(bridge));
    bridge = -1;
    while (read_line(bridge_output, line, sizeof(line))) TEST_ASSERT_NULL_MESSAGE(strstr(line, "the key of"), line);
    close(bridge_output);
    bridge_output = -1;

    TEST_ASSERT_EQUAL(0, chmod(key_path, 0640));
    bridge = start_program((char* const[]){"ib_bridge", "--group", "robot", "--port", "0", "--no-discovery", "--key-file", key_path, NULL}, &bridge_output);
    snprintf(expected, sizeof(expected), "ib_bridge: warning: other users have access to the key file '%s' (chmod 600 is enough for the bridge)", key_path);
    /* After the first lines of the bridge, so that these always come first. */
    EXPECT_LINE(bridge_output, "group: robot");
    TEST_ASSERT_TRUE(read_line(bridge_output, line, sizeof(line)));
    TEST_ASSERT_EQUAL_STRING_LEN("listening: ", line, 11);
    EXPECT_LINE(bridge_output, "key: yes");
    EXPECT_LINE(bridge_output, expected);
}

/* BRG-08: a key file that is missing, a folder, empty, with an empty first line, or with a first line of more than 256
 * bytes: exit code 1 and the reason, with the name of the file and nothing of what it holds. 256 bytes are accepted. */
static void test_wrong_key_files(void) {
    char line[512];
    char expected[256];
    char text[300];

    memset(text, 'k', sizeof(text));
    text[257] = '\n';
    const struct {
        const char* bytes;
        size_t size;
        const char* why;
    } wrong[] = {{"", 0, "its first line is empty"},
                 {"\nkey\n", 5, "its first line is empty"},
                 {"\r\n", 2, "its first line is empty"},
                 {text, 257, "its first line is too long for a key (256 bytes at most)"},
                 {text, 258, "its first line is too long for a key (256 bytes at most)"},
                 {text, 300, "its first line is too long for a key (256 bytes at most)"}};

    for (size_t i = 0; i < sizeof(wrong) / sizeof(wrong[0]); i++) {
        write_key_file(wrong[i].bytes, wrong[i].size);
        TEST_ASSERT_EQUAL(1, run((char* const[]){"ib_bridge", "--group", "robot", "--no-discovery", "--key-file", key_path, NULL}, line, sizeof(line)));
        snprintf(expected, sizeof(expected), "ib_bridge: the key file '%s': %s", key_path, wrong[i].why);
        TEST_ASSERT_EQUAL_STRING(expected, line);
    }

    TEST_ASSERT_EQUAL(1, run((char* const[]){"ib_bridge", "--group", "robot", "--no-discovery", "--key-file", "/tmp", NULL}, line, sizeof(line)));
    TEST_ASSERT_EQUAL_STRING_LEN("ib_bridge: the key file '/tmp': ", line, 32);
    TEST_ASSERT_EQUAL(1, run((char* const[]){"ib_bridge", "--group", "robot", "--no-discovery", "--key-file", "/nowhere/key", NULL}, line, sizeof(line)));
    snprintf(expected, sizeof(expected), "ib_bridge: the key file '/nowhere/key': %s", strerror(ENOENT));
    TEST_ASSERT_EQUAL_STRING(expected, line);
    TEST_ASSERT_FALSE(list_is_there());

    text[256] = '\r';
    write_key_file(text, 258);
    start_bridge();
}

/* BRG-09: without a key, one line on the errors says what the bridge is open to, and names the option; the output has its
 * three lines and no other. With a key, nothing on the errors. */
static void test_no_key_warning(void) {
    for (int turn = 0; turn < 2; turn++) {
        bool has_key = turn == 1;
        int errors = -1;
        char line[256];

        if (has_key) write_key_file("a key\n", 6);
        bridge = start_program_apart((char* const[]){"ib_bridge", "--group", "robot", "--port", "0", "--no-discovery", has_key ? "--key-file" : NULL, key_path, NULL}, &bridge_output, &errors);
        EXPECT_LINE(bridge_output, "group: robot");
        TEST_ASSERT_TRUE(read_line(bridge_output, line, sizeof(line)));
        TEST_ASSERT_EQUAL_STRING_LEN("listening: ", line, 11);
        EXPECT_LINE(bridge_output, has_key ? "key: yes" : "key: no");
        if (!has_key) EXPECT_LINE(errors, NO_KEY_WARNING);

        poll(NULL, 0, 300); /* some rounds: it is not said again */
        kill(bridge, SIGTERM);
        TEST_ASSERT_EQUAL(0, exit_code(bridge));
        bridge = -1;
        TEST_ASSERT_EQUAL_MESSAGE(0, read(errors, line, sizeof(line)), "one line more on the errors");
        TEST_ASSERT_EQUAL_MESSAGE(0, read(bridge_output, line, sizeof(line)), "one line more on the output");
        close(errors);
        close(bridge_output);
        bridge_output = -1;
    }
}

int main(void) {
    setenv("IB_BRIDGE_PATH", "", 1); /* before any node: no test starts a bridge with the settings of the user */
    setenv("SM_CLEANUP_PATH", "", 1);
    sm_set_warning_handler(quiet, NULL);

    UNITY_BEGIN();
    RUN_TEST(test_arguments);
    RUN_TEST(test_wanted_topics_are_printed);
    RUN_TEST(test_a_signal_stops_it);
    RUN_TEST(test_a_second_bridge);
    RUN_TEST(test_a_peer_connects);
    RUN_TEST(test_no_discovery);
    RUN_TEST(test_key_file);
    RUN_TEST(test_wrong_key_files);
    RUN_TEST(test_no_key_warning);
    return UNITY_END();
}
