/*
 * ib_bridge — the bridge of a machine: shares the topics of its nodes with the bridges of the other machines of its
 * group (docs/spec/4 - Remote Protocol.md).
 *
 * Its work is done by the bridge library, in project/bridge/src/link; here are its arguments, and what it prints: one
 * line per event. The other bridges are found on the local network, or given by hand (--peer).
 *
 * With --auto, the way a node starts it, its settings are those of the file of the machine, ~/.ironbark/bridge.json, and
 * it also stops by itself, some time after the last node ended.
 *
 * Exit code: 0 when stopped by a signal (SIGINT, SIGTERM) or, with --auto, by itself; 1 for a failure; 2 for wrong
 * arguments.
 */
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include "digest/digest.h"
#include "file/file.h"
#include "ironbark/ironbark.h"
#include "link/link.h"
#include "machine/machine.h"
#include "net/net.h"
#include "presence/presence.h"
#include "proof/proof.h"
#include "status/status.h"

/** The longest wait of a round, in milliseconds: how late a signal may be seen. */
#define STEP_MS 100
/** The bytes read of a key file: the longest key and the end of its line, "\r\n" at most. */
#define KEY_FILE_MAX (IB_BRIDGE_KEY_MAX + 2)
/** How often a bridge that stops by itself looks for a node, in milliseconds. */
#define NODES_PERIOD_MS 100
/** The file of the lines with --log, in the folder of IRONBark. */
#define LOG_FILE "bridge.log"

/** What the lines of the program say of it. */
typedef struct {
    const char* group;
    const char* machine_path; /* the file of the machine; NULL: started by hand, with options */
    bool has_key;
} settings_t;

static volatile sig_atomic_t stopped = 0;

/* A key file that other users can read, if the one of this bridge is: told once the bridge has started, after its first
 * lines, so that the log of a bridge that a node started always begins with its process number. */
static const char* open_key_path = NULL;

static void stop(int signal) {
    (void)signal;
    stopped = 1;
}

static int usage(FILE* out, int code) {
    fprintf(out,
            "usage: ib_bridge --group <name> [--key-file <path>] [--port <n>] [--peer <host>[:<port>]]... [--no-discovery]\n"
            "       ib_bridge --auto [--log]\n"
            "  --group <name>          the group of this machine: the bridge talks to the bridges of the same group only\n"
            "  --key-file <path>       the file of the secret key of the group, its first line, 1 to %d bytes: the bridge talks to\n"
            "                          the bridges that have the same key only, and the messages are signed. The topics are not\n"
            "                          encrypted. Without a key, any machine that can reach this one and knows the name of the\n"
            "                          group can read and write the topics\n"
            "  --port <n>              the TCP port it listens on; %d without this option, any free one with 0\n"
            "  --peer <host>[:<port>]  another bridge to connect to, by its IPv4 address or its name; port %d without one.\n"
            "                          Given once per bridge. One of two bridges is enough to give the other\n"
            "  --no-discovery          neither announce this bridge on the local network nor connect to the bridges of its\n"
            "                          group that are heard there (UDP port %d): only --peer is used\n"
            "  --auto                  take the settings from ~/%s/%s, in place of the options above, and stop some\n"
            "                          time after the last node of this machine ended: how a node starts the bridge\n"
            "  --log                   write the lines in ~/%s/%s, emptied first\n"
            "  --help                  print this text\n"
            "  --version               print the version\n",
            IB_BRIDGE_KEY_MAX, IB_BRIDGE_DEFAULT_PORT, IB_BRIDGE_DEFAULT_PORT, IB_BRIDGE_DISCOVERY_PORT, IB_MACHINE_FOLDER, IB_MACHINE_FILE, IB_MACHINE_FOLDER, LOG_FILE);
    return code;
}

/* Read a port: digits only, 0 to 65535. */
static bool read_port(const char* text, uint16_t* port) {
    size_t digits = strspn(text, "0123456789");
    if (digits == 0 || digits > 5 || text[digits] != '\0') return false;

    unsigned long value = strtoul(text, NULL, 10);
    if (value > UINT16_MAX) return false;

    *port = (uint16_t)value;
    return true;
}

/* Say why there is no key; never what was read. */
static bool refuse_key_file(const char* path, const char* why) {
    fprintf(stderr, "ib_bridge: the key file '%s': %s\n", path, why);
    return false;
}

/* Read the key of the group: the first line of a file, without its end. By system calls: the buffer of a FILE would keep
 * a copy. false when there is none; it is told. */
