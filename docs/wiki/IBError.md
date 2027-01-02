# Errors

Every error of the library is an `ironbark.IBError`.

<!-- test: run errors/display -->
```python
import ironbark

node = ironbark.Node(name="display")
node.guest("battery")

try:
    level = node["battery"]["level"]
except ironbark.IBHostAbsentError:
    level = None                            # one error
except ironbark.IBError as error:
    print(error)                            # any other error of IRONBark
```

In C, each error is a code of type `ib_err_t`; `IB_OK` (`0x0`) is success. The text of an exception names the topic, the
field or the file concerned.

| Class | C code | Value |
|---|---|---|
| `IBError` | | the base class of all |
| `IBHostAbsentError` | `IB_ERR_HOST_ABSENT` | `0x100` |
| `IBAlreadyHostedError` | `IB_ERR_ALREADY_HOSTED` | `0x101` |
| `IBUnknownTopicError` | `IB_ERR_UNKNOWN_TOPIC` | `0x200` |
| `IBUnknownFieldError` | `IB_ERR_UNKNOWN_FIELD` | `0x201` |
| `IBNameMismatchError` | `IB_ERR_NAME_MISMATCH` | `0x202` |
| `IBInvalidFileError` | `IB_ERR_INVALID_FILE` | `0x203` |
| `IBTopicExistsError` | `IB_ERR_TOPIC_EXISTS` | `0x204` |
| `IBInvalidNameError` | `IB_ERR_INVALID_NAME` | `0x205` |
| `IBSharedMemoryError` | `IB_ERR_SHAREDMEMORY` | `0x300` |
| `MemoryError`, of Python | `IB_ERR_NO_MEMORY` | `0x400` |
| none: for C only | `IB_ERR_INVALID_ARGUMENT` | `0x401` |

Wrong arguments raise Python's own errors: `TypeError` for a name that is not a str, `ValueError` for a value of `None`, or
for a node that is closed.

## The host

| Class | When | What to do |
|---|---|---|
| `IBHostAbsentError` | A field is read or written, and the host is not there: not started, stopped or killed. | Try again later, or use `available` or `get`: [Processes](Processes.md). |
| `IBAlreadyHostedError` | A node hosts a topic that another running node already hosts. | Stop the other program, or choose another name. |

On several machines, a network that is down is also an absent host: the program sees no error of the network.

## The names and the files

| Class | When | What to do |
|---|---|---|
| `IBUnknownTopicError` | `node[name]`, and the node has no topic of this name. | Add the topic to the node file, or call `host` or `guest` first. |
| `IBUnknownFieldError` | The topic has no field of this name. | Look at `topic.keys()`. |
| `IBTopicExistsError` | `host` or `guest`, and the node already has a topic of this name. | Use `node[name]`. |
| `IBInvalidNameError` | A name given by a call is not valid: a letter, then letters, digits or `_`, 25 characters at most. Or it is one of the two names kept for the bridge. | Choose another name. |
| `IBInvalidFileError` | A JSON file is missing, is not JSON, or breaks a rule of the format. | Read the text: it names the file and the key. |
| `IBNameMismatchError` | The `name` in a definition is not the name of its topic. | Give both the same name. |

<!-- test: run files/shell -->
```python
In [1]: import ironbark

In [2]: ironbark.Node("monitor.json")
IBInvalidFileError: The file 'monitor.json' can't be opened: No such file or directory

In [3]: ironbark.Node(name="my node")
IBInvalidNameError: 'my node' is not a valid name of a node
```

## The values: IBSharedMemoryError
An error of SharedMemory that is none of the others. Its text holds the name of the code of SharedMemory, and its
attribute `sm_code` the number.

<!-- test: run values/monitor -->
```python
In [1]: import ironbark

In [2]: node = ironbark.Node(name="monitor")

In [3]: node.host("battery", {
   ...:     "version": 2,
   ...:     "name": "battery",
   ...:     "fields": [{"name": "level", "type": "int", "width": 8}],
   ...: })

In [4]: node["battery"]["level"] = 1000
IBSharedMemoryError: The topic 'battery', field 'level' [SM_ERR_TYPE_MISMATCH, 0x0205]

In [5]: try:
   ...:     node["battery"]["level"] = 1000
   ...: except ironbark.IBSharedMemoryError as error:
   ...:     print(hex(error.sm_code))
0x205
```

The codes that a program meets most often:

| `sm_code` | Name | When |
|---|---|---|
| `0x0105` | `SM_ERR_PERMISSION` | A guest writes in a topic that says `"consumer_write": false`; or the shared memory belongs to another user. |
| `0x010A` | `SM_ERR_PID_NAMESPACE` | The host runs in another container. |
| `0x0203` | `SM_ERR_INVALID_SCHEMA` | The definition of a topic is refused; the text says which key and why. |
| `0x0205` | `SM_ERR_TYPE_MISMATCH` | The field can't hold this value: another type, or a number too large. |
| `0x0207` | `SM_ERR_SHAPE_MISMATCH` | An array of another shape, or a tuple of another length, than declared. |
| `0x0303` | `SM_ERR_SIZE_OVERFLOW` | The value is larger than `max_size` or `max_length`. |
| `0x0305` | `SM_ERR_LOCK_TIMEOUT` | Another program was writing for too long: try again. |
| `0x0307` | `SM_ERR_PARTIAL_WRITE` | `write_all` without every field. |
| `0x0308` | `SM_ERR_TORN_READ` | A write happened during a `borrow`: throw away what was computed. |
| `0x0309` | `SM_ERR_TORN_FIELD` | A program died while it wrote this field: write it again. |

All of them: [the errors of SharedMemory](https://github.com/Zentetsu/SharedMemory/wiki/SMError).

# Warnings

Three kinds of lines may appear on the error output. None of them stops the program.

| The line | Who writes it | What it says | How to stop it |
|---|---|---|---|
| `sharedmemory warning 0x...: ...` | SharedMemory | A guest lost its host (`0x0103`, `0x0108`), or a remark on the definition when a topic is created (`0x0400`...). | `ironbark.silence_warnings()` |
| `IBCopyWarning: ...` | the Python package | A copy given by `topic[field]` was changed in a way that does not reach the topic. | Python's `warnings` module |
| `ironbark: warning: ...` | IRONBark | The bridge can't be started, or can't see this node. Once per program. | Correct the cause: the line names it. Or set `IB_BRIDGE_PATH` to an empty value, and no bridge is started. |

`IBCopyWarning` is a class of warning of Python. It can be made an error, to find where it comes from:

<!-- test: run copies/monitor -->
```python
import warnings

import ironbark

warnings.simplefilter("error", ironbark.IBCopyWarning)
```

The first two lines of the table are described in [Processes](Processes.md#the-warnings) and [Node](Node.md).
