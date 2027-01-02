# Spec 6 — C API

Every public function of the C library. Names: D-10. Errors: spec 5. One header, `ironbark/ironbark.h`, which
includes the header of SharedMemory for the types of the fields.

## 1. Rules

- Every function that can fail returns `ib_err_t` and gives its result through a pointer (D-23). `IB_OK` is
  success. When a function fails, what its pointers refer to is left untouched.
- A node, and the topics taken from it, are used by one thread, the one that created the node (D-11). IRONBark
  starts no thread.
- No function waits: a call on a topic whose host is not there answers at once (spec 3).
- No function tells whether a topic is remote (spec 4). An age above 0 (§5) is only ever that of a copy.

## 2. Types

| Type | Is |
|---|---|
| `ib_err_t` | the error codes of spec 5 |
| `ib_node_t` | a node; opaque |
| `ib_topic_t` | a topic of a node, hosted or guest; opaque. It belongs to its node and ends with it |

## 3. Node

```c
ib_err_t ib_node_load(const char* path, ib_node_t** node);
ib_err_t ib_node_create(const char* name, ib_node_t** node);
ib_err_t ib_node_close(ib_node_t* node);
```

| Function | Does | Errors of its own |
|---|---|---|
| `ib_node_load` | creates a node from its JSON file: hosts and opens every topic the file lists (spec 2) | `IB_ERR_INVALID_FILE`, `IB_ERR_NAME_MISMATCH`, `IB_ERR_ALREADY_HOSTED`, `IB_ERR_SHAREDMEMORY` for a definition SharedMemory refuses |
| `ib_node_create` | creates a node with no topic | `IB_ERR_INVALID_NAME` |
| `ib_node_close` | closes every topic of the node, then the node. Its hosted topics stop: their guests see "host not there" | none |

When `ib_node_load` fails, no node is left and no topic stays hosted. An inline definition goes to SharedMemory
through a temporary file (in `TMPDIR`, or `/tmp`), removed as soon as the topic is created.

A node that is created starts the bridge of the machine when `~/.ironbark/bridge.json` is there and no bridge runs (spec 4
§2): the two functions then wait for the start of a program, a few milliseconds. What goes wrong there is a warning on the
errors, and never a code. Two variables of the environment: `IB_BRIDGE_PATH`, the program; `IB_NODES_LOCK`, for the tests.

Every function gives `IB_ERR_INVALID_ARGUMENT` for a missing argument, and `IB_ERR_NO_MEMORY`.

## 4. Topics of a node

```c
ib_err_t ib_node_host(ib_node_t* node, const char* name, const char* definition_path);
ib_err_t ib_node_guest(ib_node_t* node, const char* name);
ib_err_t ib_node_topic(ib_node_t* node, const char* name, ib_topic_t** topic);
```

| Function | Does | Errors of its own |
|---|---|---|
| `ib_node_host` | creates a hosted topic from the file of its definition. A path only, as `sm_create`; a definition written inline is given in the node file (`ib_node_load`) | `IB_ERR_TOPIC_EXISTS`, `IB_ERR_INVALID_NAME`, `IB_ERR_INVALID_FILE`, `IB_ERR_NAME_MISMATCH`, `IB_ERR_ALREADY_HOSTED`, `IB_ERR_SHAREDMEMORY` |
| `ib_node_guest` | opens a topic as a guest. It succeeds whether the host is there or not (spec 3) | `IB_ERR_TOPIC_EXISTS`, `IB_ERR_INVALID_NAME` |
| `ib_node_topic` | gives a topic of the node | `IB_ERR_UNKNOWN_TOPIC` |

**A name is in a node once** (D-30): adding a topic whose name the node already has, hosted or guest, is
`IB_ERR_TOPIC_EXISTS`, and the node is left as it was. A refused addition leaves the name free.

## 5. State of a topic

```c
ib_err_t ib_topic_available(ib_topic_t* topic, bool* available);
ib_err_t ib_topic_age(ib_topic_t* topic, double* seconds);
ib_err_t ib_topic_delay(ib_topic_t* topic, double* seconds);
```

`ib_topic_available` gives `true` when the host is there. An absent host is not an error here. For a hosted
topic it gives `true`.

| Function | Gives, in seconds | 0 when |
|---|---|---|
| `ib_topic_age` | for a guest: how long ago the bridge of this machine last heard from the machine of the host | the topic is on this machine; there is no bridge; the topic is not copied now |
| `ib_topic_delay` | the longest time the values take between the machine of the host and another one: the time a value may wait before the bridge reads it (10 ms), and half the last round trip. For a host: to its slowest remote guest. For a guest of a remote topic: from its host | the topic is on one machine only; there is no bridge; nothing was measured yet |

