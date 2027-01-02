"""A topic in Python: the class Topic, which reads and writes the fields.

Every method calls the C library (ironbark._core) and turns its codes into exceptions
(ironbark.errors). The conversions between Python values and C values are in ironbark._values, the
bytes of a dict or of a list without declared elements in ironbark._codec.
"""

import contextlib
import math
import operator
from collections.abc import Callable, Iterable
from typing import Any

from ironbark._codec import Scratch, decode, encode, read_field, write_field
from ironbark._core import ffi, lib
from ironbark._fields import FieldDict, FieldList
from ironbark._values import (
    as_bool,
    as_int,
    element_ctype,
    field_name,
    numpy_block,
    numpy_empty,
    numpy_layout,
    numpy_view,
)
from ironbark.errors import IBHostAbsentError, exception_for, sharedmemory_error

IB_OK = lib.IB_OK

# What Python and cffi raise for a value that a field cannot hold: all become one error
# (_refused).
_REFUSED = (TypeError, OverflowError, AttributeError, UnicodeError, ValueError)

# The numbers and bools: the C type of the value, the functions that read and write the field, and
# the one that makes the slot of a group read.
_NUMBERS = {
    lib.SM_KIND_INT: ("int64_t*", lib.ib_read_int, lib.ib_write_int, lib.sm_slot_int),
    lib.SM_KIND_UINT: ("uint64_t*", lib.ib_read_uint, lib.ib_write_uint, lib.sm_slot_uint),
    lib.SM_KIND_BOOL: ("bool*", lib.ib_read_bool, lib.ib_write_bool, lib.sm_slot_bool),
    lib.SM_KIND_FLOAT: ("double*", lib.ib_read_float, lib.ib_write_float, lib.sm_slot_float),
}

# The three kinds stored as encoded bytes (a dict, a list or a tuple without declared elements):
# for each, its type tag and its functions in the C library.
_CONTAINER_TAGS = {
    lib.SM_KIND_DICT: lib.SM_TYPE_DICT,
    lib.SM_KIND_MIXED_LIST: lib.SM_TYPE_LIST,
    lib.SM_KIND_MIXED_TUPLE: lib.SM_TYPE_TUPLE,
}
_CONTAINER_WRITE = {
    lib.SM_KIND_DICT: lib.ib_write_dict,
    lib.SM_KIND_MIXED_LIST: lib.ib_write_mixed_list,
    lib.SM_KIND_MIXED_TUPLE: lib.ib_write_mixed_tuple,
}
_CONTAINER_ITEM = {
    lib.SM_KIND_DICT: lib.sm_item_dict,
    lib.SM_KIND_MIXED_LIST: lib.sm_item_mixed_list,
    lib.SM_KIND_MIXED_TUPLE: lib.sm_item_mixed_tuple,
}
_CONTAINER_SLOT = {
    lib.SM_KIND_DICT: lib.sm_slot_dict,
    lib.SM_KIND_MIXED_LIST: lib.sm_slot_mixed_list,
    lib.SM_KIND_MIXED_TUPLE: lib.sm_slot_mixed_tuple,
}


class _Field:
    """What a Topic remembers about one field of its definition.

    The C library describes the field at every call (Topic._field), because the host of a topic can
    come back with other fields; this object is made again when the description changed. It holds
    what is made from the description, and the C variables that the library fills when it reads the
    field.

    Attributes:
        name: The name, as a C string.
        where: The words that name the field in an error.
        description: What the library said of the field: see Topic._field.
        kind: One of lib.SM_KIND_*: which functions of the library read and write the field.
        is_tuple: Whether the definition declares a tuple; the kind is the same for a list.
        wrapped: Whether topic["name"] gives a FieldDict or a FieldList for a dict or a list.
        read, write: The methods of Topic that read and write a field of this kind.
        c_read, c_write: For a number or a bool: its functions in the library. An encoded value has
            c_write only: smpy_read chooses the function that reads.
        cell: For a number or a bool: the C variable that receives the value.
        tag: For an encoded value (a dict, a list or tuple without elements): its type tag.
        pickled: For the same: whether its values are encoded from their pickle (_codec.py). False
            once a value was not one for that way.
        desc: For a numpy field: its sm_numpy_desc_t*; for a list or tuple with elements: its
            sm_list_desc_t*.
        dtype, shape: For a numpy field: the numpy dtype and the shape of its array.
        capacity: For a list or tuple with elements: how many it can hold.
        array_type: For the same: the C type of an array of its elements.
        values: For the same: the C array that receives the elements.
    """

    __slots__ = (
        "name",
        "where",
        "description",
        "kind",
        "is_tuple",
        "wrapped",
        "read",
        "write",
        "c_read",
        "c_write",
        "cell",
        "tag",
        "pickled",
        "desc",
        "dtype",
        "shape",
        "capacity",
        "array_type",
        "values",
    )

    def __init__(self, name, where, description):
        """Make what is needed to read and write a field.

        Args:
            name: The name of the field, as bytes.
            where: The words that name the field in an error.
            description: What the library said of the field: its kind, the type that the definition
                declares, the bytes of its sm_numpy_desc_t or sm_list_desc_t (b"" for another
                kind), and how many elements the list can hold.
        """
        kind, declared, desc, capacity = description
        self.name = ffi.new("char[]", name)
        self.where = where
        self.description = description
        self.kind = kind
        self.is_tuple = declared == lib.SM_TYPE_TUPLE
        self.wrapped = kind in _WRAPPED
        self.read = _READ[kind]
        self.write = _WRITE[kind]
        self.c_read = self.c_write = self.cell = self.tag = self.desc = None
        self.dtype = self.shape = self.capacity = self.array_type = self.values = None
        self.pickled = True

        if kind in _NUMBERS:
            ctype, self.c_read, self.c_write, _ = _NUMBERS[kind]
            self.cell = ffi.new(ctype)
        elif kind in _CONTAINER_TAGS:
            self.tag = _CONTAINER_TAGS[kind]
            self.c_write = _CONTAINER_WRITE[kind]
        elif kind == lib.SM_KIND_NUMPY:
            self.desc = ffi.new("sm_numpy_desc_t*")
            ffi.memmove(self.desc, desc, len(desc))
            self.dtype, self.shape = numpy_layout(self.desc)
        elif kind == lib.SM_KIND_LIST:
            self.desc = ffi.new("sm_list_desc_t*")
            ffi.memmove(self.desc, desc, len(desc))
            self.capacity = capacity
            self.array_type = ffi.typeof(element_ctype(self.desc) + "[]")
            self.values = ffi.new(self.array_type, capacity)


