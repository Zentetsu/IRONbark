"""What the package sets up once, when it is imported, and the warnings of SharedMemory.

set_cleanup_path() tells SharedMemory where the packaged cleanup utility is;
set_bridge_path() tells IRONBark where the packaged bridge is;
silence_warnings() stops the warnings of SharedMemory at the source.
"""

import os

from ironbark._core import lib

#: The programs installed inside this package.
_PROGRAMS = os.path.join(os.path.dirname(os.path.abspath(__file__)), "bin")

#: The cleanup utility of SharedMemory, that the first host of a machine starts.
CLEANUP_PATH = os.path.join(_PROGRAMS, "sm_cleanup")

#: The environment variable in which SharedMemory looks for the utility.
CLEANUP_VARIABLE = "SM_CLEANUP_PATH"

#: The bridge, that the first node of a machine with a ~/.ironbark/bridge.json starts.
BRIDGE_PATH = os.path.join(_PROGRAMS, "ib_bridge")

#: The environment variable in which IRONBark looks for the bridge.
BRIDGE_VARIABLE = "IB_BRIDGE_PATH"


def _set_path(variable: str, path: str) -> None:
    """Point to a program of this package, unless the user has already set the variable."""
    if variable not in os.environ and os.access(path, os.X_OK):
        os.environ[variable] = path


def set_cleanup_path() -> None:
    """Point SharedMemory to the cleanup utility of this package.

    A value that the user has already set is kept; an empty one means: start no utility.
    """
    _set_path(CLEANUP_VARIABLE, CLEANUP_PATH)


def set_bridge_path() -> None:
    """Point IRONBark to the bridge of this package.

    A value that the user has already set is kept; an empty one means: never start a bridge.
    """
    _set_path(BRIDGE_VARIABLE, BRIDGE_PATH)


def silence_warnings(silent: bool = True) -> None:
    """Silence the warnings of SharedMemory for the whole process, or let them through again.

    `ironbark.silence_warnings()` at the start of a program: the line that SharedMemory prints on
    the error output when a guest loses its host is no longer printed. Errors are not concerned:
    they are still raised.

    This package has its own copy of SharedMemory: `sharedmemory.silence_warnings()` acts on the
    copy of the `sharedmemory` package, not on this one.

    Args:
        silent: True to silence them; False to let them through again. A warning that fell while
            silent is not printed afterwards.
    """
    lib.sm_silence_warnings(bool(silent))