static bool read_key(const char* path, uint8_t key[KEY_FILE_MAX], size_t* key_size) {
    size_t size = 0;
    ssize_t count = 1;
    const uint8_t* end = NULL;
    struct stat status;

    int file = open(path, O_RDONLY | O_CLOEXEC);
    if (file < 0) return refuse_key_file(path, strerror(errno));

    while (count != 0 && !end && size < KEY_FILE_MAX) {
        count = read(file, key + size, KEY_FILE_MAX - size);
        if (count < 0 && errno == EINTR) continue;
        if (count < 0) {
            int error = errno;
            close(file);
            return refuse_key_file(path, strerror(error));
        }
        size += (size_t)count;
        end = memchr(key, '\n', size);
    }
    bool is_open_to_others = fstat(file, &status) == 0 && S_ISREG(status.st_mode) && (status.st_mode & 077) != 0;
    close(file);

    bool is_whole = end || count == 0;
    if (end) size = (size_t)(end - key);
    if (size > 0 && key[size - 1] == '\r') size--;
    if (!is_whole || size > IB_BRIDGE_KEY_MAX) return refuse_key_file(path, "its first line is too long for a key (256 bytes at most)");
    if (size == 0) return refuse_key_file(path, "its first line is empty");

    if (is_open_to_others) open_key_path = path;
    *key_size = size;
    return true;
}

/* Say what a bridge without a key is open to. Once, and not on the output, where the lines of the events are. */
static void warn_no_key(const settings_t* settings) {
    fprintf(stderr, "ib_bridge: warning: no key: any machine that can reach this one and knows the name of the group can read and write the topics ");
    if (settings->machine_path)
        fprintf(stderr, "(\"key_file\" in '%s' gives the group a secret key)\n", settings->machine_path);
    else
        fprintf(stderr, "(--key-file gives the group a secret key)\n");
}

/* Print an event on a line. user_data is the settings. */
static void print_event(const ib_bridge_event_t* event, void* user_data) {
    const settings_t* settings = user_data;

    switch (event->kind) {
        case IB_BRIDGE_EVENT_LISTENING:
            /* The bridge has started: these are the first lines. Nobody saw the start of one that a node started: its
             * process number says what to stop. */
            if (settings->machine_path) printf("process: %ld\n", (long)getpid());
            printf("group: %s\n", settings->group);
            printf("listening: %u\n", (unsigned)event->port);
            printf("key: %s\n", settings->has_key ? "yes" : "no");
            break;
        case IB_BRIDGE_EVENT_PEER_CONNECTED:
            printf("peer connected: %s\n", event->peer);
            break;
        case IB_BRIDGE_EVENT_PEER_DISCONNECTED:
            printf("peer disconnected: %s (%s)\n", event->peer, event->why);
            break;
        case IB_BRIDGE_EVENT_PEER_REFUSED:
            printf("peer refused: %s (%s)\n", event->peer, event->why);
            break;
        case IB_BRIDGE_EVENT_WANTED:
            printf("wanted: %s\n", event->topic);
            break;
        case IB_BRIDGE_EVENT_NO_LONGER_WANTED:
            printf("no longer wanted: %s\n", event->topic);
            break;
        case IB_BRIDGE_EVENT_COPY_STARTED:
            printf("copy started: %s from %s\n", event->topic, event->peer);
            break;
        case IB_BRIDGE_EVENT_COPY_STOPPED:
            printf("copy stopped: %s from %s\n", event->topic, event->peer);
            break;
        case IB_BRIDGE_EVENT_EXPORT_STARTED:
            printf("export started: %s to %s\n", event->topic, event->peer);
            break;
        case IB_BRIDGE_EVENT_EXPORT_STOPPED:
            printf("export stopped: %s to %s\n", event->topic, event->peer);
            break;
        case IB_BRIDGE_EVENT_CONFLICT:
            printf("conflict: %s, also hosted by %s\n", event->topic, event->peer);
            break;
        case IB_BRIDGE_EVENT_ROUND_TRIP:
            printf("round trip: %s %.3f ms\n", event->peer, (double)event->round_trip / 1e6);
            break;
        case IB_BRIDGE_EVENT_TOPIC_REFUSED:
            printf("topic refused: %s, %s (%s)\n", event->topic, event->peer, event->why);
            break;
        case IB_BRIDGE_EVENT_DISCOVERY:
            printf("discovery: %u\n", (unsigned)event->port);
            break;
        case IB_BRIDGE_EVENT_DISCOVERY_FAILED:
            printf("discovery failed: %u (%s)\n", (unsigned)event->port, event->why);
            break;
        case IB_BRIDGE_EVENT_FOUND:
            printf("found: %s\n", event->peer);
            break;
    }
    fflush(stdout);
}

