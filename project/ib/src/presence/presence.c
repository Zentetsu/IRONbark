/*
 * presence.c — how the bridge of a machine knows that a node is left on it: a file that each node locks.
 *
 * Spec: docs/spec/4 - Remote Protocol.md, §2.
 */
#include "presence/presence.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "error/error.h"

/** Where the file is: where SharedMemory has its lock files. */
#ifdef __linux__
#define FOLDER "/dev/shm"
#else
#define FOLDER "/tmp"
#endif

/** The tries of a node to get its lock, a millisecond apart: a bridge holds the exclusive one for some microseconds. */
#define LOCK_ATTEMPTS 1000

/* ---- Helpers ---- */

static void file_path(char path[PATH_MAX]) {
    const char* given = getenv(IB_PRESENCE_VARIABLE);

    if (given && given[0])
        snprintf(path, PATH_MAX, "%s", given);
    else
        snprintf(path, PATH_MAX, "%s/ironbark-nodes-%ld", FOLDER, (long)geteuid());
}

/* Open the file, made if it is not there; -1 and errno when it can't be. Everyone can write in its folder: a link, or the
 * file of another user, is not the one. */
static int open_file(const char* path) {
    struct stat status;

    int file = open(path, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (file < 0) return -1;

    if (fstat(file, &status) != 0 || !S_ISREG(status.st_mode) || status.st_uid != geteuid()) {
        close(file);
        errno = EPERM;
        return -1;
    }
    return file;
}

/* ---- Internal API ---- */

ib_err_t ib_presence_begin(int* lock) {
    char path[PATH_MAX];

    *lock = -1;
    file_path(path);

    int file = open_file(path);
    if (file < 0) return ib_error_refuse(IB_ERR_INVALID_FILE, "The file '%s' can't be opened: %s", path, strerror(errno));

    /* Without waiting in the system: a bridge that is stopped (a debugger) while it holds the lock must not stop a node. */
    int result = flock(file, LOCK_SH | LOCK_NB);
    for (int i = 1; i < LOCK_ATTEMPTS && result != 0 && (errno == EWOULDBLOCK || errno == EINTR); i++) {
        nanosleep(&(struct timespec){.tv_nsec = 1000000}, NULL);
        result = flock(file, LOCK_SH | LOCK_NB);
    }
    if (result != 0) {
        int error = errno;
        close(file);
        return ib_error_refuse(IB_ERR_INVALID_FILE, "The file '%s' can't be locked: %s", path, strerror(error));
    }

    *lock = file;
    return IB_OK;
}

void ib_presence_end(int lock) {
    /* Closed, and not unlocked: a process made by fork may have this node too, and keeps the lock until it ends. */
    if (lock >= 0) close(lock);
}

bool ib_presence_is_empty(void) {
    char path[PATH_MAX];

    /* Opened at each look: a file that was removed and made again is another one. */
    file_path(path);
    int file = open_file(path);
    if (file < 0) return false;

    bool is_empty = flock(file, LOCK_EX | LOCK_NB) == 0;
#ifndef __linux__
    /* The system removes the files of /tmp that nobody uses for some days; a node that holds its lock uses nothing. */
    futimens(file, NULL);
#endif
    close(file);
    return is_empty;
}
