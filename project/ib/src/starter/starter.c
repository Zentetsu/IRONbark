/*
 * starter.c — starts the bridge of the machine with a node, when the machine has a file that says its group.
 *
 * Spec: docs/spec/4 - Remote Protocol.md, §2.
 */
#include "starter/starter.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#ifdef __APPLE__
#include <libproc.h>
#endif

#include "error/error.h"
#include "machine/machine.h"
#include "request/request.h"

/* ---- Helpers: the warning ---- */

static void warn(const char* format, ...) __attribute__((format(printf, 1, 2)));

/* Once per process: a program that makes many nodes is not to fill its errors with one line. */
static void warn(const char* format, ...) {
    static atomic_flag is_told = ATOMIC_FLAG_INIT;
    char text[2 * IB_ERROR_MESSAGE_SIZE + IB_MACHINE_PATH_SIZE];
    va_list args;

    if (atomic_flag_test_and_set(&is_told)) return;

    va_start(args, format);
    vsnprintf(text, sizeof(text), format, args);
    va_end(args);
    fprintf(stderr, "ironbark: warning: %s\n", text);
}

/* Say what a bridge without a key is open to. The bridge says it too, but in its log, where nobody looks: the node that
 * starts it says it where its user is (docs/DECISIONS.md D-45). Once per process, and apart from the other warning: the two are
 * about different things. */
static void warn_no_key(const char* path) {
    static atomic_flag is_told = ATOMIC_FLAG_INIT;

    if (atomic_flag_test_and_set(&is_told)) return;

    fprintf(stderr,
            "ironbark: warning: the bridge of this machine is started without a key: any machine that can reach this one and knows the name of the group can read and write the "
            "topics (\"key_file\" in '%s' gives the group a secret key)\n",
            path);
}

/* ---- Helpers: the launch ---- */

/*
 * What closes the descriptors of the node in the child. The limit of open files does not say where they end: it can be
 * so large that closing up to it would take minutes, or lower than a descriptor opened before it was lowered. So the
 * system is asked, without taking memory: between fork and exec only calls that are safe in a signal handler are made.
 */
#ifdef __APPLE__

typedef struct {
    struct proc_fdinfo* files;
    int room;
} descriptors_t;

/* Before fork: the room for the list of the open files. */
static void descriptors_prepare(descriptors_t* descriptors) {
    int listed = proc_pidinfo(getpid(), PROC_PIDLISTFDS, 0, NULL, 0);

    descriptors->room = listed > 0 ? listed + 64 * (int)PROC_PIDLISTFD_SIZE : 0;
    descriptors->files = descriptors->room > 0 ? malloc((size_t)descriptors->room) : NULL;
}

static void descriptors_free(descriptors_t* descriptors) { free(descriptors->files); }

/* A number above every open descriptor. */
static long descriptors_end(const descriptors_t* descriptors) {
    int got = descriptors->files ? proc_pidinfo(getpid(), PROC_PIDLISTFDS, 0, descriptors->files, descriptors->room) : 0;
    if (got <= 0 || got >= descriptors->room) return getdtablesize();

    long end = 0;
    for (int i = 0; i < got / (int)PROC_PIDLISTFD_SIZE; i++) {
        if (descriptors->files[i].proc_fd >= end) end = (long)descriptors->files[i].proc_fd + 1;
    }
    return end;
}

#else

typedef struct {
    char status[1024]; /* FDSize is one of the first lines */
} descriptors_t;

static void descriptors_prepare(descriptors_t* descriptors) { descriptors->status[0] = '\0'; }

static void descriptors_free(descriptors_t* descriptors) { (void)descriptors; }

/* A number above every open descriptor. */
static long descriptors_end(descriptors_t* descriptors) {
    int file = open("/proc/self/status", O_RDONLY | O_CLOEXEC);

    if (file >= 0) {
        ssize_t got = read(file, descriptors->status, sizeof(descriptors->status) - 1);
        close(file);
        descriptors->status[got > 0 ? got : 0] = '\0';

        const char* line = strstr(descriptors->status, "\nFDSize:");
        long size = line ? strtol(line + strlen("\nFDSize:"), NULL, 10) : 0;
        if (size > 0) return size;
    }
    return sysconf(_SC_OPEN_MAX);
}

#endif

/* In the child: tell the node why the program did not start. */
static void report_failure(int report, int error) {
    if (write(report, &error, sizeof(error)) < 0) _exit(126);
    _exit(127);
}

