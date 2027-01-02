"""PY-40 to PY-49 — numpy fields: with a copy, borrow, process (spec 7 §2, spec 6 §7)."""

import ironbark
import pytest

numpy = pytest.importorskip("numpy")

FIELDS = [
    {"name": "tick", "type": "int", "default": 4},
    {"name": "frame", "type": "numpy", "shape": [2, 3], "dtype": "uint8"},
    {"name": "other", "type": "numpy", "shape": [3], "dtype": "float64"},
]
FRAME = numpy.array([[1, 2, 3], [4, 5, 6]], dtype="uint8")
TORN = "frame.*SM_ERR_TORN_READ"


@pytest.fixture
def topics(pair):
    host, guest = pair(FIELDS)
    host["frame"] = FRAME
    return host, guest


@pytest.mark.parametrize("dtype", ["uint8", "uint16", "uint32", "uint64", "int8", "int16", "int32", "int64", "float32", "float64", "complex64", "complex128", "U5", "S4"])
def test_py40_every_dtype(pair, dtype):
    """Catches: a dtype or a shape that is not the field's; a field never written that is not zeros."""
    host, guest = pair([{"name": "f", "type": "numpy", "shape": [2, 2], "dtype": dtype}])
    zeros = numpy.zeros((2, 2), dtype)
    for topic in (host, guest):
        assert topic["f"].dtype == numpy.dtype(dtype) and numpy.array_equal(topic["f"], zeros)
    value = numpy.array([[1, 0], [0, 1]]).astype(dtype)
    for writer, reader in ((host, guest), (guest, host)):
        writer["f"] = value
        assert numpy.array_equal(reader["f"], value) and reader["f"].dtype == value.dtype
        assert numpy.array_equal(reader.read()["f"], value)
        writer.write({"f": zeros})
        assert numpy.array_equal(reader["f"], zeros)


def test_py41_a_copy(topics):
    """Catches: a view given for a copy; an array that is not in C order written as it is in memory."""
    host, guest = topics
    copy = guest["frame"]
    copy[0, 0] = 99
    host["frame"] = numpy.asfortranarray(FRAME + 1)
    assert copy[0, 0] == 99 and copy[0, 1] == 2
    assert numpy.array_equal(guest["frame"], FRAME + 1)
    host["frame"] = [[numpy.uint8(1)] * 3] * 2
    assert guest["frame"].sum() == 6


def test_py42_wrong_arrays(topics):
    """Catches: an array of another shape or dtype written."""
    _, guest = topics
    for value, words in ((FRAME[:1], "SHAPE_MISMATCH"), (FRAME.astype("int8"), "TYPE_MISMATCH"), (FRAME.astype("float16"), "INVALID_DTYPE"), (object(), "INVALID_DTYPE")):
        for write in (lambda v: guest.__setitem__("frame", v), lambda v: guest.write({"frame": v})):
            with pytest.raises(ironbark.IBSharedMemoryError, match=words):
                write(value)
    assert numpy.array_equal(guest["frame"], FRAME)


def test_py43_numpy_values_elsewhere(pair):
    """Arrays and numbers of numpy in the other types of fields. Catches: numpy.float32(1.5) cut to 1 in an int."""
    host, guest = pair([{"name": "n", "type": "int"}, {"name": "on", "type": "bool"}, {"name": "ids", "type": "list", "max_length": 4, "elements": {"type": "int"}}, {"name": "d", "type": "dict", "max_size": 1024}])
    host["n"] = numpy.int16(5)
    host["on"] = numpy.True_
    host["ids"] = numpy.arange(3)
    for write in (lambda v: host.__setitem__("d", v), lambda v: host.write({"d": v})):
        write({"a": FRAME, "i": numpy.int16(-2), "f": numpy.float32(1.5)})
        value = guest["d"]
        assert numpy.array_equal(value["a"], FRAME) and (value["i"], value["f"]) == (-2, 1.5)
        assert numpy.array_equal(guest.read()["d"]["a"], FRAME)
    assert (guest["n"], guest["on"], guest["ids"]) == (5, True, [0, 1, 2])
    with pytest.raises(ironbark.IBSharedMemoryError, match="SM_ERR_TYPE_MISMATCH"):
        host["n"] = numpy.float32(1.5)


