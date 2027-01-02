"""PY-70 to PY-77 — the installed package (spec 7 §4, D-27, D-29)."""

import importlib.metadata
import os
import subprocess
import sys

import ironbark

CLEANUP = os.path.join(os.path.dirname(os.path.abspath(ironbark.__file__)), "bin", "sm_cleanup")
SHOW = "import os, ironbark; print(repr(os.environ.get('SM_CLEANUP_PATH')))"


def python(code, *arguments, **environment):
    """Runs code in a new Python. SM_CLEANUP_PATH is only what `environment` says."""
    env = {name: value for name, value in os.environ.items() if name != "SM_CLEANUP_PATH"}
    done = subprocess.run([sys.executable, "-c", code, *arguments], env={**env, **environment}, capture_output=True, text=True, timeout=60)
    assert done.returncode == 0, done.stderr
    return done


def test_py70_names_and_version():
    """Catches: a public name that is missing or says another module; numpy needed by a program without arrays."""
    assert ironbark.__version__ == importlib.metadata.version("IRONbark")
    for name in ironbark.__all__:
        assert getattr(ironbark, name) is not None
    assert ironbark.Node.__module__ == ironbark.Topic.__module__ == "ironbark"
    for name in ("host", "guest", "close", "__getitem__", "__enter__", "__exit__"):
        assert callable(getattr(ironbark.Node, name))
    for name in ("read", "write", "write_all", "update", "borrow", "process", "keys", "get"):
        assert callable(getattr(ironbark.Topic, name))
    assert python("import ironbark, sys; print('numpy' in sys.modules)", SM_CLEANUP_PATH="").stdout == "False\n"


def test_py71_the_cleanup_utility_is_installed():
    """Catches: an install that forgets the program; a program that cannot run. A wrong option: it cleans nothing."""
    assert os.access(CLEANUP, os.X_OK)
    done = subprocess.run([CLEANUP, "--not-an-option"], capture_output=True, text=True, timeout=30)
    assert done.returncode == 2 and "usage:" in done.stderr


def test_py72_sharedmemory_is_told_where_it_is():
    """Catches: the user's own choice overwritten, the empty value above all. No topic is made here."""
    assert python(SHOW).stdout.strip() == repr(CLEANUP)
    assert python(SHOW, SM_CLEANUP_PATH="").stdout.strip() == "''"
    assert python(SHOW, SM_CLEANUP_PATH="/somewhere/else").stdout.strip() == "'/somewhere/else'"
    assert os.environ["SM_CLEANUP_PATH"] == "", "these tests start no cleanup utility (conftest.py)"


BRIDGE = os.path.join(os.path.dirname(CLEANUP), "ib_bridge")
SHOW_BRIDGE = "import os, ironbark; print(repr(os.environ.get('IB_BRIDGE_PATH')))"


def test_py76_the_bridge_is_installed():
    """Catches: an install that forgets the program; a program that cannot run, or that says another version."""
    assert os.access(BRIDGE, os.X_OK)
    done = subprocess.run([BRIDGE, "--version"], capture_output=True, text=True, timeout=30)
    assert (done.returncode, done.stdout, done.stderr) == (0, f"ib_bridge {ironbark.__version__}\n", "")


def test_py77_ironbark_is_told_where_the_bridge_is():
    """Catches: the user's own choice overwritten, the empty value above all. No node is made here."""
    environment = {name: value for name, value in os.environ.items() if name != "IB_BRIDGE_PATH"}
    done = subprocess.run([sys.executable, "-c", SHOW_BRIDGE], env=environment, capture_output=True, text=True, timeout=60)
    assert done.stdout.strip() == repr(BRIDGE), done.stderr
    assert python(SHOW_BRIDGE).stdout.strip() == "''"
    assert python(SHOW_BRIDGE, IB_BRIDGE_PATH="/somewhere/else").stdout.strip() == "'/somewhere/else'"
    assert os.environ["IB_BRIDGE_PATH"] == "", "these tests start no bridge (conftest.py)"


LOSE = """
import sys, ironbark
name = sys.argv[1]
guest, host = ironbark.Node(name="guest"), ironbark.Node(name="host")
host.host(name, {"version": 2, "name": name, "fields": [{"name": "tick", "type": "int", "default": 4}]})
guest.guest(name)
guest[name]["tick"]
host.close()
print(guest[name].get("tick", default="absent"))
"""


def test_py73_the_warning_of_sharedmemory_is_left(name):
    """Catches: a binding that silences SharedMemory or takes its warnings (D-29)."""
    done = python(LOSE, name, SM_CLEANUP_PATH="")
    assert done.stdout == "absent\n"
    assert "sharedmemory" in done.stderr.lower()
    assert "Traceback" not in done.stderr


def test_py75_silence_warnings(name):
    """Catches: a silence that does not reach this package's own copy of SharedMemory, or that hides the error too."""
    done = python("import ironbark; ironbark.silence_warnings()" + LOSE, name, SM_CLEANUP_PATH="")
    assert done.stdout == "absent\n"
    assert done.stderr == ""

    done = python("import ironbark; ironbark.silence_warnings(); ironbark.silence_warnings(False)" + LOSE, name, SM_CLEANUP_PATH="")
    assert "sharedmemory" in done.stderr.lower(), "let through again"
    assert ironbark.silence_warnings.__module__ == "ironbark"


def test_py74_only_our_functions():
    """Catches: a call that exists in Python and not in C: the binding wraps the functions of ironbark.h, all of them."""
    from ironbark._core import lib

    functions = [name for name in dir(lib) if name.startswith("ib_") and name != "ib_python_process"]
    assert len(functions) == 43
