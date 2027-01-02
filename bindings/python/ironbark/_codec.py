"""Python value ↔ bytes, for a dict field and for a list or tuple field without declared elements.

The bytes are the ones the field holds (SharedMemory's docs/spec/1 - Binary Layout.md §4). The C
library writes them with its writer (sm_writer_begin, sm_put_*, sm_writer_end) and reads them with
its cursor (sm_cursor_begin, sm_cursor_next).

    encode(tag, value)                          a dict, a list or a tuple → its bytes
    decode(buffer, size, tag, scratch, where)   the reverse
    write_field(topic, field, value, scratch)   encode, and write the field
    read_field(topic, field, scratch)           read the field, and decode

Several ways, with the same result:

One call of C per value, for values made of None, bool, int, float, str, dict, list and tuple: the
loop over the elements is in C (bindings/python/flat.c).

    To read, C writes the value in the pickle format and Python loads it.
    To write a value made of these exact types, Python pickles it and C turns the pickle into the
    bytes of the field.
    To write a value that holds instances of their subclasses (an IntEnum, a namedtuple...),
    Python describes the value "flat": its elements in the order of the bytes, a container before
    what it holds, each with a kind (_NONE to _DICT) and, for some, a number.

One call of C per element, for the values that hold a numpy array or a numpy number, and for the
few that the other ways leave aside: this module walks the Python value for the writer, and builds
one from the cursor.

A value that one way does not take goes to the next one. The last one is the reference: it says
what is wrong with a value that cannot be stored.
"""

import pickle
from itertools import chain

from ironbark._core import ffi, lib
from ironbark._fields import FieldDict, FieldList
from ironbark._values import is_numpy, numpy_array, numpy_block
from ironbark.errors import exception_for, sharedmemory_error

# What an element is, in a flat value (flat.c).
_NONE = lib.SMPY_NONE
_FALSE = lib.SMPY_FALSE
_TRUE = lib.SMPY_TRUE
_INT = lib.SMPY_INT
_FLOAT = lib.SMPY_FLOAT
_STRING = lib.SMPY_STRING
_LIST = lib.SMPY_LIST
_TUPLE = lib.SMPY_TUPLE
_DICT = lib.SMPY_DICT

# The deepest level that the writer accepts (SM_MAX_DEPTH): the field itself is level 1.
_MAX_DEPTH = lib.SM_MAX_DEPTH

# What smpy_store says beside its code, and what it is asked to do with the bytes (flat.c).
_DONE = lib.SMPY_DONE
_OTHER_WAY = lib.SMPY_OTHER_WAY
_MORE_WORK = lib.SMPY_MORE_WORK
_MORE_ROOM = lib.SMPY_MORE_ROOM
_ENCODE = lib.SMPY_ENCODE
_WRITE = lib.SMPY_WRITE
_UPDATE = lib.SMPY_UPDATE

# The protocol of the pickles that smpy_store reads.
_PROTOCOL = 2

# The largest working memory of smpy_store that a Scratch keeps, in 64-bit words: 1 MB. A value
# that needs more gets its own, for the time of the call.
_WORK_KEPT = 1 << 17


class _NotFlatError(Exception):
    """A value that is not encoded in one call: the writer is used, element by element."""


class Scratch:
    """The C buffers and variables of encode() and decode(), made once and used at every call.

    One per Topic, which is for one thread at a time.

    Attributes:
        buffer: Where encode() puts the bytes of a value that is written at once.
        pickled: Where decode() has the value written in the pickle format.
        used: The size of what the last call put in one of them.
        plain: Whether the last value read was one for smpy_pickle.
        stored: Where read_field() has the bytes of the field copied.
        size: Their number.
        is_none: Whether the field read was never written.
        work: The working memory of smpy_store.
        state: What smpy_store said beside its code.
        refused: Why smpy_read could not turn the bytes of the field into a value.
    """

    __slots__ = (
        "buffer",
        "pickled",
        "used",
        "plain",
        "stored",
        "size",
        "is_none",
        "work",
        "state",
        "refused",
    )

    def __init__(self):
        """Make buffers of 256 bytes; the functions of this module replace them by larger ones."""
        self.buffer = ffi.new("uint8_t[]", 256)
        self.pickled = ffi.new("uint8_t[]", 256)
        self.used = ffi.new("size_t*")
        self.plain = ffi.new("bool*")
        self.stored = ffi.new("uint8_t[]", 256)
        self.size = ffi.new("size_t*")
        self.is_none = ffi.new("bool*")
        self.work = ffi.new("uint64_t[]", 1024)
        self.state = ffi.new("int*")
        self.refused = ffi.new("sm_err_t*")