class _Borrow:
    """The `with` block of Topic.borrow(): a numpy field without a copy."""

    __slots__ = ("_topic", "_field", "_info", "_borrow")

    def __init__(self, topic, field):
        """Remember what to borrow; nothing is done before the `with` block starts.

        Args:
            topic: The Topic.
            field: The name of a numpy field.
        """
        self._topic = topic
        self._field = field
        self._info = None
        self._borrow = None

    def __enter__(self):
        """Borrow the field.

        Returns:
            A read-only numpy array over the field's bytes, in the shared memory itself.

        Raises:
            TypeError, IBError: As Topic.borrow() says.
        """
        topic = self._topic
        info = topic._numpy_field(self._field)
        borrow = ffi.new("sm_borrow_t*")

        code = lib.ib_borrow_numpy(topic._topic, info.name, info.desc, borrow, topic._is_none)
        if code != IB_OK:
            raise exception_for(code, info.where)
        if borrow.data == ffi.NULL:  # none: there is nothing to release
            return None

        # Released always, even if the view cannot be made: a topic with a view out does not find
        # a new host.
        try:
            view = _read_only(info, ffi.buffer(borrow.data, borrow.size))
        except BaseException:
            lib.ib_release(topic._topic, borrow)
            raise

        self._info = info
        self._borrow = borrow
        topic._node.borrowed()

        return view

    def __exit__(self, kind, error, traceback):
        """Give the field back, and tell whether a write happened during the block.

        Raises:
            IBSharedMemoryError: If a write overlapped the block (SM_ERR_TORN_READ), and the block
                itself raised nothing.
        """
        borrow = self._borrow
        if borrow is None:
            return False

        self._borrow = None
        node = self._topic._node
        # The topic is gone if the program is ending and the node was closed under the block.
        gone = node.node is None and node.leaving is None
        code = IB_OK if gone else lib.ib_release(self._topic._topic, borrow)
        refusal = None if code == IB_OK else exception_for(code, self._info.where)
        # close() was called during a block: the node is closed now if no other view is out.
        node.released()
        if kind is None and refusal is not None:
            raise refusal

        return False


class _Process:
    """One call of Topic.process(): the function of the program, and what came of it."""

    __slots__ = ("function", "info", "copy", "address", "result", "error")

    def __init__(self, function, info):
        """Remember the function, and make the array for a copy.

        Args:
            function: The function of the program.
            info: The _Field of the numpy field.
        """
        self.function = function
        self.info = info
        # Where the library makes a copy, if one is needed.
        self.copy = numpy_empty(info.dtype, info.shape)
        self.address = ffi.from_buffer(self.copy)
        self.result = None
        self.error = None


@ffi.def_extern()
def ib_python_process(data, size, context):
    """Call the function of a Topic.process() on a view of the array, or on its copy.

    Called by the C library, up to 3 times. An exception cannot cross it: it is kept, and
    Topic.process() raises it. The function is then not called again.

    Args:
        data: Where the array is: in the shared memory, or in the copy.
        size: The number of bytes.
        context: The handle of the _Process.
    """
    call = ffi.from_handle(context)
    if call.error is not None:
        return

    try:
        if data == call.address:
            array = call.copy
            array.flags.writeable = False
        else:
            array = _read_only(call.info, ffi.buffer(data, size))
        call.result = call.function(array)
    except BaseException as error:
        call.error = error


