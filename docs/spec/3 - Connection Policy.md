# 3 - Connection Policy

What a node does when the host of a topic is absent, stops, is killed or comes back.

## 1. A guest whose host is not there

The topic object of a guest topic always exists, whether its host is there or not (D-04). Python is shown; the C
API gives the same results as error codes (spec 6).

| Action, host not there | Result |
|------------------------|--------|
| `node["camera"]` | the topic object |
| `node["camera"].available` | `False`. No error, no warning |
| `node["camera"]["tick"]` | an error |
| `node["camera"]["tick"] = 5` | the same error; nothing is written |

"Not there" covers: never started, stopped, killed, and restarting. One error covers the four cases:
`IBHostAbsentError` in Python, `IB_ERR_HOST_ABSENT` in C (spec 5).

### Three ways to read

A program chooses among three ways to read a field of a guest topic (D-04).

```python
# 1. Catch the error
try:
    tick = node["camera"]["tick"]
except ironbark.IBHostAbsentError:
    tick = 0

# 2. Ask first
if node["camera"].available:
    tick = node["camera"]["tick"]

# 3. Give a default
tick = node["camera"].get("tick", default=0)
```

| Way | Host not there | Field that does not exist |
|-----|----------------|---------------------------|
| 1. `node["camera"]["tick"]` | the error | an error |
| 2. `available`, then read | no read is made | an error |
| 3. `get("tick", default=0)` | the default | an error |

The same three ways in C (D-23):

```c
int64_t tick;
bool    is_none;
bool    available;

/* 1. Check the code */
if (ib_read_int(topic, "tick", &tick, &is_none) == IB_ERR_HOST_ABSENT) { /* ... */ }

/* 2. Ask first */
ib_topic_available(topic, &available);
if (available) { ib_read_int(topic, "tick", &tick, &is_none); }

/* 3. Give a default: a read that fails leaves the value untouched */
tick = 0;
ib_read_int(topic, "tick", &tick, &is_none);
```

`get` covers an absent host only. A field that does not exist is a mistake in the program, and stays an error.

`available` is a look at one moment. The host can stop between that look and the read, so way 2 can still raise
the error; a program that must not stop uses way 1 or way 3.

## 2. Looking for the host again

A guest does nothing to find its host again (D-05). When the host is back, the topic works at the next read, write
or `available`:

```python
node["camera"]["tick"]    # host stopped   → error
node["camera"]["tick"]    # host stopped   → error
node["camera"]["tick"]    # host is back   → the value
```

IRONBark looks for the host when the program makes one of these calls, and only then: it has no thread and wakes
nothing (D-14). A guest topic is in one of two states:

| State | The topic holds | A read, a write or `available` |
|-------|-----------------|-------------------------------|
| not connected | its name | looks once for the host, without waiting. Found: the topic is connected and the call is done. Not found: "host not there" |
| connected | a SharedMemory handle | is done through the handle. If SharedMemory answers that the host is gone, the handle is dropped, and the call looks once more at once, in case a new host is already there |

A hosted topic is always connected.

| Case | Result for the guest |
|------|----------------------|
| the host was never started | not connected; the call that follows the start of the host finds it |
| the host stopped and started again | the next call drops the old handle and finds the new host: the program sees nothing |
| the host comes back with other fields | the same: the topic is opened again by its name, with the new fields |
| the host was killed | seen **100 ms later at most**: SharedMemory checks that a producer is alive at most once every 100 ms. Until then the guest reads the last values |

**The warning of SharedMemory is left as it is** (D-29). When a guest loses its host, SharedMemory prints one line
on the error output, once per loss. IRONBark neither adds a warning (D-04) nor silences this one: the setting
belongs to the whole program, which silences it if it wants to: in C with SharedMemory's own call
(`sm_silence_warnings`), in Python with `ironbark.silence_warnings()`.

**A call on an absent host answers at once** (D-05): it does not wait for the host. A program that wants to wait
does it itself, with `available`.

## 3. Two hosts for one topic

A topic has one host at a time. When a node asks to host a topic whose name is already taken (D-06):

| The other host | Result |
|----------------|--------|
| is still running | an error for the node that asked. The running host and its guests are not disturbed |
| is dead: it was killed and left its shared memory behind | success. The new host takes the name and creates the topic afresh, with its own definition and the default values |

This is what SharedMemory does; IRONBark adds nothing to it. The guests of the dead host find the new one at their
next call (section 2).

The error is `IBAlreadyHostedError` in Python, `IB_ERR_ALREADY_HOSTED` in C (spec 5). ⚠ Known limit of SharedMemory 2.0.0rc1: a dead host whose process
number was given to another running program is still seen as running.