def encode(tag, value, scratch=None, field=None):
    """Return the bytes of a dict, a list or a tuple.

    Args:
        tag: The type of the field: lib.SM_TYPE_DICT, lib.SM_TYPE_LIST or lib.SM_TYPE_TUPLE.
        value: The value to encode.
        scratch: The Scratch of the caller, if the bytes are written before its next call of
            encode(): they are then put in the buffer of the scratch, and no new one is made.
        field: With a scratch: the field that the value is for, as write_field() takes it.

    Returns:
        A tuple (code, buffer, size): the library's code (SM_ERR_OK, or why a value in it was
        refused), the buffer that holds the bytes, and their number.

    Raises:
        TypeError: If the value is of another Python type than the field's, or holds something that
            cannot be stored.
    """
    expected = dict if tag == lib.SM_TYPE_DICT else (list, tuple)
    if not isinstance(value, expected):
        raise TypeError

    if scratch is not None and (field is None or field.pickled):
        code = _by_pickle(tag, value, scratch, _ENCODE, ffi.NULL, ffi.NULL, field)
        if code is not None:
            return lib.SM_ERR_OK, scratch.buffer, scratch.used[0]

    return _encode_flat(tag, value, scratch)


def write_field(topic, field, value, scratch, update=False):
    """Encode a dict, a list or a tuple, and write it to its field.

    Args:
        topic: The ib_topic_t* of the topic.
        field: The field: its `name` (a C string), its `tag` (lib.SM_TYPE_DICT, lib.SM_TYPE_LIST or
            lib.SM_TYPE_TUPLE), its `c_write` (the function of the library that writes it),
            `where` (the words that name it in an error), and `pickled`: whether its values are
            tried through their pickle. Set to False here when a value was not one for that way, so
            that the next ones do not pay for the try.
        value: The value to write.
        scratch: The Scratch of the caller.
        update: Whether the value is a part of a dict field, for ib_update_dict.

    Returns:
        The code of IRONBark: IB_OK, or why the value was not written.

    Raises:
        TypeError: As encode().
        IBSharedMemoryError: If the writer refuses the value (more than 64 levels...).
    """
    tag = field.tag
    expected = dict if tag == lib.SM_TYPE_DICT else (list, tuple)
    if not isinstance(value, expected):
        raise TypeError

    if field.pickled:
        how = _UPDATE if update else _WRITE
        code = _by_pickle(tag, value, scratch, how, topic, field.name, field)
        if code is not None:
            return code

    code, buffer, size = _encode_flat(tag, value, scratch)
    if code != lib.SM_ERR_OK:
        raise sharedmemory_error(code, field.where)
    if update:
        return lib.ib_update_dict(topic, field.name, buffer, size)

    return field.c_write(topic, field.name, buffer, size)