/* ---- The bridge, from its start to its end ---- */

static int64_t now_ms(void) { return ib_status_now() / 1000000; }

/*
 * Run a bridge until a signal comes, or until no node is left.
 * @param options Its options. The key is wiped as soon as the bridge has its own copy.
 * @param stop_after_ms How long it goes on without a node; -1: for ever.
 * @param is_left true when it stopped because no node is left.
 * @return The exit code of the program.
 */
static int run(ib_bridge_options_t* options, settings_t* settings, uint8_t key[KEY_FILE_MAX], int64_t stop_after_ms, bool* is_left) {
    ib_bridge_t* bridge = NULL;

    options->group = settings->group;
    options->on_event = print_event;
    options->user_data = settings;

    /* SharedMemory warns that a shared memory with a dict is not read in a fixed time: true of the request
     * list and of the status, and of no use to the user of the bridge. Its other warnings are let through. */
    sm_silence_warnings(true);
    ib_err_t err = ib_bridge_start(options, &bridge);
    sm_silence_warnings(false);
    ib_bridge_wipe(key, KEY_FILE_MAX); /* the bridge has its own copy */

    /* Before the first round: no peer is connected yet. */
    if (err == IB_OK && !settings->has_key) warn_no_key(settings);
    if (err == IB_OK && open_key_path) fprintf(stderr, "ib_bridge: warning: other users have access to the key file '%s' (chmod 600 is enough for the bridge)\n", open_key_path);

    int64_t node_seen_at = now_ms(); /* the start counts as a node: the one that started it has a whole delay to be seen */
    int64_t next_look = node_seen_at;
    while (err == IB_OK && !stopped && !*is_left) {
        err = ib_bridge_step(bridge, STEP_MS);

        int64_t now = now_ms();
        if (stop_after_ms < 0 || now < next_look) continue;

        next_look = now + NODES_PERIOD_MS;
        if (ib_presence_is_empty())
            *is_left = now - node_seen_at >= stop_after_ms;
        else
            node_seen_at = now;
    }

    if (err != IB_OK) fprintf(stderr, "ib_bridge: %s\n", ib_last_error_message());
    if (err == IB_OK && *is_left) {
        printf("no node left: the bridge stops\n");
        fflush(stdout);
    }
    ib_bridge_stop(bridge);
    return err == IB_OK ? 0 : 1;
}

/* ---- With the file of the machine (--auto) ---- */

/*
 * Write the lines of the program in the log file, in place of its outputs. The file is emptied by the one that gets its
 * lock, held until log_close: of two bridges started at the same moment, the second leaves the lines of the first alone.
 * @return false when another bridge has the file. A file that can't be written is done without: a system whose disk is
 *         read only has its bridge too.
 */
static bool log_open(void) {
    char path[IB_MACHINE_PATH_SIZE];

    int file = ib_machine_path(LOG_FILE, path) ? open(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600) : -1;
    if (file < 0) return true;

    if (flock(file, LOCK_EX | LOCK_NB) != 0 && errno == EWOULDBLOCK) {
        fprintf(stderr, "ib_bridge: A bridge is already running on this machine: it has the file '%s'\n", path);
        close(file);
        return false;
    }
    if (ftruncate(file, 0) != 0) fprintf(stderr, "ib_bridge: warning: the file '%s' can't be emptied: %s\n", path, strerror(errno));

    /* The two share what was opened, and so its lock. */
    dup2(file, STDOUT_FILENO);
    dup2(file, STDERR_FILENO);
    close(file);
    return true;
}

/* Give the log file to the bridge that may follow. */
static void log_close(void) { flock(STDOUT_FILENO, LOCK_UN); }

/* Run a bridge with what the file of the machine says now. */
static int run_machine(bool* is_left) {
    char path[IB_MACHINE_PATH_SIZE];
    uint8_t key[KEY_FILE_MAX] = {0};
    ib_machine_t* machine = NULL;
    int result = 1;

    if (!ib_machine_path(IB_MACHINE_FILE, path)) {
        fprintf(stderr, "ib_bridge: HOME is not set, or is too long: there is no file ~/%s/%s\n", IB_MACHINE_FOLDER, IB_MACHINE_FILE);
        return 1;
    }
    if (ib_machine_read(path, &machine) != IB_OK) {
        fprintf(stderr, "ib_bridge: %s\n", ib_last_error_message());
        return 1;
    }

    ib_bridge_options_t options = {
        .port = machine->port,
        .peers = (const char* const*)machine->peers,
        .peer_count = machine->peer_count,
        .discovery = machine->discovery,
        .discovery_port = IB_BRIDGE_DISCOVERY_PORT,
    };
    settings_t settings = {.group = machine->group, .machine_path = path, .has_key = machine->key_file != NULL};

    /* A key that can't be read: no bridge at all, and never one without a key. */
    if (!machine->key_file || read_key(machine->key_file, key, &options.key_size)) {
        if (machine->key_file) options.key = key;
        result = run(&options, &settings, key, machine->stop_after_ms, is_left);
    }
    ib_bridge_wipe(key, sizeof(key)); /* also when the file was refused */
    ib_machine_free(machine);
    return result;
}

