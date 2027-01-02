"""PY-20 to PY-34 — the fields of a topic (spec 7 §2): every type, between a host node and a guest node."""

import copy
import pickle
import warnings

import ironbark
import pytest

ELEMENTS = {"type": "int", "width": 16}
# One field of every kind that needs no numpy: the field, its default, other values that it holds.
KINDS = {
    "int": ({"name": "f", "type": "int", "width": 64, "default": -3}, -3, [0, 2**63 - 1, -(2**63)]),
    "uint": ({"name": "f", "type": "int", "signed": False, "width": 64, "default": 3}, 3, [0, 2**64 - 1]),
    "bool": ({"name": "f", "type": "bool", "default": True}, True, [False, True]),
    "float": ({"name": "f", "type": "float", "default": 1.5}, 1.5, [0.0, -2.25, 1e300]),
    "string": ({"name": "f", "type": "string", "max_size": 400, "default": "idle"}, "idle", ["", "é€😀", "x" * 396]),
    "list": ({"name": "f", "type": "list", "max_length": 4, "elements": ELEMENTS, "default": [1, 2]}, [1, 2], [[], [1, -2, 3, 4]]),
    "tuple": ({"name": "f", "type": "tuple", "length": 2, "elements": {"type": "float"}, "default": [0.5, 1.5]}, (0.5, 1.5), [(2.0, -1.0)]),
    "dict": ({"name": "f", "type": "dict", "max_size": 4096, "default": {"gain": 1}}, {"gain": 1}, [{}, {"a": None, "b": [1, (2.5, "x")], "c": {"d": True}}, {"long": "y" * 2000}]),
    "mixed list": ({"name": "f", "type": "list", "max_size": 4096, "default": [1, "a"]}, [1, "a"], [[], [None, 1.5, {"k": (1, 2)}], ["z" * 1000, 1]]),
    "mixed tuple": ({"name": "f", "type": "tuple", "max_size": 4096, "default": [1, "a"]}, (1, "a"), [(), (None, [1], "b"), ("z" * 1000, 1)]),
}
kinds = pytest.mark.parametrize("field, default, values", KINDS.values(), ids=KINDS)


@kinds
def test_py20_one_field(pair, field, default, values):
    """Catches: a type read or written by the wrong function; a direction that does not work; a tuple given as a list."""
    host, guest = pair([field])
    for topic in (host, guest):
        assert topic["f"] == default and isinstance(topic["f"], type(default))
    for value in values:
        for writer, reader in ((host, guest), (guest, host)):
            writer["f"] = default
            writer["f"] = value
            assert reader["f"] == value and isinstance(reader["f"], type(value))


@kinds
def test_py21_several_fields(pair, field, default, values):
    """The same through read, write and write_all. Catches: a kind that the groups handle otherwise."""
    host, guest = pair([field, {"name": "tick", "type": "int", "default": 0}])
    assert guest.read() == {"f": default, "tick": 0}
    for number, value in enumerate(values, 1):
        host.write({"f": value, "tick": number})
        assert guest.read() == {"f": value, "tick": number}
        assert isinstance(guest.read(["f"])["f"], type(value))
        guest.write_all({"tick": -number, "f": default})
        assert host.read() == {"f": default, "tick": -number}


@kinds
def test_py22_none(pair, field, default, values):
    """A field never written, without a default. Catches: 0, "" or [] given for none (spec 7 §2)."""
    host, guest = pair([{key: value for key, value in field.items() if key != "default"}])
    for topic in (host, guest):
        assert topic["f"] is None
        assert topic.read() == {"f": None}
        assert topic.get("f", default=5) is None, "the default is for an absent host only"
        with pytest.raises(ValueError):
            topic["f"] = None
        with pytest.raises(ValueError):
            topic.write({"f": None})
    guest["f"] = values[-1]
    assert host["f"] == values[-1]


FIELDS = [
    {"name": "tick", "type": "int", "width": 8, "default": 1},
    {"name": "state", "type": "string", "max_size": 32, "default": "idle"},
    {"name": "ids", "type": "list", "max_length": 4, "elements": ELEMENTS, "default": [1, 2, 3]},
    {"name": "pose", "type": "dict", "max_size": 512, "default": {"x": 1, "y": 2}},
    {"name": "log", "type": "list", "max_size": 512, "default": ["a", 1]},
]
ALL = {"tick": 1, "state": "idle", "ids": [1, 2, 3], "pose": {"x": 1, "y": 2}, "log": ["a", 1]}


def test_py23_keys(pair):
    """Catches: another order than the definition; the fields known by the host only."""
    for topic in pair(FIELDS):
        assert topic.keys() == ["tick", "state", "ids", "pose", "log"]