/* In the child of the child: become the program. */
static void become(const char* program, char* const argv[], int report, descriptors_t* descriptors) {
    sigset_t none;

    /* Its output is its own business (--log). */
    int null = open("/dev/null", O_RDWR);
    if (null >= 0) {
        dup2(null, STDIN_FILENO);
        dup2(null, STDOUT_FILENO);
        dup2(null, STDERR_FILENO);
    }

    long end = descriptors_end(descriptors);
    for (int i = STDERR_FILENO + 1; i < end; i++) {
        if (i != report) close(i);
    }

    /* A program gets the blocked signals of the one that starts it: a bridge started by a thread that blocks SIGTERM could
     * not be stopped. */
    sigemptyset(&none);
    sigprocmask(SIG_SETMASK, &none, NULL);

    execvp(program, argv);
    report_failure(report, errno);
}

/*
 * Start a program that lives on its own, as SharedMemory starts sm_cleanup: in a session of its own, so that no signal of
 * the terminal of the node reaches it, and the child of nobody, so that it survives the node and nobody waits for its end.
 * It gets no open file of the node.
 * @return 0 once the program runs; otherwise the errno that says why it does not.
 */
static int launch(const char* program, char* const argv[]) {
    int report[2];
    descriptors_t descriptors;

    if (pipe(report) != 0) return errno;

    /* Another thread of the node may start a program at this moment: it must not get the pipe either. */
    fcntl(report[0], F_SETFD, FD_CLOEXEC);
    fcntl(report[1], F_SETFD, FD_CLOEXEC);
    descriptors_prepare(&descriptors);

    pid_t child = fork();
    if (child == 0) {
        setsid();
        pid_t grandchild = fork();
        if (grandchild < 0) report_failure(report[1], errno);
        if (grandchild > 0) _exit(0);
        become(program, argv, report[1], &descriptors);
    }

    int error = child < 0 ? errno : 0;
    descriptors_free(&descriptors);
    close(report[1]);

    if (child > 0) {
        while (waitpid(child, NULL, 0) < 0 && errno == EINTR) {
        }

        /* The pipe closes when the program starts: nothing came. Otherwise the reason comes. */
        ssize_t got = 0;
        do {
            got = read(report[0], &error, sizeof(error));
        } while (got < 0 && errno == EINTR);
        if (got < 0) error = errno;
    }
    close(report[0]);
    return error;
}

/* ---- Helpers: what is started ---- */

/* Tell whether the file of the machine can be used, as far as a node can see; otherwise it is told. `has_key` says
 * whether it gives the group a key. */
static bool check_machine(const char* path, bool* has_key) {
    ib_machine_t* machine = NULL;

    if (ib_machine_read(path, &machine) != IB_OK) {
        warn("no bridge is started, the topics stay on this machine: %s", ib_last_error_message());
        return false;
    }

    /* The bridge would say it too, but in its log. */
    bool is_good = !machine->key_file || access(machine->key_file, R_OK) == 0;
    if (!is_good) warn("no bridge is started, the topics stay on this machine: The file '%s': its key file '%s' can't be read: %s", path, machine->key_file, strerror(errno));
    *has_key = machine->key_file != NULL;

    ib_machine_free(machine);
    return is_good;
}

/* ---- Internal API ---- */

void ib_starter_start(bool is_seen) {
    const char* program = getenv(IB_STARTER_VARIABLE);
    char path[IB_MACHINE_PATH_SIZE];

    if (program && !program[0]) return;
    if (!ib_machine_path(IB_MACHINE_FILE, path)) return;
    if (access(path, F_OK) != 0 && (errno == ENOENT || errno == ENOTDIR)) return; /* this machine is in no group */

    if (!is_seen) warn("the bridge can't see this node, and may stop while it runs: %s", ib_last_error_message());

    if (ib_request_list_is_there()) return;
    bool has_key = false;
    if (!check_machine(path, &has_key)) return;

    /* No setting on the command line: the program reads the file itself. */
    char name[] = IB_STARTER_PROGRAM;
    char automatic[] = "--auto";
    char log[] = "--log";
    char* const argv[] = {name, automatic, log, NULL};

    int error = launch(program ? program : IB_STARTER_PROGRAM, argv);
    if (error == 0) {
        if (!has_key) warn_no_key(path);
        return;
    }

    if (program) {
        warn("no bridge is started, the topics stay on this machine: The program '%s', given by %s, can't be started: %s", program, IB_STARTER_VARIABLE, strerror(error));
    } else {
        const char* folders = getenv("PATH");
        warn("no bridge is started, the topics stay on this machine: The program '%s' can't be started: %s. %s gives its path; empty, it says to start none. Looked for in the folders of PATH: %s",
             IB_STARTER_PROGRAM, strerror(error), IB_STARTER_VARIABLE, folders ? folders : "not set");
    }
}
