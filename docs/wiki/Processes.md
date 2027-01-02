What a guest sees when the host of a topic is absent, stops, crashes or comes back.

## In short
| What happens | What the guests see |
|---|---|
| The host was not started yet | "Host not there": see below. |
| The host closes its node, or its program ends | The same, at the next call. |
| The host is killed, or crashes | The same, 100 ms later at most. Until then a guest reads the last values. |
| The host comes back | The next call finds it. The fields hold their defaults. |
| The host comes back with other fields | The next call finds it, with the new fields. |
| A guest stops | Nothing. |

## The host is not there
The object that `node["battery"]` gives always exists, whether the host is there or not:

| Call | When the host is not there |
|---|---|
| `battery.available` | `False`. Never an error. |
| `battery["level"]` | `IBHostAbsentError` |
| `battery["level"] = 50` | `IBHostAbsentError`; nothing is written |
| `battery.get("level", default=0)` | the default |

No call waits for the host: each one answers at once.

## Three ways to read
A program chooses how it deals with an absent host.

**Catch the error:**
<!-- test: run ways/display -->
```python
import ironbark

node = ironbark.Node(name="display")
node.guest("battery")
battery = node["battery"]

try:
    level = battery["level"]
except ironbark.IBHostAbsentError:
    level = 0
```
**Ask first:**
<!-- test: run ways/display -->
```python
if battery.available:
    level = battery["level"]
```
The host can stop between the question and the read, so this read can still raise the error. A program that must not stop
uses one of the two other ways.

**Give a default:**
<!-- test: run ways/display -->
```python
level = battery.get("level", default=0)
```
`get` gives its default for an absent host only. A field that does not exist is a mistake in the program, and stays an
error.

## Waiting for a host
The order in which the programs start does not matter: a guest finds its host when it comes. A program that wants to
wait does it with `available`:
<!-- test: run wait/monitor -->
```python
import ironbark

monitor = ironbark.Node(name="monitor")
monitor.host("battery", {
    "version": 2,
    "name": "battery",
    "fields": [{"name": "level", "type": "int", "default": 100}],
})
```
<!-- test: run wait/display -->
```python
import time

import ironbark

display = ironbark.Node(name="display")
display.guest("battery")
battery = display["battery"]

while not battery.available:
    time.sleep(0.1)
print(battery["level"])
```

## The host comes back
A guest has nothing to do. IRONBark looks for the host each time the program reads, writes or asks `available`, and only
then.

There is no call to restart a topic. A host that wants to start again from the defaults, or with other fields, closes its
node and creates it again:
<!-- test: run wait/monitor -->
```python
monitor.close()

monitor = ironbark.Node(name="monitor")
monitor.host("battery", {
    "version": 2,
    "name": "battery",
    "fields": [
        {"name": "level", "type": "int", "default": 50},
        {"name": "voltage", "type": "float", "default": 12.0},
    ],
})
```
<!-- test: run wait/display -->
```python
print(battery.read())
```
<!-- test: prints wait/display -->
```text
sharedmemory warning 0x0103: segment "battery" is closed: its producer closed it, or a restart did not complete
{'level': 50, 'voltage': 12.0}
```

## Two hosts for one topic
A topic has one host at a time. While it runs, another node that hosts the same name is refused, and the first one is not
disturbed:
<!-- test: run wait/other -->
```python
In [1]: import ironbark

In [2]: other = ironbark.Node(name="other")

In [3]: other.host("battery", {
   ...:     "version": 2,
   ...:     "name": "battery",
   ...:     "fields": [{"name": "level", "type": "int"}],
   ...: })
IBAlreadyHostedError: The topic 'battery' is already hosted by a running node
```
A host that was killed leaves its shared memory behind. It stops nobody: the next host of this name replaces it. The
program `sm_cleanup`, started with the first hosted topic, also removes what dead hosts leave.

## The warnings
SharedMemory prints a line on the error output when a guest loses its host, once for each loss:

| The line starts with | |
|---|---|
| `sharedmemory warning 0x0103` | The host closed the topic. |
| `sharedmemory warning 0x0108` | The host died without closing it. |

To stop these lines for the whole program:
<!-- test: run wait/display -->
```python
ironbark.silence_warnings()
```
The errors are not concerned: they are still raised.

## Things to know
- **Threads:** a node and its topics are used by one thread, the one that created the node. In a program with several
  threads, each thread creates its own node.
- **One user account:** the programs that share topics run as the same user. A shared memory belongs to its user alone.
- **Containers:** the programs that share topics run in one PID namespace (Docker: `--pid=host`, or
  `--pid=container:<name>`). Otherwise `available` is `False`, and a read raises `IBSharedMemoryError` with
  `SM_ERR_PID_NAMESPACE`.
- **Linux, logging out:** on many distributions the shared memory of a user is deleted when their last session ends. A
  host that must go on runs as a service, or with lingering enabled (`loginctl enable-linger`).
- **macOS:** two topics whose names differ only by upper and lower case (`Battery`, `battery`) can't be hosted at the
  same time.