**IRONBark reports these numbers and never acts on them** (D-36): the program decides what is too old. They are local: one
read of a shared memory of this machine, no network, no waiting (spec 4 §9). An absent host is not an error here: the only
error is `IB_ERR_INVALID_ARGUMENT`. An age of 0 does not say that the host is there, so a program reads both:

```c
ib_topic_available(topic, &available);
ib_topic_age(topic, &age);
if (!available || age > 0.5) { /* the program's own choice: stop, slow down, ... */ }
```

## 6. Errors

```c
const char* ib_last_error_message(void);
sm_err_t    ib_last_sm_error(void);
```

`ib_last_error_message` tells why the last `ib_node_load`, `ib_node_create`, `ib_node_host` or `ib_node_guest` of
this thread was refused, in a sentence, for example `The file 'robot.json': unknown key "hots"`. It is empty if
that call succeeded. Reads and writes neither set nor clear it. It follows `sm_last_error_message` (D-28).

`ib_last_sm_error` gives the code of SharedMemory behind the last `IB_ERR_SHAREDMEMORY` that a function of IRONBark gave in this
thread (D-24). It needs neither a node nor a topic, so it also answers after a failed `ib_node_load`. It cannot
fail. Its value has a meaning only just after a call that gave `IB_ERR_SHAREDMEMORY`. The message of SharedMemory
for a refused definition is read with `sm_last_error_message`, as in SharedMemory.

## 7. Reading and writing a field

One function per type, one for one with SharedMemory: the name takes `ib_` in place of `sm_`, the first argument
is the topic in place of the handle, and the other arguments are the same.

```c
ib_err_t ib_read_int(ib_topic_t* topic, const char* field, int64_t* value, bool* is_none);
ib_err_t ib_write_int(ib_topic_t* topic, const char* field, int64_t value);
```

| Type of the field | Read | Write | Update a part |
|---|---|---|---|
| int | `ib_read_int` | `ib_write_int` | |
| unsigned int | `ib_read_uint` | `ib_write_uint` | |
| bool | `ib_read_bool` | `ib_write_bool` | |
| float | `ib_read_float` | `ib_write_float` | |
| string | `ib_read_string` | `ib_write_string` | |
| numpy array, with a copy | `ib_read_numpy` | `ib_write_numpy` | |
| numpy array, without a copy | `ib_process_numpy`; `ib_borrow_numpy` with `ib_release` | | |
| list or tuple with declared elements | `ib_read_list` | `ib_write_list` | `ib_update_list` |
| dict | `ib_read_dict` | `ib_write_dict` | `ib_update_dict` |
| list without elements | `ib_read_mixed_list` | `ib_write_mixed_list` | |
| tuple without elements | `ib_read_mixed_tuple` | `ib_write_mixed_tuple` | |

Several fields together, as in SharedMemory: `ib_read_group`, `ib_write_group`, `ib_write_all`.

**Every function of SharedMemory that reads or writes a field has its twin**, the ones without a copy included
(agreed 2027-01-01): a topic is any SharedMemory schema, so every type of field is usable through IRONBark. What
each twin adds: it looks for the host again when needed (spec 3), and gives the errors of spec 5.

Errors of all of them: `IB_ERR_HOST_ABSENT`, `IB_ERR_UNKNOWN_FIELD`, `IB_ERR_SHAREDMEMORY`,
`IB_ERR_INVALID_ARGUMENT`.

**What a failed read leaves untouched** (D-23, D-31):

| Result | After a failed read |
|---|---|
| a number: int, unsigned int, bool, float | untouched |
| a length, a count, `is_none` | untouched |
| the content of a buffer: string, numpy, list, dict | not to be used |

A read on a topic whose host is not there touches nothing at all.

One exception, as in SharedMemory: for a buffer too small (`IB_ERR_SHAREDMEMORY` with `SM_ERR_SIZE_OVERFLOW`
behind it), the length of a string, or the size used of a dict or of a list or tuple without elements, says how
much is needed, so that the program reads again with a buffer of that size.

**A borrowed view keeps its shared memory.** While a view given by `ib_borrow_numpy` is not released, the topic
stays on the shared memory it was borrowed from, even if its host is gone; a guest finds a new host only after
`ib_release`. The same holds during `ib_process_numpy`, whose function may itself use the topic.

The fields of a topic, as in SharedMemory: `ib_field_name` (to list them), `ib_field_kind`, `ib_numpy_desc`,
`ib_list_desc`. The fields of a guest topic are known only while its host is there. The name `ib_field_name` gives
is good until the next call on the topic.

A dict, and a list or tuple without elements, are encoded and decoded with SharedMemory's own functions
(`sm_writer_begin`, `sm_put_...`, `sm_cursor_...`), which work on a buffer and need no topic.

Both a host and a guest may read and write (D-02).

## 8. Not in the C API

- No read with a default: a failed read leaves the value untouched, so the program sets its default first (D-23).
- No wait for a change, no callback (D-14).
- No service (D-16).
