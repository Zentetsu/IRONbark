"""PY-01 to PY-16 — the class Node (spec 7 §1, spec 2, spec 3)."""

import gc
import json
import os
import subprocess
import sys
import tempfile

import ironbark
import pytest

TICK = [{"name": "tick", "type": "int", "default": 4}]


def definition(name, fields=TICK):
    return {"version": 2, "name": name, "fields": fields}


def write(path, content):
    path.write_text(json.dumps(content))
    return path


@pytest.fixture
def temporary(tmp_path, monkeypatch):
    """A folder of temporary files of our own, for the binding (tempfile) and for the C library (TMPDIR)."""
    folder = tmp_path / "temporary"
    folder.mkdir()
    monkeypatch.setenv("TMPDIR", str(folder))
    monkeypatch.setattr(tempfile, "tempdir", None)
    return folder


def test_py01_node_from_a_file(tmp_path, new_name, temporary):
    """Catches: a topic of the file that is not created or opened; a temporary file left by an inline definition."""
    inline, by_path, absent = new_name(), new_name(), new_name()
    write(tmp_path / "topic.json", definition(by_path))
    file = write(tmp_path / "node.json", {"version": 2, "name": "robot", "host": {inline: {"fields": TICK}, by_path: "topic.json"}, "guest": [absent]})
    with ironbark.Node(str(file)) as node:
        assert node[inline]["tick"] == 4
        assert node[by_path]["tick"] == 4
        assert node[absent].available is False
        assert os.listdir(temporary) == []


def test_py02_the_path_of_the_file(tmp_path, name):
    """Catches: a path refused because it is a pathlib.Path or bytes; the keyword `file`."""
    file = write(tmp_path / "né.json", {"version": 2, "name": "robot", "host": {name: {"fields": TICK}}})
    for path in (file, str(file), os.fsencode(file)):
        with ironbark.Node(path) as node:
            assert node[name]["tick"] == 4
    with ironbark.Node(file=file) as node:
        assert node[name].available is True


def test_py03_node_by_name():
    """Catches: a node that needs a file; an invalid name accepted."""
    with ironbark.Node(name="robot") as node:
        with pytest.raises(ironbark.IBUnknownTopicError):
            node["camera"]


@pytest.mark.parametrize("arguments", [((), {}), (("a.json",), {"name": "robot"}), ((), {"name": 5}), ((5.5,), {})], ids=["none", "both", "name=5", "file=5.5"])
def test_py04_wrong_arguments_of_node(arguments):
    """Catches: both a file and a name, or neither, accepted (spec 7 §1)."""
    with pytest.raises(TypeError):
        ironbark.Node(*arguments[0], **arguments[1])


def test_py05_host_by_path(tmp_path, name):
    with ironbark.Node(name="robot") as node:
        assert node.host(name, write(tmp_path / "topic.json", definition(name))) is None
        assert node[name].available is True
        assert node[name]["tick"] == 4


def test_py06_host_by_dict(name, temporary):
    """Catches: a temporary file left, after a success and after a refusal; the dict changed."""
    given = definition(name)
    with ironbark.Node(name="robot") as node:
        node.host(name, given)
        assert given == definition(name)
        assert node[name]["tick"] == 4
        assert os.listdir(temporary) == []
        with pytest.raises(ironbark.IBSharedMemoryError):
            node.host("other", definition("other", [{"name": "tick", "type": "no_such_type"}]))
        assert os.listdir(temporary) == []


def test_py07_a_refused_host_leaves_the_node(name):
    """Catches: a name taken by an addition that failed."""
    with ironbark.Node(name="robot") as node:
        with pytest.raises(ironbark.IBNameMismatchError):
            node.host(name, definition("another"))
        with pytest.raises(ironbark.IBUnknownTopicError):
            node[name]
        node.host(name, definition(name))
        assert node[name]["tick"] == 4


def test_py08_a_dict_is_a_complete_definition(name):
    """`name` and `version` may be left out in a node file only (spec 2 §2). Catches: a binding that adds them."""
    with ironbark.Node(name="robot") as node:
        with pytest.raises(ironbark.IBInvalidFileError):
            node.host(name, {"version": 2, "fields": TICK})
        with pytest.raises(ironbark.IBSharedMemoryError):
            node.host(name, {"name": name, "fields": TICK})


def test_py09_guest(name):
    """Catches: a guest refused because its host is not there; what one writes not seen by the other."""
    with ironbark.Node(name="host") as host, ironbark.Node(name="guest") as guest:
        assert guest.guest(name) is None
        assert guest[name].available is False
        host.host(name, definition(name))
        host[name]["tick"] = 5
        assert guest[name]["tick"] == 5
        guest[name]["tick"] = 6
        assert host[name]["tick"] == 6