class Topic:
    """A topic of a node, hosted or guest. Given by node[name], not made directly.

        topic["tick"]                   read one field: a copy; None if it holds none
        topic["tick"] = 42              write one field
        topic.get(name, default)        read one field; the default when the host is not there
        topic.update(name, value)       change a part of a dict, or of a list or tuple with
                                        elements
        topic.read(), .write({...})     several fields together, all from the same moment
        topic.borrow(name)              a numpy field without a copy
        topic.process(name, function)   the same, with the retries done
        topic.keys()                    the names of the fields, in the order of the definition
        topic.available                 whether the host is there
        topic.age                       how long ago the machine of the host was last heard
        topic.delay                     how long the values take to reach the other machines

    The object exists whether the host of the topic is there or not. When it is not, reading and
    writing raise IBHostAbsentError at once; when it is back, they find it. The topic ends with its
    node: after node.close() it is a topic whose host is not there.
    """

    def __init__(self, node: Any, topic: Any, name: str) -> None:
        """Wrap a topic of the C library.

        Args:
            node: The _Handle of the node, which the topic keeps.
            topic: The ib_topic_t* given by ib_node_topic.
            name: The name of the topic.
        """
        self._node = node
        self._topic = topic
        self._name = name
        # What is known of each field read or written so far: {name: _Field}.
        self._fields = {}
        # C variables that the library fills, made once: the object is for one thread at a time.
        self._kind = ffi.new("sm_kind_t*")
        self._declared = ffi.new("sm_type_tag_t*")
        self._numpy_desc = ffi.new("sm_numpy_desc_t*")
        self._list_desc = ffi.new("sm_list_desc_t*")
        self._is_none = ffi.new("bool*")
        self._used = ffi.new("size_t*")
        self._count = ffi.new("uint32_t*")
        self._text = ffi.new("char[]", 64)
        self._scratch = Scratch()

    def __repr__(self) -> str:
        """Return a short description with the name of the topic."""
        return f"<ironbark.Topic {self._name!r}>"

    @property
    def available(self) -> bool:
        """Tell whether the host of the topic is there: `if topic.available:`.

        One look, no waiting, no field read, and never an exception for an absent host.

        Returns:
            True if the host is there; always True for a topic that the node hosts. False after
            node.close().
        """
        if self._node.node is None:
            return False

        available = ffi.new("bool*")
        code = lib.ib_topic_available(self._topic, available)
        if code != IB_OK:
            raise exception_for(code, f"The topic {self._name!r}")

        return available[0]

    @property
    def age(self) -> float:
        """Tell how long ago the machine of the host was last heard: `if topic.age > 0.5:`.

        For a guest. Measured by the bridge; IRONBark reports this number and never acts on it: the
        program decides what is too old. No waiting, and never an exception for an absent host.

        Returns:
            The time in seconds. 0.0 for a topic that is on this machine, without a bridge, and
            when the topic is not copied now: `available` tells whether the host is there.
        """
        return self._seconds(lib.ib_topic_age)

    @property
    def delay(self) -> float:
        """Tell the longest time the values take between the machine of the host and another one.

        Measured by the bridge: the time a value may wait before the bridge reads it, and half the
        last round trip between the two machines. For a host: to its slowest remote guest. For a
        guest of a topic of another machine: from its host, so that a value just read left the
        host at most `age + delay` ago. IRONBark reports this number and never acts on it. No
        waiting.

        Returns:
            The time in seconds. 0.0 when the topic is on one machine only, before the first
            measure, and without a bridge.
        """
        return self._seconds(lib.ib_topic_delay)

    # ---- The fields of the definition ----

    def keys(self) -> list[str]:
        """Return the names of the fields, in the order of the definition.

        Returns:
            A list of str.

        Raises:
            IBHostAbsentError: If the host is not there: the fields of a topic are known only while
                it is.
        """
        topic = self._open_topic()
        names = []
        name = ffi.new("const char**")
        while True:
            code = lib.ib_field_name(topic, len(names), name)
            if code == lib.IB_ERR_UNKNOWN_FIELD:  # past the last field
                return names
            if code != IB_OK:
                raise self._error(code)
            names.append(ffi.string(name[0]).decode())

    # ---- One field ----

    def __getitem__(self, field: str) -> Any:
        """Read one field: `topic["tick"]`.

        Args:
            field: The name of the field.

        Returns:
            A copy of the field's value, or None for a field that holds none. A dict or a list
            remembers its field: assigning a key or an element of it is written to the topic
            (ironbark._fields).

        Raises:
            TypeError: If the name is not a str.
            IBHostAbsentError: If the host is not there.
            IBUnknownFieldError: If there is no such field.
            IBSharedMemoryError: If the read failed.
        """
        info = self._field(field)
        value = info.read(self, info)

        if info.wrapped:
            if isinstance(value, dict):
                return FieldDict(self, field, value)
            if isinstance(value, list):
                return FieldList(self, field, value, partial=info.kind == lib.SM_KIND_LIST)

        return value

    def get(self, field: str, default: Any = None) -> Any:
        """Read one field, or give a default when the host is not there.

        Args:
            field: The name of the field.
            default: What to return when the host is not there.

        Returns:
            The value, as `topic[field]`; or the default.

        Raises:
            TypeError, IBError: As `topic[field]`, except IBHostAbsentError.
        """
        try:
            return self[field]
        except IBHostAbsentError:
            return default

    def __setitem__(self, field: str, value: Any) -> None:
        """Write one field: `topic["tick"] = 42`.

        Args:
            field: The name of the field.
            value: The new value, of the Python type that the field's type asks for.

        Raises:
            ValueError: If the value is None: a field cannot be set back to "never written".
            TypeError: If the name is not a str.
            IBHostAbsentError: If the host is not there.
            IBUnknownFieldError: If there is no such field.
            IBSharedMemoryError: If the field cannot hold the value.
        """
        topic = self._open_topic()

        if value is None:
            raise ValueError("cannot write None; use a sentinel value instead")

        info = self._field(field)
        try:
            code = info.write(self, topic, info, value)
        except _REFUSED:
            raise _refused(info, value) from None

        if code != IB_OK:
            raise exception_for(code, info.where)

    def update(self, field: str, value: Any, first: int = 0) -> None:
        """Change a part of a field and keep the rest.

        Two programs can each update their own part of the same field.

            topic.update("config", {"gain": 3})    a dict field: sets these pairs, as dict.update
            topic.update("ids", [7, 8], first=1)   a list or tuple with "elements": replaces
                                                   elements 1 and 2

        Args:
            field: The name of the field.
            value: The pairs to set, as a dict; or the new elements, as a list or a tuple.
            first: For a list or a tuple, the position of the first element to replace.

        Raises:
            ValueError: If first is negative.
            TypeError: If the name is not a str, or first not an integer.
            IBHostAbsentError: If the host is not there.
            IBUnknownFieldError: If there is no such field.
            IBSharedMemoryError: If a field of this type is not updated in part or cannot hold the
                value, or if the elements go past the end of the stored list.
        """
        topic = self._open_topic()
        info = self._field(field)
        first = operator.index(first)
        if first < 0:
            raise ValueError(f"first is a position from 0, not {first}")

        try:
            if info.kind == lib.SM_KIND_DICT:
                code = write_field(topic, info, value, self._scratch, update=True)
            elif info.kind == lib.SM_KIND_LIST:
                values, count = self._list_values(info, value)
                code = lib.ib_update_list(topic, info.name, info.desc, first, values, count)
            else:
                text = (
                    f"{info.where}: only a dict, or a list or tuple with elements, "
                    "is updated in part"
                )
                raise sharedmemory_error(lib.SM_ERR_TYPE_MISMATCH, text)
        except _REFUSED:
            raise _refused(info, value) from None

        if code != IB_OK:
            raise exception_for(code, info.where)

    # ---- Several fields together ----

    def read(self, fields: Iterable[str] | None = None) -> dict[str, Any]:
        """Read several fields together, all from the same moment, between two writes.

        Reading the fields one after the other does not give that: a write may come in between.

        Args:
            fields: The names of the fields to read, as a list; None for every field.

        Returns:
            A dict {name: value} of plain Python values; None for a field that holds none.

        Raises:
            TypeError: If fields is a str (one field is `topic["tick"]`), or holds a name that is
                not a str.
            IBHostAbsentError: If the host is not there.
            IBUnknownFieldError: If one of the fields does not exist.
            IBSharedMemoryError: If one of the fields could not be read.
        """
        topic = self._open_topic()
        if isinstance(fields, str):
            raise TypeError(
                'the fields to read are given as a list of names: topic.read(["tick"]); '
                'one field is topic["tick"]'
            )
        fields = self.keys() if fields is None else list(fields)
        if not fields:
            self._need_host()
            return {}

        sizes = [256] * len(fields)

        # A string, a dict, a list or tuple without elements may be larger than its buffer: the
        # read is then done again, with larger buffers for the fields that asked for it.
        while True:
            keep = []
            infos = [self._field(field) for field in fields]
            slots = ffi.new("sm_slot_t[]", len(fields))
            for index, info in enumerate(infos):
                slots[index] = self._slot(info, sizes[index], keep)

            code = lib.ib_read_group(topic, slots, len(fields))
            if code == IB_OK:
                break
            # The slots say something only if the host was there.
            if code == lib.IB_ERR_HOST_ABSENT:
                raise self._error(code)

            small = [i for i in range(len(fields)) if slots[i].err == lib.SM_ERR_SIZE_OVERFLOW]
            if not small:
                raise self._group_error(code, slots, infos)
            for index in small:
                sizes[index] = max(slots[index].used + 1, sizes[index] * 2)

        result = {}
        for index, (field, info) in enumerate(zip(fields, infos)):
            slot = slots[index]
            if slot.is_none:
                result[field] = None
            else:
                result[field] = self._slot_value(info, slot.used, keep[index])

        return result

    def write(self, values: dict[str, Any]) -> None:
        """Write several fields together: `topic.write({"tick": 43, "state": "moving"})`.

        A reader that reads them with read() gets all the old values or all the new ones. If one
        value is refused, nothing is written.

        Args:
            values: A dict {name: value}.

        Raises:
            TypeError: If values is not a dict, or holds a name that is not a str.
            ValueError: If one of the values is None.
            IBHostAbsentError: If the host is not there.
            IBUnknownFieldError: If one of the fields does not exist.
            IBSharedMemoryError: If a field cannot hold its value.
        """
        if isinstance(values, dict) and not values:
            self._need_host()
            return

        self._write_group(lib.ib_write_group, values)

    def write_all(self, values: dict[str, Any]) -> None:
        """Write every field of the topic together.

        Args:
            values: A dict {name: value} that names every field.

        Raises:
            TypeError: If values is not a dict, or holds a name that is not a str.
            ValueError: If one of the values is None.
            IBHostAbsentError: If the host is not there.
            IBUnknownFieldError: If one of the fields does not exist.
            IBSharedMemoryError: If a field of the topic is missing (SM_ERR_PARTIAL_WRITE), or if a
                field cannot hold its value.
        """
        self._write_group(lib.ib_write_all, values)

    # ---- A numpy field without a copy ----

    def borrow(self, field: str) -> contextlib.AbstractContextManager:
        """Give a numpy field without a copy, for the time of a `with` block.

            with topic.borrow("frame") as view:
                total = view.sum()

        The view is the shared memory itself, read-only, for use inside the block only. Leaving the
        block raises an IBSharedMemoryError, SM_ERR_TORN_READ, if a write happened meanwhile: what
        was computed from the view is then to be thrown away. process() does that and tries again.

        During the block the topic stays on this shared memory, even if its host stops: it finds a
        new host after the block.

        Args:
            field: The name of a numpy field.

        Returns:
            What `with` needs; the block gets a read-only numpy array over the field's bytes.

        Raises:
            TypeError: If the name is not a str.
            IBHostAbsentError: If the host is not there.
            IBUnknownFieldError: If there is no such field.
            IBSharedMemoryError: If it is not a numpy field, or if a write overlapped the block.
                Like the others, raised when the block starts or ends, not by this call.
        """
        return _Borrow(self, field)

    def process(self, field: str, function: Callable[[Any], Any]) -> Any:
        """Call a function on a numpy field, without a copy when possible.

        If a write happened during the call, the function is called again: once more on the shared
        memory, then on a copy. It runs up to 3 times, and only the result of the last call is
        returned.

        Args:
            field: The name of a numpy field.
            function: Called with the array, read-only; it must not keep it.

        Returns:
            What the function returned.

        Raises:
            TypeError, IBError: As for borrow(), except that a write is never an error. An
                exception of the function is raised as it is, and the function is not called again.
        """
        info = self._numpy_field(field)
        call = _Process(function, info)
        context = ffi.new_handle(call)

        # Counted as a block of borrow(): the function may close the node.
        self._node.borrowed()
        try:
            code = lib.ib_process_numpy(
                self._topic,
                info.name,
                info.desc,
                lib.ib_python_process,
                context,
                call.address,
                call.copy.nbytes,
                self._is_none,
            )
            refusal = None if code == IB_OK else exception_for(code, info.where)
        finally:
            self._node.released()

        if call.error is not None:
            raise call.error
        if refusal is not None:
            raise refusal

        return call.result

    # ---- Private: the topic of the C library and its fields ----

    def _open_topic(self):
        """Return the ib_topic_t of the topic.

        Raises:
            IBHostAbsentError: If the node is closed.
        """
        if self._node.node is None:
            raise IBHostAbsentError(f"The topic {self._name!r}: its node is closed")

        return self._topic

    def _need_host(self):
        """Refuse a call that names no field as the library refuses the others.

        Raises:
            IBHostAbsentError: If the host is not there.
        """
        self._open_topic()
        if not self.available:
            raise self._error(lib.IB_ERR_HOST_ABSENT)

    def _seconds(self, function):
        """Return the time that ib_topic_age or ib_topic_delay gives; 0.0 after node.close().

        Args:
            function: The C function.
        """
        if self._node.node is None:
            return 0.0

        seconds = ffi.new("double*")
        code = function(self._topic, seconds)
        if code != IB_OK:
            raise self._error(code)

        return seconds[0]

    def _error(self, code, field=None):
        """Return the exception of a call on the topic.

        Args:
            code: The code of the call.
            field: The name of the field concerned, if there is one.
        """
        where = f"The topic {self._name!r}"
        if field is not None:
            where += f", field {field!r}"

        return exception_for(code, where)

    def _field(self, field):
        """Return what the object remembers about a field, as the topic has it now.

        The library is asked each time. The host of a topic may have come back with other fields
        since the last call, and nothing else tells: the library finds the new host by itself.

        Args:
            field: The name of the field.

        Returns:
            The _Field of the field.

        Raises:
            TypeError: If the name is not a str.
            IBHostAbsentError: If the host is not there.
            IBUnknownFieldError: If there is no such field.
        """
        topic = self._open_topic()
        name = field_name(field)
        code = lib.ib_field_kind(topic, name, self._kind, self._declared)
        if code != IB_OK:
            raise self._error(code, field)

        kind = self._kind[0]
        desc = b""
        capacity = 0
        if kind == lib.SM_KIND_NUMPY:
            code = lib.ib_numpy_desc(topic, name, self._numpy_desc)
            desc = ffi.buffer(self._numpy_desc)[:]
        elif kind == lib.SM_KIND_LIST:
            code = lib.ib_list_desc(topic, name, self._list_desc, self._count)
            desc = ffi.buffer(self._list_desc)[:]
            capacity = self._count[0]
        if code != IB_OK:
            raise self._error(code, field)

        description = (kind, self._declared[0], desc, capacity)
        info = self._fields.get(field)
        if info is None or info.description != description:
            where = f"The topic {self._name!r}, field {field!r}"
            info = self._fields[field] = _Field(name, where, description)

        return info

    def _numpy_field(self, field):
        """Return what the object remembers about a numpy field.

        Args:
            field: The name of the field.

        Returns:
            The _Field of the field.

        Raises:
            TypeError: If the name is not a str.
            IBError: If there is no such field, or if it is not a numpy field.
        """
        info = self._field(field)
        if info.kind != lib.SM_KIND_NUMPY:
            text = f"{info.where}: not a numpy field"
            raise sharedmemory_error(lib.SM_ERR_TYPE_MISMATCH, text)

        return info

    # ---- Private: reading one field ----
    # One method per kind, chosen once per field (_READ). Each takes the _Field, and returns a
    # plain Python value, or None for a field that holds none; it raises the IBError of a read that
    # failed.

    def _read_number(self, info):
        """Read an int, a bool or a float field."""
        cell = info.cell
        is_none = self._is_none
        code = info.c_read(self._topic, info.name, cell, is_none)
        if code != IB_OK:
            raise exception_for(code, info.where)

        return None if is_none[0] else cell[0]

    def _read_string(self, info):
        """Read a string field."""
        length = self._used
        is_none = self._is_none

        # A buffer too small: the library says the length, and the read is done again. The larger
        # buffer is kept for the next reads.
        while True:
            text = self._text
            code = lib.ib_read_string(self._topic, info.name, text, len(text), length, is_none)
            if (
                code != lib.IB_ERR_SHAREDMEMORY
                or lib.ib_last_sm_error() != lib.SM_ERR_SIZE_OVERFLOW
            ):
                break
            self._text = ffi.new("char[]", length[0] + 1)

        if code != IB_OK:
            raise exception_for(code, info.where)

        if is_none[0]:
            return None

        return ffi.unpack(text, length[0]).decode()

    def _read_numpy(self, info):
        """Read a numpy field into a new array."""
        array = numpy_empty(info.dtype, info.shape)
        data = ffi.from_buffer(array)
        code = lib.ib_read_numpy(
            self._topic, info.name, info.desc, data, array.nbytes, self._is_none
        )
        if code != IB_OK:
            raise exception_for(code, info.where)

        return None if self._is_none[0] else array

    def _read_list(self, info):
        """Read a list or tuple field with declared elements."""
        values = info.values
        count = self._count
        is_none = self._is_none
        code = lib.ib_read_list(
            self._topic, info.name, info.desc, values, info.capacity, count, is_none
        )
        if code != IB_OK:
            raise exception_for(code, info.where)

        if is_none[0]:
            return None

        items = ffi.unpack(values, count[0])

        return tuple(items) if info.is_tuple else items

    def _read_container(self, info):
        """Read a dict field, or a list or tuple field without declared elements."""
        return read_field(self._topic, info, self._scratch)

    # ---- Private: writing one field ----
    # One method per kind, chosen once per field (_WRITE). Each takes the ib_topic_t, the _Field
    # and the value, and returns the code of the library. A value that the field cannot hold raises
    # TypeError, OverflowError, AttributeError, UnicodeError or ValueError: the caller turns them
    # into one error (_REFUSED).

    def _write_int(self, topic, info, value):
        """Write an int field, signed or not."""
        return info.c_write(topic, info.name, as_int(value))

    def _write_bool(self, topic, info, value):
        """Write a bool field."""
        return info.c_write(topic, info.name, as_bool(value))

    def _write_float(self, topic, info, value):
        """Write a float field."""
        return info.c_write(topic, info.name, value)

    def _write_string(self, topic, info, value):
        """Write a string field."""
        text = value.encode()

        return lib.ib_write_string(topic, info.name, text, len(text))

    def _write_numpy(self, topic, info, value):
        """Write a numpy field."""
        desc, array = numpy_block(value, info)

        return lib.ib_write_numpy(topic, info.name, desc, ffi.from_buffer(array), array.nbytes)

    def _write_list(self, topic, info, value):
        """Write a list or tuple field with declared elements."""
        values, count = self._list_values(info, value)

        return lib.ib_write_list(topic, info.name, info.desc, values, count)

    def _write_container(self, topic, info, value):
        """Write a dict field, or a list or tuple field without declared elements."""
        return write_field(topic, info, value, self._scratch)

    def _list_values(self, info, value):
        """Return a list or a tuple as C wants it.

        Args:
            info: The _Field of a list or tuple field with declared elements.
            value: The elements: a list, a tuple, a range...

        Returns:
            A pair (values, count): a C array of the elements, and their number.

        Raises:
            TypeError: If value is not iterable, or holds an element of another type than the
                field's.
            OverflowError: If an element does not fit the type of the field's elements.
        """
        desc = info.desc

        # list(): a number is refused here, where cffi would make an array of that many zeros.
        items = list(value)
        if desc.type == lib.SM_TYPE_INT:
            items = [as_int(item) for item in items]
        elif desc.type == lib.SM_TYPE_BOOL:
            items = [as_bool(item) for item in items]
        values = ffi.new(info.array_type, items)

        # cffi checks every element but one case: a number too large for 32 bits silently becomes
        # infinity.
        if desc.type == lib.SM_TYPE_FLOAT and desc.width == 32:
            for item, stored in zip(items, values):
                if math.isinf(stored) and not math.isinf(item):
                    raise OverflowError(f"{item} does not fit a float of 32 bits")

        return values, len(items)

    # ---- Private: several fields together ----

    def _write_group(self, function, values):
        """Write several fields in one call of the C library.

        Args:
            function: lib.ib_write_group or lib.ib_write_all.
            values: A dict {name: value}.

        Raises:
            TypeError: If values is not a dict, or holds a name that is not a str.
            ValueError: If one of the values is None.
            IBError: If the host is not there, if a field does not exist or cannot hold its value.
        """
        topic = self._open_topic()
        if not isinstance(values, dict):
            raise TypeError("the fields to write are given as a dict: {name: value}")
        if any(value is None for value in values.values()):
            raise ValueError("cannot write None; use a sentinel value instead")
        for field in values:
            field_name(field)

        keep = []
        infos = [self._field(field) for field in values]
        items = ffi.new("sm_item_t[]", max(len(values), 1))
        for index, (info, value) in enumerate(zip(infos, values.values())):
            try:
                items[index] = self._item(info, value, keep)
            except _REFUSED:
                raise _refused(info, value) from None

        code = function(topic, items, len(values))
        if code == lib.IB_ERR_HOST_ABSENT:
            raise self._error(code)
        if code != IB_OK:
            raise self._group_error(code, items, infos)

    def _group_error(self, code, entries, infos):
        """Return the exception of a group read or write; its text names the first field refused.

        Args:
            code: The code of the call.
            entries: The sm_item_t or the sm_slot_t of the group.
            infos: The _Field of each.
        """
        for entry, info in zip(entries, infos):
            if entry.err != lib.SM_ERR_OK:
                return exception_for(code, info.where)

        return self._error(code)

    def _item(self, info, value, keep):
        """Return one field and its value as an item of a group write.

        Args:
            info: The _Field of the field.
            value: The value to write.
            keep: A list that receives what the item points to: it must live until the write.

        Returns:
            An sm_item_t.

        Raises:
            IBSharedMemoryError: If a value in a dict or a list is refused.
            TypeError, OverflowError, AttributeError, UnicodeError, ValueError: As for the methods
                that write one field.
        """
        kind = info.kind
        name = info.name

        if kind == lib.SM_KIND_INT:
            return lib.sm_item_int(name, as_int(value))
        if kind == lib.SM_KIND_UINT:
            return lib.sm_item_uint(name, as_int(value))
        if kind == lib.SM_KIND_BOOL:
            return lib.sm_item_bool(name, as_bool(value))
        if kind == lib.SM_KIND_FLOAT:
            return lib.sm_item_float(name, value)
        if kind == lib.SM_KIND_STRING:
            text = ffi.new("char[]", value.encode())
            keep.append(text)
            return lib.sm_item_string(name, text, len(text) - 1)
        if kind == lib.SM_KIND_NUMPY:
            desc, array = numpy_block(value, info)
            data = ffi.from_buffer(array)
            keep.extend((desc, array, data))
            return lib.sm_item_numpy(name, desc, data, array.nbytes)
        if kind == lib.SM_KIND_LIST:
            values, count = self._list_values(info, value)
            keep.append(values)
            return lib.sm_item_list(name, info.desc, values, count)

        code, buffer, size = encode(info.tag, value)
        if code != lib.SM_ERR_OK:
            raise sharedmemory_error(code, info.where)
        keep.append(buffer)

        return _CONTAINER_ITEM[kind](name, buffer, size)

    def _slot(self, info, size, keep):
        """Return one field and where C puts its value, as a slot of a group read.

        Args:
            info: The _Field of the field.
            size: The size of the buffer for a string, a dict, a list or tuple without elements.
            keep: A list that receives where the value of the slot is: it must live until the
                values are taken out with _slot_value.

        Returns:
            An sm_slot_t.
        """
        kind = info.kind
        name = info.name

        if kind in _NUMBERS:
            ctype, _, _, make = _NUMBERS[kind]
            value = ffi.new(ctype)
            keep.append(value)
            return make(name, value)
        if kind == lib.SM_KIND_STRING:
            buffer = ffi.new("char[]", size)
            keep.append(buffer)
            return lib.sm_slot_string(name, buffer, size)
        if kind == lib.SM_KIND_NUMPY:
            array = numpy_empty(info.dtype, info.shape)
            data = ffi.from_buffer(array)
            keep.append((array, data))
            return lib.sm_slot_numpy(name, info.desc, data, array.nbytes)
        if kind == lib.SM_KIND_LIST:
            keep.append(info.values)
            return lib.sm_slot_list(name, info.desc, info.values, info.capacity)

        buffer = ffi.new("uint8_t[]", size)
        keep.append(buffer)
        return _CONTAINER_SLOT[kind](name, buffer, size)

    def _slot_value(self, info, used, where):
        """Return the Python value that a group read left in a slot.

        Args:
            info: The _Field of the field.
            used: What the slot says was used: bytes, or elements for a list.
            where: What _slot put in `keep` for this slot.

        Returns:
            A plain Python value.
        """
        kind = info.kind

        if kind in _NUMBERS:
            return where[0]
        if kind == lib.SM_KIND_STRING:
            return ffi.unpack(where, used).decode()
        if kind == lib.SM_KIND_NUMPY:
            return where[0]
        if kind == lib.SM_KIND_LIST:
            items = ffi.unpack(where, used)
            return tuple(items) if info.is_tuple else items

        return decode(where, used, info.tag, self._scratch, info.where)