def _by_pickle(tag, value, scratch, how, topic, name, field):
    """Encode a value made of Python's own types, from its pickle, and write it if asked.

    pickle.dumps walks the value in C; smpy_store turns the pickle into the bytes of the field.
    Nothing is done here for any other value, or for one that the writer refuses: the caller then
    encodes it the other way, which gives the same bytes or says what is wrong.

    Args:
        tag: The type of the field.
        value: A dict, a list or a tuple, as the tag says.
        scratch: The Scratch of the caller: the bytes are put in its buffer, their size in `used`.
        how: _ENCODE, or what to do with the bytes: _WRITE (the whole field) or _UPDATE (a part of
            a dict field).
        topic: The ib_topic_t* of the topic; not used with _ENCODE.
        name: The name of the field, as a C string; not used with _ENCODE.
        field: The field, if the caller has one: its `pickled` is set to False if the value is not
            one for this way.

    Returns:
        The code of IRONBark, IB_OK with _ENCODE; None if nothing was done.
    """
    # A value read from a topic is a FieldDict or a FieldList: the same dict or list. Any other
    # subclass may have its own idea of what it holds: the other way asks it.
    kind = type(value)
    if kind is FieldDict:
        value = dict(value)
    elif kind is FieldList:
        value = list(value)
    elif kind is not dict and kind is not list and kind is not tuple:
        return None

    try:
        stream = pickle.dumps(value, _PROTOCOL)
    except Exception:
        # Something in the value that cannot be pickled: the other way says whether it is stored.
        stream = None

    size = 0 if stream is None else len(stream)
    used = scratch.used
    state = scratch.state
    work = scratch.work
    result = _OTHER_WAY
    while stream is not None:
        buffer = scratch.buffer
        room = len(buffer)
        code = lib.smpy_store(
            topic, name, how, tag, stream, size, work, len(work), buffer, room, used, state
        )
        result = state[0]
        if result == _DONE:
            return code
        if result == _MORE_ROOM:
            scratch.buffer = ffi.new("uint8_t[]", room * 2)
        # At most one value per byte of the pickle, and 4 words per value.
        elif result == _MORE_WORK and len(work) < 4 * size + 8:
            work = ffi.new("uint64_t[]", min(len(work) * 2, 4 * size + 8))
            if len(work) <= _WORK_KEPT:
                scratch.work = work
        else:
            break

    if field is not None and (stream is None or result == _OTHER_WAY):
        field.pickled = False

    return None


def _encode_flat(tag, value, scratch):
    """Return the bytes of a dict, a list or a tuple, from its flat description.

    Args:
        tag: The type of the field.
        value: A dict, a list or a tuple, as the tag says.
        scratch: The Scratch of the caller, or None: as encode().

    Returns:
        A tuple (code, buffer, size), as encode().

    Raises:
        TypeError: If the value holds something that cannot be stored.
    """
    kinds = bytearray()
    numbers = []
    floats = []
    texts = []
    try:
        _flatten_container(value, kinds, numbers, floats, texts, 1)
    except _NotFlatError:
        return _encode_by_element(tag, value)

    text = b"".join(texts)
    count = len(kinds)
    kinds = bytes(kinds)
    top = len(value)
    if scratch is None:
        buffer = ffi.new("uint8_t[]", 256)
        used = ffi.new("size_t*")
    else:
        buffer = scratch.buffer
        used = scratch.used

    # The size is known only once the value is encoded: a buffer too small is doubled, and the
    # encoding starts again. A scratch keeps the larger buffer for the next calls.
    while True:
        size = len(buffer)
        code = lib.smpy_encode(buffer, size, tag, top, kinds, count, numbers, floats, text, used)
        if code != lib.SM_ERR_SIZE_OVERFLOW:
            break
        buffer = ffi.new("uint8_t[]", size * 2)
        if scratch is not None:
            scratch.buffer = buffer

    return code, buffer, used[0]


def _flatten_container(value, kinds, numbers, floats, texts, depth):
    """Describe the elements of a dict, a list or a tuple for smpy_encode.

    Args:
        value: The dict (each key is described, then its value), the list or the tuple.
        kinds: A bytearray that receives the kind of each element.
        numbers: A list that receives the int, the length of the text or the number of elements of
            each element that has one.
        floats: A list that receives each float.
        texts: A list that receives the text of each string, as bytes.
        depth: The level of the container: 1 for the field itself.

    Raises:
        _NotFlatError: If the value holds a numpy object or something that cannot be stored, or is
            deeper than the writer accepts: the writer is then given the value, and says what is
            wrong with it.
    """
    if depth > _MAX_DEPTH:
        raise _NotFlatError

    add_kind = kinds.append
    add_number = numbers.append
    items = chain.from_iterable(value.items()) if isinstance(value, dict) else value

    # The exact types first, the most common before the others; then their subclasses, in the
    # order of _encode_next: a bool is also an int.
    for item in items:
        kind = type(item)
        if kind is float:
            add_kind(_FLOAT)
            floats.append(item)
        elif kind is str:
            text = item.encode()
            add_kind(_STRING)
            add_number(len(text))
            texts.append(text)
        elif kind is int:
            add_kind(_INT)
            add_number(item)
        elif kind is bool:
            add_kind(_TRUE if item else _FALSE)
        elif item is None:
            add_kind(_NONE)
        elif isinstance(item, int):
            add_kind(_INT)
            add_number(item)
        elif isinstance(item, float):
            add_kind(_FLOAT)
            floats.append(item)
        elif isinstance(item, str):
            text = item.encode()
            add_kind(_STRING)
            add_number(len(text))
            texts.append(text)
        elif isinstance(item, (dict, list, tuple)):
            inner = (
                _DICT if isinstance(item, dict) else _LIST if isinstance(item, list) else _TUPLE
            )
            add_kind(inner)
            add_number(len(item))
            _flatten_container(item, kinds, numbers, floats, texts, depth + 1)
        else:
            raise _NotFlatError