def test_py10_the_topic_of_a_node(new_name):
    """Catches: one topic given for another, above all after more were added."""
    names = [new_name() for _ in range(12)]
    with ironbark.Node(name="robot") as node:
        node.host(names[0], definition(names[0]))
        first = node[names[0]]
        for number, other in enumerate(names[1:], 1):
            node.host(other, definition(other))
            node[other]["tick"] = number
        assert isinstance(first, ironbark.Topic)
        assert node[names[0]] is first
        assert first["tick"] == 4
        assert [node[other]["tick"] for other in names[1:]] == list(range(1, 12))
        with pytest.raises(TypeError):
            node[0]


def test_py11_with_closes(name):
    """Catches: a topic still hosted after the block, also when the block raised."""
    with ironbark.Node(name="guest") as guest:
        guest.guest(name)
        with pytest.raises(ZeroDivisionError):
            with ironbark.Node(name="host") as host:
                host.host(name, definition(name))
                assert guest[name].available is True
                1 / 0
        assert guest[name].available is False


def test_py12_after_close(name):
    """Catches: a freed node or topic given to the C library (a crash); `available` that raises."""
    node = ironbark.Node(name="robot")
    node.host(name, definition(name))
    topic = node[name]
    node.close()
    node.close()
    assert topic.available is False
    assert topic.age == topic.delay == 0.0
    assert topic.get("tick", default=9) == 9
    calls = [
        lambda: topic["tick"],
        lambda: topic.__setitem__("tick", 1),
        topic.keys,
        topic.read,
        lambda: topic.read([]),
        lambda: topic.write({"tick": 1}),
        lambda: topic.write({}),
        lambda: topic.write_all({"tick": 1}),
        lambda: topic.update("tick", 1),
        lambda: topic.borrow("tick").__enter__(),
        lambda: topic.process("tick", print),
    ]
    for call in calls:
        with pytest.raises(ironbark.IBHostAbsentError, match=name):
            call()
    for call in (lambda: node[name], lambda: node.guest(name), lambda: node.host(name, definition(name))):
        with pytest.raises(ValueError, match="closed"):
            call()


def test_py13_a_forgotten_node(name):
    """Catches: a topic that stays hosted when nothing uses its node; a topic that is used and whose node is freed."""
    with ironbark.Node(name="guest") as guest:
        guest.guest(name)
        host = ironbark.Node(name="host")
        host.host(name, definition(name))
        topic = host[name]
        del host
        gc.collect()
        assert topic["tick"] == 4, "the topic keeps its node"
        assert guest[name].available is True
        del topic
        gc.collect()
        assert guest[name].available is False


FORK = """
import gc, os, sys, ironbark
name = sys.argv[1]
host, guest = ironbark.Node(name="host"), ironbark.Node(name="guest")
host.host(name, {"version": 2, "name": name, "fields": [{"name": "tick", "type": "int"}]})
guest.guest(name)
for way in ("exit", "forget"):
    child = os.fork()
    if child == 0:
        if way == "forget":
            del host
            gc.collect()
        sys.exit(0)  # a normal exit: Python's exit functions run in the child too
    os.waitpid(child, 0)
    host[name]["tick"] = len(way)
    print(guest[name]["tick"], flush=True)
"""


def test_py14_a_forked_child(name):
    """Catches: a child that exits, or forgets its copy of the node, and ends the topics of its parent."""
    done = subprocess.run([sys.executable, "-W", "ignore", "-c", FORK, name], capture_output=True, text=True, timeout=60)
    assert done.stdout.split() == ["4", "6"], done.stderr


AT_EXIT = """
import atexit, sys

def last():  # registered first: it runs after the package closed the forgotten node
    print(topic.available, topic.get("tick", default="absent"))
    node.close()

atexit.register(last)
import ironbark
node = ironbark.Node(name="robot")
node.host(sys.argv[1], {"version": 2, "name": sys.argv[1], "fields": [{"name": "tick", "type": "int"}]})
topic = node[sys.argv[1]]
print(topic.available)
"""


def test_py15_the_end_of_the_program(name):
    """Catches: a topic left behind by a program that did not close its node; a freed node used in an exit handler."""
    done = subprocess.run([sys.executable, "-c", AT_EXIT, name], capture_output=True, text=True, timeout=60)
    assert (done.returncode, done.stdout.splitlines()) == (0, ["True", "False absent"]), done.stderr
    with ironbark.Node(name="robot") as node:
        node.host(name, definition(name))


def test_py16_all_or_nothing(tmp_path, new_name):
    """Catches: a topic that stays hosted when the node of a file could not be made."""
    good, taken = new_name(), new_name()
    file = write(tmp_path / "node.json", {"version": 2, "name": "robot", "host": {good: {"fields": TICK}, taken: {"fields": TICK}}})
    with ironbark.Node(name="other") as other:
        other.host(taken, definition(taken))
        with pytest.raises(ironbark.IBAlreadyHostedError):
            ironbark.Node(file)
        other.guest(good)
        assert other[good].available is False
