"""A node in Python: the class Node.

Every method calls the C library (ironbark._core) and turns its codes into exceptions
(ironbark.errors). The fields of a topic are read and written in ironbark._topic.
"""

import contextlib
import json
import os
import tempfile
import weakref
from collections.abc import Iterator
from typing import Any

from ironbark._core import ffi, lib
from ironbark._topic import Topic
from ironbark.errors import IBInvalidFileError, IBInvalidNameError, exception_for

IB_OK = lib.IB_OK


class _Handle:
    """The ib_node_t of a node, shared by the Node and its topics, which end with it.

    Apart from Node, so that a topic that is kept keeps the node of the C library, and a program
    that forgets the Node and its topics closes it.

    Attributes:
        node: The ib_node_t*; None once closed.
        borrows: The borrow() blocks of its topics that are open.
        leaving: The ib_node_t* that close() left for the last of these blocks to close: their
            views are in the memory of its topics.
    """

    __slots__ = ("node", "borrows", "leaving", "_finalizer", "__weakref__")

    def __init__(self, node):
        """Take an ib_node_t, to close it.

        Args:
            node: An ib_node_t* given by ib_node_load or ib_node_create.
        """
        self.node = node
        self.borrows = 0
        self.leaving = None
        # A node that is forgotten without close() is closed when Python frees the object, or at
        # exit.
        self._finalizer = weakref.finalize(
            self, _close_forgotten, node, os.getpid(), weakref.ref(self)
        )

    def close(self):
        """Close the node now, or at the end of the last borrow() block. Twice is fine."""
        node = self.node
        if node is None:
            return

        self.node = None
        self.leaving = node
        if not self.borrows:
            self._leave()

    def borrowed(self):
        """Count a borrow() block that starts."""
        self.borrows += 1

    def released(self):
        """Count a borrow() block that ends: the last one closes a node that is to be closed."""
        self.borrows -= 1
        if self.leaving is not None and not self.borrows:
            self._leave()

    def _leave(self):
        """Close the node of the C library, unless the end of the program already did."""
        node = self.leaving
        self.leaving = None
        if self._finalizer.detach() is not None:
            lib.ib_node_close(node)


class Node:
    """A node: the topics it hosts, and the topics it is a guest of.

        ironbark.Node("robot.json")     from the node file
        ironbark.Node(name="robot")     with no topic

        node.host(name, definition)     creates a topic and hosts it
        node.guest(name)                opens a topic as a guest
        node[name]                      gives a topic (ironbark.Topic)
        node.close()                    also done by `with`, and when the node is forgotten

    A node and its topics are used by one thread, the one that created the node.
    """

    def __init__(
        self, file: str | bytes | os.PathLike | None = None, *, name: str | None = None
    ) -> None:
        """Create a node from its JSON file, or with no topic.

        Args:
            file: The path of the node file (docs/spec/2 - JSON Files.md). Every topic it lists is
                created or opened; if one can't be, none is.
            name: Instead of a file, the name of the node: letters, digits and `_`, a letter first,
                25 characters at most.

        Raises:
            TypeError: If both a file and a name are given, or neither, or if name is not a str.
            IBInvalidFileError: If the file is missing, unreadable or badly formed.
            IBNameMismatchError: If a definition has another name than its topic.
            IBAlreadyHostedError: If a running node hosts one of the topics.
            IBInvalidNameError: If name is not a valid name.
            IBSharedMemoryError: If SharedMemory refuses a definition.
        """
        if (file is None) == (name is None):
            raise TypeError("Node() takes a file or name=, one of the two")

        node = ffi.new("ib_node_t**")
        if name is None:
            code = lib.ib_node_load(_path(file), node)
        else:
            code = lib.ib_node_create(_name(name, "node"), node)
        if code != IB_OK:
            raise _refusal(code)

        self._handle = _Handle(node[0])
        # The topics given so far: node["camera"] gives the same object each time.
        self._topics = {}

    def __repr__(self) -> str:
        """Return a short description that says whether the node is open."""
        return f"<ironbark.Node {'closed' if self._handle.node is None else 'open'}>"

    def __enter__(self) -> "Node":
        """Return the node itself: `with ironbark.Node("robot.json") as node:`."""
        return self

    def __exit__(self, *exc: object) -> None:
        """Close the node at the end of the `with` block, whatever happened in it."""
        self.close()

    def close(self) -> None:
        """Close the node and all its topics. Closing twice is fine.

        The topics it hosts stop: their guests see that the host is not there. Its own topics
        answer from then on as topics whose host is not there. Inside a borrow() block, the topics
        stop when the block ends: the view of the block is their memory.
        """
        self._topics.clear()
        self._handle.close()

    def host(self, name: str, definition: str | bytes | os.PathLike | dict[str, Any]) -> None:
        """Create a topic and host it.

        Args:
            name: The name of the topic.
            definition: The path of the file of its definition, or the same thing as a dict: a
                SharedMemory schema, with its version, and its name, which is the name of the
                topic.

        Raises:
            TypeError: If name is not a str, or definition neither a path nor a dict.
            ValueError: If the node is closed.
            IBTopicExistsError: If the node has a topic of this name already.
            IBInvalidNameError: If name is not a valid name.
            IBInvalidFileError: If the file is missing, unreadable or badly formed, or if the dict
                is not JSON.
            IBNameMismatchError: If the definition has another name.
            IBAlreadyHostedError: If a running node hosts the topic.
            IBSharedMemoryError: If SharedMemory refuses the definition.
        """
        node = self._open_node()
        encoded = _name(name, "topic")
        with _definition_path(name, definition) as path:
            code = lib.ib_node_host(node, encoded, path)
        if code != IB_OK:
            raise _refusal(code)

    def guest(self, name: str) -> None:
        """Open a topic as a guest, whether its host is there or not.

        Args:
            name: The name of the topic.

        Raises:
            TypeError: If name is not a str.
            ValueError: If the node is closed.
            IBTopicExistsError: If the node has a topic of this name already.
            IBInvalidNameError: If name is not a valid name.
        """
        code = lib.ib_node_guest(self._open_node(), _name(name, "topic"))
        if code != IB_OK:
            raise _refusal(code)

    def __getitem__(self, name: str) -> Topic:
        """Give a topic of the node: `node["camera"]`.

        Args:
            name: The name of the topic.

        Returns:
            The topic, whether its host is there or not. It ends with the node.

        Raises:
            TypeError: If name is not a str.
            ValueError: If the node is closed.
            IBUnknownTopicError: If the node neither hosts the topic nor is a guest of it.
        """
        node = self._open_node()
        if not isinstance(name, str):
            raise TypeError(f"the name of a topic is a str, not {type(name).__name__}")

        topic = self._topics.get(name)
        if topic is None:
            found = ffi.new("ib_topic_t**")
            # C would read a name up to its NUL character, and find another topic.
            code = lib.IB_ERR_UNKNOWN_TOPIC
            if "\0" not in name:
                code = lib.ib_node_topic(node, name.encode(errors="surrogatepass"), found)
            if code != IB_OK:
                text = f"The node neither hosts a topic {name!r} nor is a guest of it"
                raise exception_for(code, text)
            topic = self._topics[name] = Topic(self._handle, found[0], name)

        return topic

    def _open_node(self):
        """Return the ib_node_t of the node.

        Raises:
            ValueError: If the node is closed.
        """
        if self._handle.node is None:
            raise ValueError("the node is closed")

        return self._handle.node