def _encode_by_element(tag, value):
    """Return the bytes of a dict, a list or a tuple, with one call of the writer per element.

    Args:
        tag: The type of the field: lib.SM_TYPE_DICT, lib.SM_TYPE_LIST or lib.SM_TYPE_TUPLE.
        value: The value to encode: a dict, or a list or a tuple, as the tag says.

    Returns:
        A tuple (code, buffer, size), as encode().

    Raises:
        TypeError: If the value holds something that cannot be stored.
    """
    size = 256
    used = ffi.new("size_t*")

    # The size is known only once the value is encoded: a buffer too small is doubled, and the walk
    # starts again.
    while True:
        buffer = ffi.new("uint8_t[]", size)
        writer = ffi.new("sm_writer_t*")
        lib.sm_writer_begin(writer, buffer, size, tag, len(value))
        _encode_container(writer, value)
        code = lib.sm_writer_end(writer, used)
        if code != lib.SM_ERR_SIZE_OVERFLOW:
            break
        size = size * 2

    return code, buffer, used[0]


def read_field(topic, field, scratch):
    """Read a dict field, or a list or tuple field without declared elements.

    Args:
        topic: The ib_topic_t* of the topic.
        field: The field: its `name` (a C string) and its `tag` (lib.SM_TYPE_DICT, lib.SM_TYPE_LIST
            or lib.SM_TYPE_TUPLE), and `where` (the words that name it in an error).
        scratch: The Scratch of the caller.

    Returns:
        A dict, a list or a tuple, as the tag says; None if the field was never written.

    Raises:
        IBError: If the library refuses the read, or if the bytes of the field are not a value of
            its type.
    """
    tag = field.tag
    name = field.name
    size = scratch.size
    is_none = scratch.is_none
    used = scratch.used
    plain = scratch.plain
    refused = scratch.refused
    # A buffer too small: the library says the size, and the read is done again. The larger buffer
    # is kept for the next reads.
    while True:
        stored = scratch.stored
        pickled = scratch.pickled
        code = lib.smpy_read(
            topic,
            name,
            tag,
            stored,
            len(stored),
            size,
            is_none,
            pickled,
            len(pickled),
            used,
            plain,
            refused,
        )
        too_small = (
            code == lib.IB_ERR_SHAREDMEMORY and lib.ib_last_sm_error() == lib.SM_ERR_SIZE_OVERFLOW
        )
        if not too_small or size[0] <= len(stored):
            break
        scratch.stored = ffi.new("uint8_t[]", size[0])

    if code != lib.IB_OK:
        raise exception_for(code, field.where)

    if is_none[0]:
        return None

    if refused[0] != lib.SM_ERR_OK:
        raise sharedmemory_error(refused[0], field.where)

    if not plain[0]:
        return _decode_by_element(stored, size[0], tag, field.where)

    # The pickle did not fit: the field is not read again, its bytes are here.
    if used[0] > len(pickled):
        return decode(stored, size[0], tag, scratch, field.where)

    # Safe to load whatever the topic holds, as decode() says.
    return pickle.loads(ffi.buffer(pickled, used[0]))