def test_py44_borrow(topics):
    """Catches: a copy given for a view; a view that can be written; a release forgotten."""
    host, guest = topics
    for topic in (host, guest):
        for _ in range(3):
            with topic.borrow("frame") as view, topic.borrow("other") as other:
                assert numpy.array_equal(view, FRAME) and other.shape == (3,)
                assert view.flags.owndata is False
                with pytest.raises(ValueError):
                    view[0, 0] = 1


def test_py45_a_write_during_a_borrow(topics):
    """Catches: a torn view accepted; the error of the program hidden by the one of the release."""
    host, guest = topics
    with pytest.raises(ironbark.IBSharedMemoryError, match=TORN) as caught:
        with guest.borrow("frame") as view:
            host["frame"] = FRAME + 10
            assert view[0, 0] == 11, "the view is the shared memory"
    assert caught.value.sm_code == 0x308
    with pytest.raises(KeyError):
        with guest.borrow("frame"):
            host["frame"] = FRAME
            raise KeyError("the program's own")
    with guest.borrow("frame") as view:
        assert view[0, 0] == 1


def test_py46_what_is_not_borrowed(topics):
    """Catches: an error given later than at the start of the block, or by borrow() itself."""
    for topic in topics:
        for field, error in (("tick", ironbark.IBSharedMemoryError), ("nothing", ironbark.IBUnknownFieldError)):
            block = topic.borrow(field)
            with pytest.raises(error, match=field):
                block.__enter__()
            with pytest.raises(error, match=field):
                topic.process(field, lambda array: pytest.fail("called"))


def test_py47_close_inside_a_borrow(name):
    """Catches: the memory of a view taken away while the block reads it; a node that is never closed."""
    with ironbark.Node(name="guest") as other:
        other.guest(name)
        node = ironbark.Node(name="host")
        node.host(name, {"version": 2, "name": name, "fields": FIELDS})
        topic = node[name]
        topic["frame"] = FRAME
        with topic.borrow("frame") as view:
            with topic.borrow("frame"):
                node.close()
                assert topic.available is False
            assert numpy.array_equal(view, FRAME)
            assert other[name].available is True, "not stopped yet: a view is out"
        assert other[name].available is False

        node = ironbark.Node(name="host")
        node.host(name, {"version": 2, "name": name, "fields": FIELDS})
        assert node[name].process("frame", lambda array: node.close() or int(array.sum())) == 0
        assert other[name].available is False


@pytest.mark.parametrize("writes, calls", [(0, 1), (1, 2), (2, 3), (9, 3)])
def test_py48_process(topics, writes, calls):
    """Catches: the result of a call that a write overlapped; an error for a write; more than three calls."""
    host, guest = topics
    seen = []

    def work(frame):
        assert not frame.flags.writeable
        seen.append(frame.flags.owndata)
        if len(seen) <= writes:
            host["frame"] = FRAME + 10 * len(seen)
        return int(frame[0, 0])

    result = guest.process("frame", work)
    assert seen == [False, False, True][:calls], "a copy for the third call only"
    assert result == 1 + 10 * min(writes, calls - 1)


def test_py49_an_error_in_process(topics):
    """Catches: an exception lost in the C library; the function called again after it; a topic left unusable."""
    host, guest = topics
    calls = []

    def broken(frame):
        calls.append(1)
        host["frame"] = FRAME  # torn too: the library would call again
        raise KeyError("the program's own")

    with pytest.raises(KeyError, match="own"):
        guest.process("frame", broken)
    assert calls == [1]
    assert guest.process("frame", lambda frame: None) is None
    assert guest.process("frame", lambda frame: guest["tick"]) == 4, "the function may use the topic"