def test_py24_read(pair):
    """Catches: a field read that was not asked; values that are not plain."""
    _, guest = pair(FIELDS)
    assert guest.read() == ALL
    assert guest.read(["state", "tick"]) == {"state": "idle", "tick": 1}
    assert guest.read(name for name in ("ids",)) == {"ids": [1, 2, 3]}
    assert guest.read([]) == {}
    assert type(guest.read()["pose"]) is dict and type(guest.read()["ids"]) is list
    with pytest.raises(TypeError):
        guest.read("tick")
    with pytest.raises(TypeError):
        guest.read([1])
    with pytest.raises(ironbark.IBUnknownFieldError, match="nothing"):
        guest.read(["tick", "nothing"])


def test_py25_write(pair):
    """Catches: a part of the fields written when one is refused (spec 7 §2: together)."""
    host, guest = pair(FIELDS)
    guest.write({"tick": 2, "state": "moving"})
    assert host.read(["tick", "state", "ids"]) == {"tick": 2, "state": "moving", "ids": [1, 2, 3]}
    guest.write({})
    for refused, error, words in (
        ({"tick": 3, "nothing": 1}, ironbark.IBUnknownFieldError, "nothing"),
        ({"tick": 3, "state": 5}, ironbark.IBSharedMemoryError, "state.*SM_ERR_TYPE_MISMATCH"),
        ({"tick": 3, "state": "x" * 40}, ironbark.IBSharedMemoryError, "state.*SM_ERR_SIZE_OVERFLOW"),
        ({"tick": 3, "ids": [1] * 5}, ironbark.IBSharedMemoryError, "ids.*SM_ERR_SIZE_OVERFLOW"),
    ):
        with pytest.raises(error, match=words):
            guest.write(refused)
        assert host["tick"] == 2
    with pytest.raises(TypeError):
        guest.write([("tick", 3)])
    with pytest.raises(TypeError):
        guest.write({1: 3})


def test_py26_write_all(pair):
    """Catches: a missing field accepted."""
    host, guest = pair(FIELDS)
    new = {"tick": 5, "state": "on", "ids": [], "pose": {}, "log": []}
    guest.write_all(new)
    assert host.read() == new
    for missing in ({**new, "tick": 6}, {}):
        missing.pop("log", None)
        with pytest.raises(ironbark.IBSharedMemoryError, match="SM_ERR_PARTIAL_WRITE"):
            guest.write_all(missing)
    assert host["tick"] == 5


def test_py27_update(pair):
    """Catches: the rest of the field changed; `first` ignored."""
    host, guest = pair([*FIELDS, {"name": "pair", "type": "tuple", "length": 2, "elements": {"type": "int"}, "default": [1, 2]}])
    guest.update("ids", [8, 9], first=1)
    assert host["ids"] == [1, 8, 9]
    guest.update("ids", (7,))
    assert host["ids"] == [7, 8, 9]
    guest.update("pair", [5], first=1)
    assert host["pair"] == (1, 5)
    host.update("pose", {"y": 3, "z": [1]})
    assert guest["pose"] == {"x": 1, "y": 3, "z": [1]}
    with pytest.raises(ironbark.IBSharedMemoryError, match="SM_ERR_SIZE_OVERFLOW"):
        guest.update("ids", [1, 2], first=2)
    with pytest.raises(ironbark.IBSharedMemoryError, match="tick.*SM_ERR_TYPE_MISMATCH"):
        guest.update("tick", 1)
    with pytest.raises(ironbark.IBSharedMemoryError, match="pose.*SM_ERR_TYPE_MISMATCH"):
        guest.update("pose", [1])
    with pytest.raises(ValueError):
        guest.update("ids", [1], first=-1)
    with pytest.raises(TypeError):
        guest.update("ids", [1], first=1.5)
    assert guest["ids"] == [7, 8, 9]


def test_py28_a_dict_or_a_list_writes_through(pair):
    """topic["pose"]["x"] = 5, as in SharedMemory. Catches: a change made to a copy without a word."""
    host, guest = pair(FIELDS)
    guest["pose"]["x"] = 5
    guest["pose"].update(z=6)
    guest["ids"][-1] = 7
    guest["ids"][0:2] = [8, 9]
    guest["log"][0] = "b"
    assert host.read(["pose", "ids", "log"]) == {"pose": {"x": 5, "y": 2, "z": 6}, "ids": [8, 9, 7], "log": ["b", 1]}
    with pytest.warns(ironbark.IBCopyWarning, match="ids"):
        guest["ids"].append(1)
    with pytest.warns(ironbark.IBCopyWarning, match="pose"):
        del guest["pose"]["x"]
    assert host["ids"] == [8, 9, 7] and host["pose"]["x"] == 5
    with warnings.catch_warnings():
        warnings.simplefilter("error")
        for value in (guest["pose"], guest["ids"]):
            assert type(copy.deepcopy(value)) in (dict, list)
            assert type(pickle.loads(pickle.dumps(value))) in (dict, list)
    host["pose"] = guest["pose"]
    host["ids"] = guest["ids"]