def decode(buffer, size, tag, scratch, where):
    """Return the Python value of encoded bytes.

    Args:
        buffer: The buffer that holds the bytes.
        size: Their number.
        tag: The type of the field: lib.SM_TYPE_DICT, lib.SM_TYPE_LIST or lib.SM_TYPE_TUPLE.
        scratch: The Scratch of the caller.
        where: The words that name the field in an error.

    Returns:
        A dict, a list or a tuple, as the tag says.

    Raises:
        IBSharedMemoryError: If the bytes are not a value of this type.
    """
    used = scratch.used
    plain = scratch.plain

    # A buffer too small: the library says the size, and it is done again. The larger buffer is
    # kept for the next calls.
    while True:
        pickled = scratch.pickled
        code = lib.smpy_pickle(buffer, size, tag, pickled, len(pickled), used, plain)
        if code != lib.SM_ERR_OK:
            raise sharedmemory_error(code, where)
        if not plain[0]:
            return _decode_by_element(buffer, size, tag, where)
        if used[0] <= len(pickled):
            break
        scratch.pickled = ffi.new("uint8_t[]", used[0])

    # Safe to load whatever the topic holds: smpy_pickle writes the opcodes itself, and only
    # those that build None, bools, ints, floats, strings, lists, tuples and dicts.
    return pickle.loads(ffi.buffer(pickled, used[0]))


def _decode_by_element(buffer, size, tag, where):
    """Return the Python value of encoded bytes, with one call of the cursor per element.

    Args:
        buffer: The buffer that holds the bytes.
        size: Their number.
        tag: The type of the field: lib.SM_TYPE_DICT, lib.SM_TYPE_LIST or lib.SM_TYPE_TUPLE.
        where: The words that name the field in an error.

    Returns:
        A dict, a list or a tuple, as the tag says.

    Raises:
        IBSharedMemoryError: If the bytes are not a value of this type.
    """
    cursor = ffi.new("sm_cursor_t*")
    element = ffi.new("sm_element_t*")
    count = ffi.new("uint32_t*")

    code = lib.sm_cursor_begin(cursor, buffer, size, tag, count)
    if code != lib.SM_ERR_OK:
        raise sharedmemory_error(code, where)

    return _decode_container(cursor, element, tag, count[0], where)


def _encode_container(writer, value):
    """Add the elements of a dict, a list or a tuple to a writer.

    Args:
        writer: The sm_writer_t, the container already open in it.
        value: The dict (each key is added, then its value), the list or the tuple.
    """
    if isinstance(value, dict):
        for key, item in value.items():
            _encode_next(writer, key)
            _encode_next(writer, item)
    else:
        for item in value:
            _encode_next(writer, item)


def _encode_next(writer, value):
    """Add one Python value to a writer.

    The writer keeps its first error, which sm_writer_end reports: the codes of sm_put_* are not
    looked at.

    Args:
        writer: The sm_writer_t.
        value: None, a bool, an int, a float, a str, a dict, a list, a tuple, or a numpy array or
            number.

    Raises:
        TypeError: If the value is of a type that cannot be stored.
    """
    if value is None:
        lib.sm_put_none(writer)
    elif isinstance(value, bool):  # before int: in Python, True is also an int
        lib.sm_put_bool(writer, value)
    elif isinstance(value, int):
        lib.sm_put_int(writer, lib.SM_DTYPE_INT64, value)
    elif isinstance(value, float):
        lib.sm_put_float(writer, lib.SM_DTYPE_FLOAT64, value)
    elif isinstance(value, str):
        text = value.encode()
        lib.sm_put_string(writer, text, len(text))
    elif isinstance(value, dict):
        _encode_inner(writer, lib.SM_TYPE_DICT, value)
    elif isinstance(value, list):
        _encode_inner(writer, lib.SM_TYPE_LIST, value)
    elif isinstance(value, tuple):
        _encode_inner(writer, lib.SM_TYPE_TUPLE, value)
    elif is_numpy(value):
        _encode_numpy(writer, value)
    else:
        raise TypeError(f"a {type(value).__name__} cannot be stored")


