# Spec 7 — Python API

The binding: every public name of the package `ironbark`, and the C function behind it (spec 6). The binding
holds no behaviour of its own, except `get`, which exists in Python only (D-23).

## 1. Node

```python
import ironbark

node = ironbark.Node("robot.json")     # from the node file
node = ironbark.Node(name="robot")     # with no topic
```

| Name | Does | C |
|---|---|---|
| `ironbark.Node(file)` | creates a node from its JSON file | `ib_node_load` |
| `ironbark.Node(name=...)` | creates a node with no topic | `ib_node_create` |
| `node.host(name, definition)` | creates a hosted topic; `definition` is the path of a file, or a `dict` that the binding writes to a temporary file, as the binding of SharedMemory does | `ib_node_host` |
| `node.guest(name)` | opens a topic as a guest | `ib_node_guest` |
| `node[name]` | gives the topic | `ib_node_topic` |
| `node.close()` | closes the node and all its topics | `ib_node_close` |

Giving both `file` and `name`, or neither, is a `TypeError`. A node can be used in a `with` block, which closes
it at the end.

## 2. Topic

```python
camera = node["camera"]

tick = camera["tick"]                  # one field
camera["tick"] = 5
values = camera.read()                 # every field, as a dict
camera.write({"tick": 5, "ok": True})  # several fields together
tick = camera.get("tick", default=0)   # the default when the host is not there
if camera.available:
    ...
```

| Name | Does | C |
|---|---|---|
| `topic[field]` | reads one field | `ib_read_<type>` |
| `topic[field] = value` | writes one field | `ib_write_<type>` |
| `topic.read(fields=None)` | reads the given fields together, or every field, as a `dict` | `ib_read_group` |
| `topic.write({...})` | writes the given fields together | `ib_write_group` |
| `topic.write_all({...})` | writes every field together; a missing field is an error | `ib_write_all` |
| `topic.update(field, value, first=0)` | changes a part of a list or of a dict | `ib_update_list`, `ib_update_dict` |
| `topic.borrow(field)` | reads a numpy array without a copy | `ib_borrow_numpy`, `ib_release` |
| `topic.process(field, function)` | gives a numpy array to a function, without a copy | `ib_process_numpy` |
| `topic.keys()` | lists the fields | |
| `topic.get(field, default=None)` | reads one field; gives `default` when the host is not there. Every other error is raised | `ib_read_<type>` |
| `topic.available` | `True` when the host is there; never an error | `ib_topic_available` |
| `topic.age` | for a guest: seconds since the bridge last heard from the machine of the host, a float; `0.0` when there is no number (spec 6 §5); never an error for an absent host | `ib_topic_age` |
| `topic.delay` | seconds the values take at most between the machine of the host and another one, a float: for a host, to its slowest remote guest; for a guest of a remote topic, from its host; `0.0` when there is no number | `ib_topic_delay` |

A field whose value is none is `None` in Python.

IRONBark reports these numbers and never acts on them (the age and the delay, D-36): the program decides what is too old.

```python
if not camera.available or camera.age > 0.5:   # 0.5: the choice of the program
    ...
```

These methods have the names, the arguments and the behaviour of the same methods of a SharedMemory handle
(agreed 2027-01-01). `restart` has no twin in version 2.0: a topic restarts when its host node stops and starts
again.

## 3. Errors

The exceptions of spec 5, all under `ironbark.IBError`: `IBHostAbsentError`, `IBAlreadyHostedError`,
`IBUnknownTopicError`, `IBUnknownFieldError`, `IBNameMismatchError`, `IBInvalidFileError`, `IBTopicExistsError`,
`IBInvalidNameError`, `IBSharedMemoryError`
(with `sm_code`). The text of an exception is the sentence of `ib_last_error_message`, when there is one.

## 4. Rules

- A node and its topics are used by one thread (D-11).
- No call waits; none tells whether a topic is remote (an age above 0 is only ever that of a copy).
- `ironbark.silence_warnings(silent=True)` stops the line that SharedMemory prints when a guest loses its host
  (D-29), for the whole program. It is the `silence_warnings` of SharedMemory, for the copy of SharedMemory that
  this package carries: `sharedmemory.silence_warnings()` does not reach it.
- Installation by `pip` or `conda` only; the package carries the compiled library, and the two programs that a node may
  start, in `ironbark/bin/`: `sm_cleanup` and the bridge, `ib_bridge` (spec 4 §2).
- At its import the package sets `SM_CLEANUP_PATH` and `IB_BRIDGE_PATH` to them, each only if it is not set: a value of the
  user is kept, the empty one too, which says to start nothing.
- When the bridge can't be started, one line on the errors of the process says why, and no exception is raised (spec 4 §2).
