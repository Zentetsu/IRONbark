"""IRONBark: nodes that share topics, on top of SharedMemory 2.

The Python API is built on the C library (ironbark._core).

    import ironbark

    # A node hosts topics: it creates them. Another program is a guest of them.
    with ironbark.Node("robot.json") as node:
        camera = node["camera"]
        camera["tick"] = 42                              # one field
        camera.write({"tick": 43, "state": "moving"})    # several fields together

    with ironbark.Node(name="viewer") as node:
        node.guest("camera")
        camera = node["camera"]
        if camera.available:                             # is the host there?
            print(camera.read())                         # every field, all from the same moment
        print(camera.get("tick", default=0))             # the default when the host is not there

The JSON files are described in docs/spec/2 - JSON Files.md, the types of the fields in the JSON
Format spec of SharedMemory 2.

    field type in the definition        Python value
    int                                 int
    bool                                bool
    float                               float
    string                              str
    numpy                               numpy.ndarray (topic["f"] is a copy; topic.borrow and
                                        topic.process read without one)
    list / tuple with "elements"        list / tuple of int, float or bool
    list / tuple without, dict          list / tuple / dict of anything above, None included,
                                        nested up to 64 levels

A field never written and without a default reads None. The errors are IBError and its classes
(ironbark.errors). When a guest loses its host, SharedMemory prints one line on the error
output: ironbark.silence_warnings() stops it. No call waits. A node and its topics are used
by one thread.

The modules of the package:

    _node       the class Node
    _topic      the class Topic: reading and writing the fields
    _fields     what topic["name"] gives for a dict or a list field: one that writes through
    _codec      the bytes of a dict field, or of a list or tuple field without declared elements
    _values     the small conversions between Python values and C values
    _dtypes     numpy dtypes and the library's dtype tags; the only module that imports numpy
                at its top
    _runtime    what is set up at import: the paths of the cleanup utility and of the
                bridge; silence_warnings()
    errors      the exceptions
    _core       the C library, compiled by cffi (bindings/python/build_ffi.py)
"""

from ironbark import _runtime, errors
from ironbark._node import Node
from ironbark._runtime import silence_warnings
from ironbark._topic import Topic
from ironbark.errors import *  # noqa: F403

__all__ = ["Node", "Topic", "silence_warnings", *errors.__all__]

# The public names say where a program finds them: ironbark.Node, not ironbark._node.Node.
for _public in (Node, Topic, silence_warnings):
    _public.__module__ = __name__
del _public

try:
    from importlib.metadata import version as _version

    __version__ = _version("IRONbark")
except Exception:  # not installed: run from the source tree
    __version__ = "0+unknown"

_runtime.set_cleanup_path()
_runtime.set_bridge_path()