# Which method reads and which writes a field of each kind, and the kinds whose value topic["name"]
# gives as a FieldDict or a FieldList.
_READ = {
    lib.SM_KIND_INT: Topic._read_number,
    lib.SM_KIND_UINT: Topic._read_number,
    lib.SM_KIND_BOOL: Topic._read_number,
    lib.SM_KIND_FLOAT: Topic._read_number,
    lib.SM_KIND_STRING: Topic._read_string,
    lib.SM_KIND_NUMPY: Topic._read_numpy,
    lib.SM_KIND_LIST: Topic._read_list,
    lib.SM_KIND_DICT: Topic._read_container,
    lib.SM_KIND_MIXED_LIST: Topic._read_container,
    lib.SM_KIND_MIXED_TUPLE: Topic._read_container,
}
_WRITE = {
    lib.SM_KIND_INT: Topic._write_int,
    lib.SM_KIND_UINT: Topic._write_int,
    lib.SM_KIND_BOOL: Topic._write_bool,
    lib.SM_KIND_FLOAT: Topic._write_float,
    lib.SM_KIND_STRING: Topic._write_string,
    lib.SM_KIND_NUMPY: Topic._write_numpy,
    lib.SM_KIND_LIST: Topic._write_list,
    lib.SM_KIND_DICT: Topic._write_container,
    lib.SM_KIND_MIXED_LIST: Topic._write_container,
    lib.SM_KIND_MIXED_TUPLE: Topic._write_container,
}
_WRAPPED = (lib.SM_KIND_LIST, lib.SM_KIND_DICT, lib.SM_KIND_MIXED_LIST)


def _read_only(info, data):
    """Return a read-only array over the bytes of a numpy field: no copy is made.

    Args:
        info: The _Field of the field.
        data: The buffer of its bytes.
    """
    array = numpy_view(info.dtype, info.shape, data)
    array.flags.writeable = False

    return array


def _refused(info, value):
    """Return the one error of a Python value that a field cannot hold.

    Args:
        info: The _Field of the field.
        value: The value that was refused.

    Returns:
        An IBSharedMemoryError, SM_ERR_TYPE_MISMATCH, whose text names the field and the type of
        the value.
    """
    text = f"{info.where}: cannot store this {type(value).__name__}"
    return sharedmemory_error(lib.SM_ERR_TYPE_MISMATCH, text)
