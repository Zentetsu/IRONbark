"""PY-50 to PY-59 — a host that is absent, stops, is killed or comes back (spec 3)."""

import json
import signal
import subprocess
import sys
import time

import ironbark
import pytest

TICK = [{"name": "tick", "type": "int", "default": 4}]


def definition(name, fields=TICK):
    return {"version": 2, "name": name, "fields": fields}


def start(name, fields=TICK):
    node = ironbark.Node(name="host")
    node.host(name, definition(name, fields))
    return node


@pytest.fixture
def guest(name):
    with ironbark.Node(name="guest") as node:
        node.guest(name)
        yield node[name]


def calls_on(topic):
    """Every call that reads or writes, on a field of its own kind or not: an absent host is said first."""
    return {
        "read one": lambda: topic["tick"],
        "write one": lambda: topic.__setitem__("tick", 5),
        "keys": topic.keys,
        "read": topic.read,
        "read some": lambda: topic.read(["tick"]),
        "read no field": lambda: topic.read([]),
        "write": lambda: topic.write({"tick": 5}),
        "write no field": lambda: topic.write({}),
        "write_all": lambda: topic.write_all({"tick": 5}),
        "write_all no field": lambda: topic.write_all({}),
        "update": lambda: topic.update("ids", [1]),
        "borrow": lambda: topic.borrow("frame").__enter__(),
        "process": lambda: topic.process("frame", lambda array: pytest.fail("called")),
    }


def assert_absent(topic, name):
    assert topic.available is False
    assert topic.get("tick", default=9) == 9
    assert topic.get("tick") is None
    for what, call in calls_on(topic).items():
        begin = time.monotonic()
        with pytest.raises(ironbark.IBHostAbsentError, match=f"{name}.*host") as caught:
            call()
            pytest.fail(what)
        assert type(caught.value) is ironbark.IBHostAbsentError
        assert time.monotonic() - begin < 0.5, f"{what}: no call waits"


def test_py50_a_guest_before_its_host(guest, name):
    """Catches: a call that waits; an error of another class; `available` that raises; a late host not found."""
    assert_absent(guest, name)
    with start(name):
        assert guest["tick"] == 4


@pytest.mark.parametrize("first", ["available", "get", "read", "write", "keys"])
def test_py51_a_host_that_starts_again(guest, name, first):
    """Whatever the first call after the return is. Catches: an old shared memory read; an object to make again."""
    with start(name) as host:
        host[name]["tick"] = 5
        assert guest["tick"] == 5
    assert_absent(guest, name)
    for number in range(3):
        with start(name) as host:
            if first == "available":
                assert guest.available is True
            elif first == "get":
                assert guest.get("tick", default=9) == 4
            elif first == "read":
                assert guest.read() == {"tick": 4}
            elif first == "write":
                guest["tick"] = number
                assert host[name]["tick"] == number
            else:
                assert guest.keys() == ["tick"]
            guest["tick"] = 7
            assert host[name]["tick"] == 7


def test_py52_a_host_replaced_between_two_reads(guest, name):
    """Catches: one error between the old host and the new one, which the spec says the program does not see."""
    for number in range(5):
        with start(name) as host:
            host[name]["tick"] = number
            assert guest["tick"] == number


A, B = {"type": "int", "width": 16}, {"type": "int", "width": 32}
CHANGES = {
    "int to string": ({"type": "int", "default": 1}, 1, {"type": "string", "max_size": 16, "default": "a"}, "a", "b"),
    "signed to unsigned": ({"type": "int", "default": 1}, 1, {"type": "int", "signed": False, "default": 2}, 2, 2**32 - 1),
    "a longer list": ({"type": "list", "max_length": 2, "elements": A, "default": [1, 2]}, [1, 2], {"type": "list", "max_length": 4, "elements": A, "default": [1, 2, 3]}, [1, 2, 3], [1, 2, 3, 4]),
    "other elements": ({"type": "list", "max_length": 2, "elements": A, "default": [1, 2]}, [1, 2], {"type": "list", "max_length": 2, "elements": B, "default": [3]}, [3], [70000]),
    "list to tuple": ({"type": "list", "max_length": 2, "elements": A, "default": [1, 2]}, [1, 2], {"type": "tuple", "length": 2, "elements": A, "default": [1, 2]}, (1, 2), (3, 4)),
    "dict to list": ({"type": "dict", "max_size": 64, "default": {"a": 1}}, {"a": 1}, {"type": "list", "max_size": 64, "default": [1, "a"]}, [1, "a"], [None]),
}


