"""PY-60 to PY-65 — the exceptions: each one raised in its real situation, with a useful text (spec 5, spec 7 §3)."""

import json
import pickle

import ironbark
import pytest
from ironbark._core import lib

TICK = [{"name": "tick", "type": "int", "default": 4}]


def definition(name, fields=TICK):
    return {"version": 2, "name": name, "fields": fields}


@pytest.fixture
def node():
    with ironbark.Node(name="robot") as node:
        yield node


def raises(error, *words):
    """The exact class, and a text with every one of the words."""

    class Check:
        def __enter__(self):
            self.raises = pytest.raises(error)
            self.caught = self.raises.__enter__()
            return self.caught

        def __exit__(self, *exc):
            result = self.raises.__exit__(*exc)
            assert type(self.caught.value) is error
            for word in words:
                assert word in str(self.caught.value)
            return result

    return Check()


def test_py60_one_class_per_code():
    """Catches: a code of the C library without its exception; an exception that `except IBError` misses."""
    from ironbark import errors

    codes = {getattr(lib, name): name for name in dir(lib) if name.startswith("IB_ERR_")}
    for code, name in codes.items():
        if name == "IB_ERR_INVALID_ARGUMENT":
            continue  # the binding always gives its arguments
        words = name.removeprefix("IB_ERR_").split("_")
        expected = "IBSharedMemoryError" if name == "IB_ERR_SHAREDMEMORY" else "IB" + "".join(map(str.capitalize, words)) + "Error"
        error = errors.exception_for(code, "text")
        assert "text" in str(error)
        if name == "IB_ERR_NO_MEMORY":
            assert type(error) is MemoryError
            continue
        assert type(error) is getattr(ironbark, expected) and expected in ironbark.__all__
        assert isinstance(error, ironbark.IBError)


def test_py61_a_topic_and_a_field(node, name):
    """Host absent, unknown topic, unknown field: the text names the topic and the field."""
    with raises(ironbark.IBUnknownTopicError, name):
        node[name]
    node.guest(name)
    with raises(ironbark.IBHostAbsentError, name, "tick", "host"):
        node[name]["tick"]
    for other in ("", name + "\0", "é", "\ud800"):
        with raises(ironbark.IBUnknownTopicError):
            node[other]
    with ironbark.Node(name="host") as host:
        host.host(name, definition(name))
        with raises(ironbark.IBUnknownFieldError, name, "speed"):
            node[name]["speed"]


def test_py62_topics_refused(node, name):
    """Topic exists, already hosted, name mismatch, invalid name. Catches: one of them taken for another (D-30)."""
    node.host(name, definition(name))
    with raises(ironbark.IBTopicExistsError, name):
        node.host(name, definition(name))
    with raises(ironbark.IBTopicExistsError, name):
        node.guest(name)
    with ironbark.Node(name="other") as other:
        with raises(ironbark.IBAlreadyHostedError, name):
            other.host(name, definition(name))
    with raises(ironbark.IBNameMismatchError, "front", "rear"):
        node.host("front", definition("rear"))
    for wrong in ("", "1a", "a-b", "a b", "é", "a\0b", "\ud800", "a" * 26):
        with raises(ironbark.IBInvalidNameError, "valid name"):
            node.host(wrong, definition("a"))
        with raises(ironbark.IBInvalidNameError, "valid name"):
            node.guest(wrong)
        with raises(ironbark.IBInvalidNameError, "valid name"):
            ironbark.Node(name=wrong)
    for wrong in (5, None, b"camera"):
        with pytest.raises(TypeError):
            node.host(wrong, definition("a"))
        with pytest.raises(TypeError):
            node.guest(wrong)
    with pytest.raises(TypeError):
        node.host("front", 5)
    assert node[name]["tick"] == 4


def test_py63_files_refused(node, tmp_path):
    """Invalid file, for a node and for a topic. Catches: a text that does not say which file, or why."""
    missing = tmp_path / "missing.json"
    for call in (lambda: ironbark.Node(missing), lambda: node.host("camera", missing)):
        with raises(ironbark.IBInvalidFileError, str(missing)):
            call()
    file = tmp_path / "node.json"
    for content, word in (("{", "node.json"), (json.dumps({"version": 2, "name": "robot", "hots": {}}), "hots"), (json.dumps({"name": "robot"}), "version")):
        file.write_text(content)
        with raises(ironbark.IBInvalidFileError, word):
            ironbark.Node(file)
    file.write_text(json.dumps({"version": 2, "name": "robot", "host": {"front": definition("rear")}}))
    with raises(ironbark.IBNameMismatchError, "front", "rear"):
        ironbark.Node(file)
    file.write_text(json.dumps({"version": 2, "name": "robot"}))
    ironbark.Node(file).close()
    with raises(ironbark.IBInvalidFileError, "NUL"):
        ironbark.Node(str(file) + "\0.txt")
    for wrong in ({"version": 2, "name": "camera", "x": float("nan")}, {"version": 2, "name": "camera", "x": {1, 2}}):
        with raises(ironbark.IBInvalidFileError, "camera", "JSON"):
            node.host("camera", wrong)


def test_py64_an_error_of_sharedmemory(node, name, tmp_path):
    """Catches: the code of SharedMemory lost; its name or its message missing from the text (D-24)."""
    wrong = definition(name, [{"name": "tick", "type": "no_such_type"}])
    with raises(ironbark.IBSharedMemoryError, name, "SM_ERR_INVALID_SCHEMA", "no_such_type") as caught:
        node.host(name, wrong)
    assert caught.value.sm_code == lib.SM_ERR_INVALID_SCHEMA == 0x203
    file = tmp_path / "node.json"
    file.write_text(json.dumps({"version": 2, "name": "robot", "host": {name: wrong}}))
    with raises(ironbark.IBSharedMemoryError, name, "SM_ERR_INVALID_SCHEMA"):
        ironbark.Node(file)

    node.host(name, definition(name))
    with raises(ironbark.IBSharedMemoryError, name, "tick", "str", "SM_ERR_TYPE_MISMATCH") as caught:
        node[name]["tick"] = "abc"
    assert caught.value.sm_code == 0x205


def test_py65_an_error_travels(node):
    """Pickle, as multiprocessing does. Catches: an exception that cannot be made again, or loses sm_code."""
    from ironbark import errors

    for error in (ironbark.IBHostAbsentError("text"), errors.sharedmemory_error(0x205, "text")):
        again = pickle.loads(pickle.dumps(error))
        assert type(again) is type(error) and str(again) == str(error)
    assert again.sm_code == 0x205