def test_py29_get(pair):
    """Catches: a default given for another error than an absent host (spec 3 §1)."""
    for topic in pair(FIELDS):
        assert topic.get("tick") == 1
        assert topic.get("tick", 7) == 1
        assert topic.get("tick", default=7) == 1
        with pytest.raises(ironbark.IBUnknownFieldError):
            topic.get("nothing", default=7)
        with pytest.raises(TypeError):
            topic.get(5, default=7)
        topic.get("pose")["x"] = 1


WRONG = [("tick", "abc"), ("tick", 1.5), ("tick", 128), ("tick", 2**70), ("state", 5), ("state", "\ud800"), ("state", b"x"), ("ids", 5), ("ids", ["a"]), ("ids", [2**20]), ("pose", [1]), ("pose", {1, 2}), ("pose", {"x": object()}), ("log", {"a": 1}), ("log", [2**70])]


@pytest.mark.parametrize("field, value", WRONG, ids=[f"{field}={value!a}"[:24] for field, value in WRONG])
def test_py30_a_wrong_value(pair, field, value):
    """Catches: an OverflowError or an AttributeError that reaches the program; a value written in part."""
    host, guest = pair(FIELDS)
    for topic in (host, guest):
        with pytest.raises(ironbark.IBSharedMemoryError, match=f"{field}.*SM_ERR_") as caught:
            topic[field] = value
        assert caught.value.sm_code in (0x205, 0x303)
    assert guest.read() == ALL


def test_py31_wrong_names_of_fields(pair):
    """Catches: a name cut at its NUL character, that C then finds; a name that is no text."""
    for topic in pair(FIELDS):
        for name in ("nothing", "", "tick\0", "tick ", "é", "\ud800"):
            with pytest.raises(ironbark.IBUnknownFieldError):
                topic[name]
            with pytest.raises(ironbark.IBUnknownFieldError):
                topic[name] = 1
        for name in (1, None, b"tick", ["tick"]):
            with pytest.raises(TypeError):
                topic[name]
            with pytest.raises(TypeError):
                topic[name] = 1


def test_py32_deep_and_large_values(pair):
    """Catches: the buffers that do not grow; a value of more than 64 levels."""
    host, guest = pair([{"name": "f", "type": "dict", "max_size": 200000}, {"name": "text", "type": "string", "max_size": 100000}])
    large = {"list": list(range(5000)), "text": ["word"] * 2000}
    host["f"] = large
    host["text"] = "t" * 90000
    assert guest["f"] == large and guest["text"] == "t" * 90000
    assert guest.read() == {"f": large, "text": "t" * 90000}
    deep = {"f": None}
    for _ in range(62):
        deep = {"f": deep}
    guest["f"] = deep
    assert host["f"] == deep
    for write in (lambda value: guest.__setitem__("f", value), lambda value: guest.write({"f": value})):
        with pytest.raises(ironbark.IBSharedMemoryError, match="field 'f'"):
            write({"f": {"f": deep}})


def test_py33_subclasses_and_ranges(pair):
    """What a field takes beside its own type. Catches: a value of Python refused without a reason."""
    from collections import OrderedDict, namedtuple
    from enum import IntEnum

    color = IntEnum("color", "RED GREEN")
    point = namedtuple("point", "x y")
    host, guest = pair(FIELDS)
    host["tick"] = color.GREEN
    host["ids"] = range(3)
    host["pose"] = OrderedDict(x=color.RED, y=point(1, 2))
    host["log"] = (1, True)
    assert guest.read(["tick", "ids", "pose", "log"]) == {"tick": 2, "ids": [0, 1, 2], "pose": {"x": 1, "y": (1, 2)}, "log": [1, True]}


def test_py34_a_group_is_from_one_moment(pair):
    """A writer in another thread, with a node of its own. Catches: read() that reads the fields one by one."""
    import threading

    host, guest = pair([{"name": "a", "type": "int", "default": 0}, {"name": "b", "type": "dict", "max_size": 128, "default": {"n": 0}}])
    name = host.__repr__().split("'")[1]
    stop = threading.Event()

    def write():
        with ironbark.Node(name="writer") as node:
            node.guest(name)
            number = 0
            while not stop.is_set():
                number += 1
                node[name].write({"a": number, "b": {"n": number}})

    thread = threading.Thread(target=write)
    thread.start()
    try:
        for _ in range(3000):
            values = guest.read()
            assert values["a"] == values["b"]["n"]
    finally:
        stop.set()
        thread.join()
    assert values["a"] > 0