@pytest.mark.parametrize("old, old_value, new, default, value", CHANGES.values(), ids=CHANGES)
@pytest.mark.parametrize("first", ["read", "write", "group", "write group"])
def test_py53_a_host_back_with_another_field(guest, name, old, old_value, new, default, value, first):
    """Catches: what the binding remembers of a field used for the new one (a type error, a list for a tuple)."""
    with start(name, [{"name": "f", **old}, *TICK]):
        assert guest["f"] == old_value
        guest["f"] = old_value
    with start(name, [{"name": "f", **new}]) as host:
        if first == "read":
            assert guest["f"] == default and isinstance(guest["f"], type(default))
        elif first == "write":
            guest["f"] = value
            assert host[name]["f"] == value
        elif first == "group":
            read = guest.read(["f"])["f"]
            assert read == default and isinstance(read, type(default))
        else:
            guest.write_all({"f": value})
            assert host[name]["f"] == value
        assert guest.keys() == ["f"]
        with pytest.raises(ironbark.IBUnknownFieldError, match="tick"):
            guest["tick"]


def test_py54_an_array_back_with_another_shape(guest, name):
    """The same for numpy. Catches: an array of the old shape over the new memory."""
    numpy = pytest.importorskip("numpy")
    for shape, dtype in (([2, 3], "uint8"), ([4], "float64"), ([2, 2], "float64"), ([8], "int32")):
        with start(name, [{"name": "f", "type": "numpy", "shape": shape, "dtype": dtype}]) as host:
            value = numpy.ones(shape, dtype)
            guest["f"] = value
            assert numpy.array_equal(host[name]["f"], value)
            with guest.borrow("f") as view:
                assert view.shape == tuple(shape) and view.dtype == value.dtype and view.sum() == value.sum()
            assert guest.process("f", lambda array: array.shape) == tuple(shape)


def test_py55_a_host_replaced_during_a_borrow(guest, name):
    """Catches: the memory of the view taken away with its host; a guest that never finds the new one (spec 6 §7)."""
    numpy = pytest.importorskip("numpy")
    fields = [*TICK, {"name": "frame", "type": "numpy", "shape": [1000], "dtype": "float64"}]
    host = start(name, fields)
    host[name]["frame"] = numpy.arange(1000.0)
    with guest.borrow("frame") as view:
        host.close()
        with start(name, fields) as new:
            new[name]["tick"] = 8
            assert view[999] == 999.0
            assert guest.available is False
    with start(name, fields) as new:
        new[name]["tick"] = 8
        assert guest["tick"] == 8


HOST = """
import json, sys, time, ironbark
node = ironbark.Node(name="host")
node.host(sys.argv[1], json.loads(sys.argv[2]))
node[sys.argv[1]]["tick"] = 5
print("ready", flush=True)
time.sleep(60)
"""


@pytest.fixture
def other_process(name):
    """A host in another process."""
    process = subprocess.Popen([sys.executable, "-c", HOST, name, json.dumps(definition(name))], stdout=subprocess.PIPE, text=True)
    try:
        assert process.stdout.readline() == "ready\n"
        yield process
    finally:
        process.kill()
        process.wait()
        process.stdout.close()


def kill(process):
    process.send_signal(signal.SIGKILL)
    process.wait()


def until_absent(topic):
    """SharedMemory looks whether a producer is alive once every 100 ms at most."""
    limit = time.monotonic() + 5
    while topic.available:
        assert time.monotonic() < limit, "a killed host is still said to be there"
        time.sleep(0.01)


def test_py56_a_host_in_another_process(guest, name, other_process):
    """Catches: values that stay in one process; a topic that two programs host."""
    assert guest["tick"] == 5
    guest["tick"] = 6
    with pytest.raises(ironbark.IBAlreadyHostedError, match=name):
        start(name)
    assert guest["tick"] == 6


def test_py57_a_killed_host(guest, name, other_process):
    """Catches: a killed host never noticed; its last values given for ever."""
    assert guest["tick"] == 5
    kill(other_process)
    until_absent(guest)
    assert_absent(guest, name)


def test_py58_a_new_host_after_a_killed_one(guest, name, other_process):
    """Catches: a name that a killed host keeps; a guest that stays on the memory of the dead one."""
    assert guest["tick"] == 5
    kill(other_process)
    with start(name) as host:
        host[name]["tick"] = 7
        until = time.monotonic() + 5
        while guest.get("tick") != 7 and time.monotonic() < until:
            time.sleep(0.01)
        assert guest["tick"] == 7


def assert_no_number(topic):
    for seconds in (topic.age, topic.delay):
        assert type(seconds) is float and seconds == 0.0


def test_py59_age_and_delay_without_a_bridge(guest, name):
    """Catches: an exception for an absent host; a number that is no float, or not 0; a property that can be set."""
    assert_no_number(guest)
    with start(name) as host:
        assert_no_number(host[name])
        assert_no_number(guest)
        assert guest["tick"] == 4
        assert_no_number(guest)
    assert_no_number(guest)
    for wrong in ("ironbark_status", "ironbark_requests"):
        with pytest.raises(ironbark.IBInvalidNameError, match=wrong), ironbark.Node(name="other") as node:
            node.guest(wrong)
    with pytest.raises(AttributeError):
        guest.age = 1.0
