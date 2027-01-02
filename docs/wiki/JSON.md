IRONBark reads two kinds of JSON: the **node file**, which names a node and lists its topics, and the **definition of a
topic**, which lists its fields.

## The node file
<!-- test: file node/monitor.json -->
```json
{
    "version": 2,
    "name": "monitor",
    "host": {
        "battery": {
            "fields": [{"name": "level", "type": "int", "default": 100}]
        },
        "camera": "topics/camera.json"
    },
    "guest": ["goal"]
}
```

| Key | Required | |
|---|---|---|
| `version` | yes | `2`, the version of this format. A file of version 1 of IRONBark is refused. |
| `name` | yes | The name of the node: a letter, then letters, digits or `_`; 25 characters at most. |
| `host` | no | The topics that the node hosts: see [Hosted topics](#hosted-topics). |
| `guest` | no | The names of the topics that the node is a guest of. |
| `info` | no | A text for the reader. IRONBark ignores it. |

No other key is accepted: `"hots"` typed for `"host"` is an error, and not a topic that is silently missing.

Without `host` and `guest`, the node has no topic. The program adds them by calls: `node.host(name, definition)` and
`node.guest(name)`, see [Node](Node.md).

## Hosted topics
`host` is an object. Each key is the name of a topic. Its value is the definition of the topic, written in one of two
ways:

- **inline**: the definition itself, as `battery` above;
- **by path**: the path of a file that holds the definition, as `camera` above.

A relative path starts from the folder of the node file, and not from the folder in which the program runs.

Here is `topics/camera.json`:
<!-- test: file node/topics/camera.json -->
```json
{
    "version": 2,
    "name": "camera",
    "fields": [
        {"name": "frame", "type": "numpy", "dtype": "uint8", "shape": [480, 640]}
    ]
}
```
<!-- test: run node/monitor -->
```python
import ironbark

with ironbark.Node("monitor.json") as node:
    print(node["camera"].keys(), node["battery"]["level"])
```
Inline, `name` and `version` may be left out: IRONBark adds them. In a file, both are required.

The `name` of a definition is the name of its topic. If it differs from the key in `host`, the node is refused
(`IBNameMismatchError`).

## Guest topics
A guest gives the name of the topic and nothing else. It gets the fields that the host declared. A topic that is hosted
on another machine is written in the same way: see [Several machines](Several-machines.md).

A name is once in a node file: twice in `guest`, or both in `host` and in `guest`, is an error.

## The definition of a topic
<!-- test: definition -->
```json
{
    "version": 2,
    "name": "battery",
    "fields": [
        {"name": "level", "type": "int", "default": 100},
        {"name": "state", "type": "string", "max_size": 32, "default": "idle"}
    ]
}
```

| Key | Required | |
|---|---|---|
| `version` | in a file | `2`, the version of the format of SharedMemory. |
| `name` | in a file | The name of the topic: a letter, then letters, digits or `_`; 25 characters at most. |
| `fields` | yes | The fields, in order: at least one. |
| `config` | no | See [Options](#options). |
| `lock` | no | See [Options](#options). |

The definition is a schema of SharedMemory 2, with nothing added. What follows is a summary. The reference is the page
[JSON of SharedMemory](https://github.com/Zentetsu/SharedMemory/wiki/JSON).

Two names are kept for the bridge: no topic is named `ironbark_requests` or `ironbark_status`.

## Fields
Every field has a `name` (a letter, then letters, digits or `_`; 32 characters at most; unique in the topic) and a
`type`. It may have a `default`, the value that it holds when the host starts. A field without a default reads `None`
until it is written.

### Fields of fixed size
These are the fast ones.

| Type | Python value | Keys |
|---|---|---|
| `bool` | `bool` | |
| `int` | `int` | `width`: 8, 16, 32 or 64 (default 32). `signed`: `true` (default) or `false`. |
| `float` | `float` | `width`: 32 or 64 (default 64). |
| `numpy` | `numpy.ndarray` | `shape`: 1 to 64 dimensions. `dtype`: see below. No `default`: it starts as zeros. |
| `list` with `elements` | `list` | `elements`: the type of every element. `max_length`: the list holds 0 to `max_length` elements. |
| `tuple` with `elements` | `tuple` | `elements`: the type of every element. `length`: the tuple always holds that many. |

<!-- test: fields -->
```json
{"name": "charging", "type": "bool", "default": false}
{"name": "cycles", "type": "int", "width": 64, "signed": false, "default": 0}
{"name": "voltage", "type": "float", "width": 32}
{"name": "frame", "type": "numpy", "shape": [480, 640, 3], "dtype": "uint8"}
{"name": "cells", "type": "list", "elements": {"type": "float"}, "max_length": 16, "default": []}
{"name": "position", "type": "tuple", "elements": {"type": "float"}, "length": 3}
```
`elements` is a `bool`, an `int` or a `float`, with the same `width` and `signed` keys.

`dtype` is one of `uint8`, `uint16`, `uint32`, `uint64`, `int8`, `int16`, `int32`, `int64`, `float32`, `float64`,
`complex64`, `complex128`, `U<n>` (text of `n` characters) and `S<n>` (`n` bytes).

### Fields of variable size
These hold values of any length, up to `max_size` bytes. A value that does not fit is refused.

| Type | Python value | |
|---|---|---|
| `string` | `str` | |
| `dict` | `dict` | Keys are `str` or `int`. Values are anything this page lists, `None` and other containers, nested up to 64 levels. |
| `list`, `tuple` without `elements` | `list`, `tuple` | Elements of any type, as for the values of a dict. |

<!-- test: fields -->
```json
{"name": "label", "type": "string", "max_size": 64, "default": "main"}
{"name": "limits", "type": "dict", "max_size": 1024, "default": {"low": 20}}
{"name": "events", "type": "list", "max_size": 4096, "default": []}
```
`max_size` includes 4 bytes that hold the length: a `string` of `max_size` 64 holds 60 bytes of text.

A topic with at least one of these fields prints a line when its host creates it:
<!-- test: run variable/monitor -->
```python
import ironbark

node = ironbark.Node(name="monitor")
node.host("battery", {
    "version": 2,
    "name": "battery",
    "fields": [{"name": "state", "type": "string", "max_size": 32}],
})
```
<!-- test: prints variable/monitor -->
```text
sharedmemory warning 0x0400: 1 Tier 2 field(s): full-segment reads are not latency-deterministic
```
Nothing is wrong. It says that such fields take longer to read and write than the others.
`ironbark.silence_warnings()`, called before, stops it.

## Options
<!-- test: definition -->
```json
{
    "version": 2,
    "name": "battery",
    "config": {"consumer_write": false},
    "lock": {"timeout": 1000, "attempts": 3, "retry_interval": 500},
    "fields": [{"name": "level", "type": "int", "default": 100}]
}
```

| `config` | Default | |
|---|---|---|
| `consumer_write` | `true` | `false`: only the host writes the fields. A write by a guest raises `IBSharedMemoryError`, with `SM_ERR_PERMISSION`. |
| `tier2_size_multiplier` | 4 | For a field of variable size without `max_size`: how many times the size of its default is reserved. 1 to 255. |
| `tier2_size_warning_threshold` | 0.8 | A write that fills a field of variable size at or above this part of its `max_size` prints a warning. |
| `wait_timeout`, `hash` | 30, `"crc32"` | Accepted, and of no use here: a guest of IRONBark never waits, and opens a topic by its name. |

| `lock` | Default | |
|---|---|---|
| `timeout` | 1000 | Microseconds one attempt to take the lock of the topic lasts. |
| `attempts` | 3 | How many attempts before an `IBSharedMemoryError` with `SM_ERR_LOCK_TIMEOUT`. 1 to 255. |
| `retry_interval` | 500 | Microseconds between two attempts. |

## Comments
In the definition of a topic, any object may have a key `info`, with any content. It is ignored.
<!-- test: fields -->
```json
{"name": "level", "type": "int", "default": 100, "info": "in percent"}
```
At the top of a node file, `info` is a text.
