"""Shared by every Python test. Topic names are unique per test and per process, and removed afterwards."""

import fcntl
import itertools
import os
import sys

import pytest

# A host must not start the cleanup utility from a test: a real one would act on every shared memory of the machine.
# Before `ironbark` is imported, and inherited by the processes that the tests start.
os.environ["SM_CLEANUP_PATH"] = ""
# Nor the bridge: it would read the settings of the user and talk on the network.
os.environ["IB_BRIDGE_PATH"] = ""

_numbers = itertools.count()

MACOS = sys.platform == "darwin"

# Linux: a shared memory and its lock file are files of /dev/shm. macOS: a shared memory has no path, its lock file is
# in /tmp, and its name is a line of the user's registry (SharedMemory, spec 1 §9).
LOCK_DIRECTORY = "/tmp" if MACOS else "/dev/shm"
REGISTRY = f"/tmp/smc_registry_{os.geteuid()}"


def _forget_line(name):
    """Removes the lines of a name from the registry of macOS, locked and changed in place as SharedMemory does."""
    try:
        fd = os.open(REGISTRY, os.O_RDWR)
    except FileNotFoundError:
        return
    try:
        fcntl.flock(fd, fcntl.LOCK_EX)
        lines = os.pread(fd, os.fstat(fd).st_size, 0).splitlines(keepends=True)
        kept = b"".join(line for line in lines if line.rstrip(b"\n") != name.encode())
        os.pwrite(fd, kept, 0)
        os.ftruncate(fd, len(kept))
    finally:
        os.close(fd)


def _remove(name):
    """Removes what a host that was killed, or a test that failed, left behind. Only names made by these tests."""
    paths = [f"{LOCK_DIRECTORY}/smclock_{name}"]
    if MACOS:
        import _posixshmem  # what multiprocessing.shared_memory uses: shm_unlink itself

        try:
            _posixshmem.shm_unlink(f"/smc_{name}")
        except FileNotFoundError:
            pass
        _forget_line(name)
    else:
        paths.append(f"/dev/shm/smc_{name}")
    for path in paths:
        try:
            os.unlink(path)
        except FileNotFoundError:
            pass


@pytest.fixture
def new_name():
    """new_name() gives a name of topic that nothing else uses."""
    names = []

    def make():
        name = f"py{os.getpid()}x{next(_numbers)}"
        names.append(name)
        return name

    yield make
    for name in names:
        _remove(name)


@pytest.fixture
def name(new_name):
    """One name of topic."""
    return new_name()


@pytest.fixture
def pair(name):
    """pair(fields) gives the same topic twice: from the node that hosts it, and from a node that is its guest."""
    import ironbark

    nodes = []

    def make(fields):
        host, guest = ironbark.Node(name="host"), ironbark.Node(name="guest")
        nodes.extend((guest, host))
        host.host(name, {"version": 2, "name": name, "fields": fields})
        guest.guest(name)
        return host[name], guest[name]

    yield make
    for node in nodes:
        node.close()