def _encode_inner(writer, tag, value):
    """Add a dict, a list or a tuple that is inside another one to a writer.

    Args:
        writer: The sm_writer_t.
        tag: The type of the container: lib.SM_TYPE_DICT, lib.SM_TYPE_LIST or lib.SM_TYPE_TUPLE.
        value: The container.
    """
    # A container that is refused (a 65th level...) is not walked: its elements would be put one
    # level too high.
    if lib.sm_put_container(writer, tag, len(value)) == lib.SM_ERR_OK:
        _encode_container(writer, value)


def _encode_numpy(writer, value):
    """Add a numpy array or a numpy number to a writer.

    A numpy number keeps its own type: numpy.int16(5) is stored on 16 bits (spec 1 §4).

    Args:
        writer: The sm_writer_t.
        value: A numpy array, bool, integer or float.

    Raises:
        TypeError: If the value is another numpy object (a datetime64, a complex number...).
    """
    import numpy

    from ironbark._dtypes import dtype_tag

    if isinstance(value, numpy.ndarray):
        desc, array = numpy_block(value)
        lib.sm_put_numpy(writer, desc, ffi.from_buffer(array), array.nbytes)
    elif isinstance(value, numpy.bool_):
        lib.sm_put_bool(writer, bool(value))
    elif isinstance(value, numpy.signedinteger):
        lib.sm_put_int(writer, dtype_tag(value.dtype)[0], int(value))
    elif isinstance(value, numpy.unsignedinteger):
        lib.sm_put_uint(writer, dtype_tag(value.dtype)[0], int(value))
    elif isinstance(value, numpy.floating):
        lib.sm_put_float(writer, dtype_tag(value.dtype)[0], float(value))
    else:
        raise TypeError(f"a numpy {type(value).__name__} cannot be stored")


def _decode_container(cursor, element, tag, count, where):
    """Read the elements of a dict, a list or a tuple.

    Args:
        cursor: The sm_cursor_t, placed on the first element.
        element: An sm_element_t for the cursor to fill.
        tag: The type of the container: lib.SM_TYPE_DICT, lib.SM_TYPE_LIST or lib.SM_TYPE_TUPLE.
        count: The number of elements; for a dict, the number of pairs.
        where: The words that name the field in an error.

    Returns:
        The dict, the list or the tuple.
    """
    if tag == lib.SM_TYPE_LIST:
        return [_decode_next(cursor, element, where) for _ in range(count)]
    if tag == lib.SM_TYPE_TUPLE:
        return tuple(_decode_next(cursor, element, where) for _ in range(count))

    result = {}
    for _ in range(count):
        key = _decode_next(cursor, element, where)
        result[key] = _decode_next(cursor, element, where)

    return result


def _decode_next(cursor, element, where):
    """Read the next element and return it as a Python value.

    Args:
        cursor: The sm_cursor_t.
        element: An sm_element_t for the cursor to fill.
        where: The words that name the field in an error.

    Returns:
        None, a bool, an int, a float, a str, a dict, a list, a tuple or a numpy array.

    Raises:
        IBSharedMemoryError: If the bytes are corrupted.
    """
    done = ffi.new("bool*")
    code = lib.sm_cursor_next(cursor, element, done)
    if code != lib.SM_ERR_OK:
        raise sharedmemory_error(code, where)

    tag = element.tag
    if tag == lib.SM_TYPE_NONE:
        return None
    if tag == lib.SM_TYPE_BOOL:
        return element.value.b
    if tag == lib.SM_TYPE_INT:
        # The four unsigned types come first in the enum.
        if element.numeric <= lib.SM_DTYPE_UINT64:
            return element.value.u
        return element.value.i
    if tag == lib.SM_TYPE_FLOAT:
        return element.value.f
    if tag == lib.SM_TYPE_STRING:
        return ffi.unpack(ffi.cast("char*", element.bytes), element.size).decode()
    if tag in (lib.SM_TYPE_LIST, lib.SM_TYPE_TUPLE, lib.SM_TYPE_DICT):
        return _decode_container(cursor, element, tag, element.count, where)
    if tag == lib.SM_TYPE_NUMPY:
        # A copy: element.bytes points into a buffer that goes away with the read.
        return numpy_array(element.numpy, ffi.buffer(element.bytes, element.size))

    raise sharedmemory_error(lib.SM_ERR_CORRUPTED_DATA, f"{where}: element tag {tag}")