static int run_auto(bool has_log) {
    for (;;) {
        bool is_left = false;

        if (has_log && !log_open()) return 1;
        int result = run_machine(&is_left);
        if (has_log) log_close();

        /* A node that came at the last moment saw this bridge, and started none. It had its lock before it looked for the
         * bridge, and the bridge is gone by now: the node is seen here, or it starts a bridge itself. Both may happen: the
         * log file, or the request list, then keeps one of the two bridges. */
        if (!is_left || stopped || ib_presence_is_empty()) return result;
    }
}

/* ---- The program ---- */

int main(int argc, char** argv) {
    const char* group = NULL;
    const char* port_text = NULL;
    const char* key_path = NULL;
    uint8_t key[KEY_FILE_MAX] = {0};
    ib_bridge_options_t options = {.port = IB_BRIDGE_DEFAULT_PORT, .discovery = true, .discovery_port = IB_BRIDGE_DISCOVERY_PORT};
    ib_bridge_address_t address;
    bool is_auto = false;
    bool has_log = false;
    bool is_left = false;
    int result = 0;

    /* There are fewer peers than arguments. */
    const char** peers = calloc((size_t)argc + 1, sizeof(*peers));
    if (!peers) {
        fprintf(stderr, "ib_bridge: not enough memory\n");
        return 1;
    }

    for (int i = 1; i < argc; i++) {
        bool has_value = i + 1 < argc;

        if (strcmp(argv[i], "--help") == 0) {
            result = usage(stdout, 0);
            goto end;
        }
        if (strcmp(argv[i], "--version") == 0) {
            printf("ib_bridge %s\n", IB_BRIDGE_VERSION);
            goto end;
        }
        if (strcmp(argv[i], "--group") == 0 && has_value && !group) {
            group = argv[++i];
        } else if (strcmp(argv[i], "--key-file") == 0 && has_value && !key_path) {
            key_path = argv[++i];
        } else if (strcmp(argv[i], "--port") == 0 && has_value && !port_text) {
            port_text = argv[++i];
        } else if (strcmp(argv[i], "--peer") == 0 && has_value) {
            peers[options.peer_count++] = argv[++i];
        } else if (strcmp(argv[i], "--no-discovery") == 0) {
            options.discovery = false;
        } else if (strcmp(argv[i], "--auto") == 0) {
            is_auto = true;
        } else if (strcmp(argv[i], "--log") == 0) {
            has_log = true;
        } else {
            result = usage(stderr, 2);
            goto end;
        }
    }

    /* The settings are on the command line or in the file, never in both: nobody has to know which one wins. */
    bool has_options = group || key_path || port_text || options.peer_count > 0 || !options.discovery;
    if (is_auto ? has_options : !group || has_log) {
        result = usage(stderr, 2);
        goto end;
    }

    struct sigaction action = {0};
    action.sa_handler = stop;
    sigaction(SIGINT, &action, NULL);
    sigaction(SIGTERM, &action, NULL);

    if (is_auto) {
        result = run_auto(has_log);
        goto end;
    }

    result = 2;
    if (!ib_file_name_is_valid(group)) {
        fprintf(stderr, "ib_bridge: '%s' is not a valid name of a group\n", group);
        goto end;
    }
    if (port_text && !read_port(port_text, &options.port)) {
        fprintf(stderr, "ib_bridge: '%s' is not a port\n", port_text);
        goto end;
    }
    for (size_t i = 0; i < options.peer_count; i++) {
        if (ib_bridge_net_parse(peers[i], IB_BRIDGE_DEFAULT_PORT, &address) != IB_OK) {
            fprintf(stderr, "ib_bridge: %s\n", ib_last_error_message());
            goto end;
        }
    }
    if (key_path) {
        if (!read_key(key_path, key, &options.key_size)) {
            result = 1;
            goto end;
        }
        options.key = key;
    }
    options.peers = peers;

    settings_t settings = {.group = group, .has_key = key_path != NULL};
    result = run(&options, &settings, key, -1, &is_left);

end:
    ib_bridge_wipe(key, sizeof(key)); /* also when the file was refused */
    free(peers);
    return result;
}
