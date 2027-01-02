# The module `ironbark`

<!-- test: run node/monitor -->
```python
import ironbark
```

| | |
|---|---|
| `ironbark.Node` | a node: this page |
| `ironbark.Topic` | a topic, given by `node[name]`: [below](#topic-object) |
| `ironbark.silence_warnings` | [below](#silence_warnings) |
| `ironbark.IBError` and its classes | the errors: [IBError](IBError.md) |
| `ironbark.__version__` | the version of the package, a `str` |

# Node Object

A node: the topics it hosts, and the topics it is a guest of. A node and its topics are used by one thread, the one that
created the node.

<!-- test: run node/monitor -->
```python
import ironbark

with ironbark.Node(name="monitor") as node:          # closed at the end of the block
    node.host("battery", {
        "version": 2,
        "name": "battery",
        "fields": [{"name": "level", "type": "int", "default": 100}],
    })
    node.guest("goal")
    print(node["battery"]["level"], node["goal"].available)
```
<!-- test: prints node/monitor -->
```text
100 False
```

## Constructor

<!-- test: signature Node.__init__ -->
```python
def __init__(file=None, *, name=None) -> None
```

Create a node from its JSON file, or with no topic.

<!-- not tested: two forms of one call; the other pages run both -->
```python
node = ironbark.Node("monitor.json")      # from the node file: see JSON
node = ironbark.Node(name="monitor")      # with no topic: add them with host and guest
```

With a file, every topic that it lists is created or opened. If one of them can't be, none is, and there is no node.

On a machine that has a file `~/.ironbark/bridge.json`, a node also starts the bridge if none runs: see
[Several machines](Several-machines.md).

**Arguments**:

- `file` _str, bytes or os.PathLike, optional_ - the path of the node file: see [JSON](JSON.md)
- `name` _str, optional_ - instead of a file, the name of the node: a letter, then letters, digits or `_`; 25 characters at most

**Raises**:

- `TypeError` - a file and a name are both given, or neither
- `IBInvalidFileError` - the file is missing, or breaks a rule of [JSON](JSON.md)
- `IBNameMismatchError` - a definition has another name than its topic
- `IBAlreadyHostedError` - another running node hosts one of the topics
- `IBInvalidNameError` - `name` is not a valid name
- `IBSharedMemoryError` - SharedMemory refuses a definition; the text says which key and why

## host

<!-- test: signature Node.host -->
```python
def host(name, definition) -> None
```

Create a topic and host it.

**Arguments**:

- `name` _str_ - the name of the topic
- `definition` _str, bytes, os.PathLike or dict_ - the path of the file of its definition, or the same content as a dict. Both are complete: with `version`, and with `name`, which is the name of the topic

**Raises**:

- `TypeError` - the name is not a str, or the definition is neither a path nor a dict
- `ValueError` - the node is closed
- `IBTopicExistsError` - the node already has a topic of this name
- `IBAlreadyHostedError` - another running node hosts this topic
- `IBInvalidNameError`, `IBInvalidFileError`, `IBNameMismatchError`, `IBSharedMemoryError` - as for the constructor

## guest

<!-- test: signature Node.guest -->
```python
def guest(name) -> None
```

Open a topic as a guest. It succeeds whether the host is there or not.

**Arguments**:

- `name` _str_ - the name of the topic

**Raises**:

- `TypeError` - the name is not a str
- `ValueError` - the node is closed
- `IBTopicExistsError` - the node already has a topic of this name
- `IBInvalidNameError` - not a valid name of a topic

## Getting a topic

<!-- not tested: the form of a call; the other blocks run it -->
```python
topic = node[name]
```

Give a [Topic](#topic-object) of the node, whether its host is there or not. The same name gives the same object each time.

**Raises**:

- `TypeError` - the name is not a str
- `ValueError` - the node is closed
- `IBUnknownTopicError` - the node neither hosts this topic nor is a guest of it

## close

<!-- test: signature Node.close -->
```python
def close() -> None
```

Close the node and all its topics. The topics that it hosts stop: their guests see that the host is not there. A second
call does nothing. A node that is forgotten is closed when Python frees it, or at the end of the program.

# Topic Object

A topic of a node, hosted or not. Given by `node[name]`, never made directly. A host and a guest have the same methods.
The topic ends with its node: after `node.close()` it is a topic whose host is not there.

When the host is not there, every call that reads or writes raises `IBHostAbsentError` at once. When the host is back, the
next call finds it. See [Processes](Processes.md).

The examples below use this topic:

<!-- test: run topic/monitor -->
```python
import ironbark

node = ironbark.Node(name="monitor")
node.host("battery", {
    "version": 2,
    "name": "battery",
    "fields": [
        {"name": "level", "type": "int", "default": 100},
        {"name": "voltage", "type": "float"},
        {"name": "cells", "type": "list", "elements": {"type": "float"}, "max_length": 8, "default": [4.1, 4.1, 4.2]},
        {"name": "limits", "type": "dict", "max_size": 256, "default": {"low": 20}},
        {"name": "image", "type": "numpy", "dtype": "uint8", "shape": [48, 64]},
    ],
})
topic = node["battery"]
```

## Reading and writing one field

<!-- test: run topic/monitor -->
```python
level = topic["level"]
topic["level"] = 80
```

`topic[field]` returns a copy of the value, or `None` for a field that was never written and has no default.
`topic[field] = value` writes the field. `None` can't be written.

A dict or a list returned by `topic[field]` remembers where it comes from. Assigning one of its keys or elements is
written to the topic, and the rest of the field is kept:

<!-- test: run topic/monitor -->
```python
topic["limits"]["high"] = 90
topic["cells"][0] = 4.0
```

On a dict, `update`, `|=` and `setdefault` reach the topic too. Any other change made in place (`append`, `pop`, `del`,
`sort`...) stays in the copy, with an `IBCopyWarning`. A change one level further down stays in the copy without a
warning: for `topic["limits"]["range"][0] = 5`, write the key instead, `topic["limits"]["range"] = [5, 90]`.

A list without `elements` is written back whole, from the copy: a change made meanwhile by another program is lost.

**Raises**:

- `TypeError` - the name of the field is not a str
- `ValueError` - the value is `None`
- `IBHostAbsentError` - the host is not there
- `IBUnknownFieldError` - the topic has no such field
- `IBSharedMemoryError` - the field can't hold the value: another type, or too large

## get

<!-- test: signature Topic.get -->
```python
def get(field, default=None)
```

Read one field, or give a default when the host is not there.

<!-- test: run topic/monitor -->
```python
level = topic.get("level", default=0)
```

**Arguments**:

- `field` _str_ - the name of the field
- `default` _optional_ - what to return when the host is not there

**Raises**:

- the errors of `topic[field]`, except `IBHostAbsentError`

## keys

<!-- test: signature Topic.keys -->
```python
def keys() -> list
```

Return the names of the fields, in the order of the definition.

**Raises**:

- `IBHostAbsentError` - the fields of a topic are known only while its host is there

## read

<!-- test: signature Topic.read -->
```python
def read(fields=None) -> dict
```

Read several fields together, all of the same moment. Reading them one after the other does not give that: a write may
come in between.

<!-- test: run topic/monitor -->
```python
values = topic.read(["level", "voltage"])       # {'level': 80, 'voltage': None}
values = topic.read()                           # every field
```

**Arguments**:

- `fields` _list, optional_ - the names of the fields; `None` for every field

**Returns**:

- `dict` - `{name: value}`, with plain dicts and lists; `None` for a field that holds none

**Raises**:

- `TypeError` - `fields` is a str: one field is `topic["level"]`
- `IBHostAbsentError`, `IBUnknownFieldError`, `IBSharedMemoryError` - as for one field

## write

<!-- test: signature Topic.write -->
```python
def write(values) -> None
```

Write several fields together. A reader that uses `read` gets all the old values or all the new ones. If one value is
refused, nothing is written.

<!-- test: run topic/monitor -->
```python
topic.write({"level": 79, "voltage": 12.3})
```

**Arguments**:

- `values` _dict_ - `{name: value}`

**Raises**:

- `TypeError` - `values` is not a dict
- `ValueError` - one of the values is `None`
- `IBHostAbsentError`, `IBUnknownFieldError`, `IBSharedMemoryError` - as for one field

## write_all

<!-- test: signature Topic.write_all -->
```python
def write_all(values) -> None
```

Write every field of the topic together. As `write`, and a missing field is an error (`IBSharedMemoryError`, with
`SM_ERR_PARTIAL_WRITE`).

**Arguments**:

- `values` _dict_ - `{name: value}`, with every field

## update

<!-- test: signature Topic.update -->
```python
def update(field, value, first=0) -> None
```

Change a part of a field and keep the rest. Two programs can each update their own part of the same field.

<!-- test: run topic/monitor -->
```python
topic.update("limits", {"low": 15, "high": 95})     # a dict: sets these keys
topic.update("cells", [4.0, 4.1], first=1)          # a list: replaces elements 1 and 2
```

**Arguments**:

- `field` _str_ - the name of a field of type `dict`, or of a `list` or `tuple` with `elements`
- `value` _dict, list or tuple_ - the keys to set, or the new elements
- `first` _int, optional_ - for a list or a tuple, the position of the first element to replace

**Raises**:

- `ValueError` - `first` is negative
- `IBSharedMemoryError` - a field of another type, or elements that go past the end of the stored list
- `IBHostAbsentError`, `IBUnknownFieldError` - as for one field

## borrow

<!-- test: signature Topic.borrow -->
```python
def borrow(field)
```

Give a numpy field without a copy, for the time of a `with` block.

<!-- test: run topic/monitor -->
```python
with topic.borrow("image") as view:
    total = int(view.sum())
```

`view` is the shared memory itself, read-only, for use inside the block only. If a write happens during the block, leaving
it raises `IBSharedMemoryError` with `SM_ERR_TORN_READ`: what was computed is to be thrown away. `process` does that for
you.

**Arguments**:

- `field` _str_ - the name of a numpy field

## process

<!-- test: signature Topic.process -->
```python
def process(field, function)
```

Call a function on a numpy field, without a copy when possible.

<!-- test: run topic/monitor -->
```python
total = topic.process("image", lambda image: int(image.sum()))
```

If a write happened during the call, the function is called again: up to 3 times, the last one on a copy. Only the result
of the last call is returned.

**Arguments**:

- `field` _str_ - the name of a numpy field
- `function` - called with the array, read-only; it must not keep it

**Returns**:

- what the function returned

## available

<!-- test: signature Topic.available -->
```python
topic.available -> bool
```

Tell whether the host is there now. One look: it does not wait, and an absent host is an answer, not an error. Always
`True` for a topic that the node hosts, until the node is closed.

## age

<!-- test: signature Topic.age -->
```python
topic.age -> float
```

For a guest of a topic of another machine: how long ago, in seconds, that machine was last heard. `0.0` when there is
nothing to measure. See [How old is a value](Several-machines.md#how-old-is-a-value).

## delay

<!-- test: signature Topic.delay -->
```python
topic.delay -> float
```

The longest time, in seconds, that the values take between the machine of the host and another one. For a host: to its
slowest guest. For a guest: from its host. `0.0` when there is nothing to measure. See
[How old is a value](Several-machines.md#how-old-is-a-value).

# silence_warnings

<!-- test: signature silence_warnings -->
```python
def silence_warnings(silent=True) -> None
```

Stop the lines `sharedmemory warning ...` for the whole program, or let them through again. Errors are still raised. See
[Warnings](IBError.md#warnings).

**Arguments**:

- `silent` _bool, optional_ - `True` to stop them, `False` to let them through again