def _refusal(code: int) -> Exception:
    """Return the exception of a call that creates a node or a topic and was refused.

    Args:
        code: The code of the call.

    Returns:
        The exception; its text is the sentence of ib_last_error_message.
    """
    return exception_for(code, ffi.string(lib.ib_last_error_message()).decode(errors="replace"))


def _name(name: str, what: str) -> bytes:
    """Return the name of a node or of a topic as C wants it.

    Args:
        name: The name.
        what: "node" or "topic", for the message.

    Returns:
        The name as bytes: the C library says whether it is valid.

    Raises:
        TypeError: If the name is not a str.
        IBInvalidNameError: If the name has a NUL character: C would read the name up to it, and
            could find it valid.
    """
    if not isinstance(name, str):
        raise TypeError(f"the name of a {what} is a str, not {type(name).__name__}")
    if "\0" in name:
        raise IBInvalidNameError(f"{name!r} is not a valid name of a {what}")

    return name.encode(errors="surrogatepass")


def _path(path: str | bytes | os.PathLike) -> bytes:
    """Return the path of a file as C wants it.

    Args:
        path: The path.

    Returns:
        The path as bytes.

    Raises:
        TypeError: If it is not a path.
        IBInvalidFileError: If the path has a NUL character: C would read it up to there, and could
            open another file.
    """
    encoded = os.fsencode(path)
    if b"\0" in encoded:
        raise IBInvalidFileError(f"The file {path!r}: not a path, it has a NUL character")

    return encoded


@contextlib.contextmanager
def _definition_path(
    name: str, definition: str | bytes | os.PathLike | dict[str, Any]
) -> Iterator[bytes]:
    """Give the definition of a topic as the path of a file, which is what the C library reads.

    Args:
        name: The name of the topic, for the message.
        definition: The path of a JSON file, or a dict: a dict is written to a temporary file,
            removed at the end of the `with` block.

    Yields:
        The path as bytes.

    Raises:
        IBInvalidFileError: If the dict is not JSON (a NaN, a value of another type...).
    """
    if not isinstance(definition, dict):
        yield _path(definition)
        return

    try:
        text = json.dumps(definition, allow_nan=False)
    except (TypeError, ValueError, RecursionError) as error:
        raise IBInvalidFileError(
            f"The topic {name!r}: its definition is a dict that is not JSON: {error}"
        ) from None

    descriptor, path = tempfile.mkstemp(prefix="ironbark-", suffix=".json")
    try:
        with os.fdopen(descriptor, "w") as file:
            file.write(text)
        yield os.fsencode(path)
    finally:
        os.unlink(path)


def _close_forgotten(node, pid, forgotten):
    """Close a node that its program forgot to close.

    Not in a child made by os.fork(): the topics belong to the process that created them, and the
    child of a host must not end them for everybody.

    Args:
        node: The ib_node_t*.
        pid: The process that created the node.
        forgotten: A weak reference to the _Handle. At the end of the program the object can still
            be there, and used afterwards (an exit handler): it is closed too, so that it never
            gives the freed node to the library.
    """
    handle = forgotten()
    if handle is not None:
        handle.node = None
        handle.leaving = None

    if os.getpid() == pid:
        lib.ib_node_close(node)
