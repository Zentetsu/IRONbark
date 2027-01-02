A host and a guest, in two instances of ipython. The program `monitor` measures a battery. The program `display` shows it.

## Two files
`monitor` hosts a topic named `battery`. Save this as `monitor.json`:
<!-- test: file tutorial/monitor.json -->
```json
{
    "version": 2,
    "name": "monitor",
    "host": {
        "battery": {
            "fields": [
                {"name": "level", "type": "int", "default": 100},
                {"name": "voltage", "type": "float"},
                {"name": "cells", "type": "list", "elements": {"type": "float"}, "max_length": 8, "default": [4.1, 4.1, 4.2]}
            ]
        }
    }
}
```
`display` is a guest of this topic. It gives the name only. Save this as `display.json`:
<!-- test: file tutorial/display.json -->
```json
{
    "version": 2,
    "name": "display",
    "guest": ["battery"]
}
```
Every key is explained in [JSON](JSON.md).

## Host side
<!-- test: run tutorial/monitor -->
```python
In [1]: import ironbark

In [2]: # Creating the node, and the topic that it hosts
   ...: monitor = ironbark.Node("monitor.json")

In [3]: battery = monitor["battery"]

In [4]: battery.keys()
Out[4]: ['level', 'voltage', 'cells']

In [5]: battery["level"] = 80

In [6]: battery["voltage"] = 12.4
```

## Guest side
<!-- test: run tutorial/display -->
```python
In [1]: import ironbark

In [2]: display = ironbark.Node("display.json")

In [3]: battery = display["battery"]

In [4]: battery["level"], battery["voltage"]
Out[4]: (80, 12.4)

In [5]: # Not written yet: this is the default of the definition
   ...: battery["cells"]
Out[5]: [4.1, 4.1, 4.2]
```
A field that was never written and has no default reads `None`.

A guest can write too:
<!-- test: run tutorial/display -->
```python
In [6]: battery["level"] = 79
```
<!-- test: run tutorial/monitor -->
```python
In [7]: battery["level"]
Out[7]: 79
```
__INFO__: a topic holds its latest value, and nothing tells a program that a value has changed. Each program decides
when it reads.

## Several fields together
`write` changes several fields as one change, and `read` returns fields of the same moment. A reader never sees the new
level with the old voltage.
<!-- test: run tutorial/monitor -->
```python
In [8]: battery.write({"level": 78, "voltage": 12.3})
```
<!-- test: run tutorial/display -->
```python
In [7]: battery.read(["level", "voltage"])
Out[7]: {'level': 78, 'voltage': 12.3}

In [8]: battery.read()          # every field
Out[8]: {'level': 78, 'voltage': 12.3, 'cells': [4.1, 4.1, 4.2]}
```
If one value is refused, nothing is written:
<!-- test: run tutorial/monitor -->
```python
In [9]: battery.write({"level": 77, "voltage": "low"})
IBSharedMemoryError: The topic 'battery', field 'voltage': cannot store this str [SM_ERR_TYPE_MISMATCH, 0x0205]

In [10]: battery["level"]
Out[10]: 78
```

## A part of a list
An element of a list can be changed alone: the others are kept. The same holds for a key of a field of type `dict`.
<!-- test: run tutorial/monitor -->
```python
In [11]: battery["cells"][0] = 3.9

In [12]: battery.update("cells", [4.0, 4.0], first=1)
```
<!-- test: run tutorial/display -->
```python
In [9]: battery["cells"]
Out[9]: [3.9, 4.0, 4.0]
```
__WARNING__: `battery["cells"]` is a copy of the field. Assigning an element of it reaches the topic. Another change
(`append`, `pop`, `del`, `sort`...) changes the copy only, and says so:
<!-- test: run tutorial/monitor -->
```python
In [13]: battery["cells"].append(4.0)
IBCopyWarning: topic['cells']: append() changed this copy only, not the topic; to change the topic, write the field: topic['cells'] = value

In [14]: battery["cells"] = [3.9, 4.0, 4.0, 4.0]
```

## Values that are refused
The definition decides what a field can hold.
<!-- test: run tutorial/monitor -->
```python
In [15]: battery["level"] = "full"
IBSharedMemoryError: The topic 'battery', field 'level': cannot store this str [SM_ERR_TYPE_MISMATCH, 0x0205]

In [16]: battery["cells"] = [4.0] * 9        # max_length is 8
IBSharedMemoryError: The topic 'battery', field 'cells' [SM_ERR_SIZE_OVERFLOW, 0x0303]

In [17]: battery["current"]
IBUnknownFieldError: The topic 'battery', field 'current': the topic has no such field
```

## The host stops
<!-- test: run tutorial/monitor -->
```python
In [18]: monitor.close()
```
The guest sees that the host is not there. Reading is an error, and answers at once:
<!-- test: run tutorial/display -->
```python
In [10]: battery["level"]
sharedmemory warning 0x0103: segment "battery" is closed: its producer closed it, or a restart did not complete
IBHostAbsentError: The topic 'battery', field 'level': the host of the topic is not there

In [11]: battery.available
Out[11]: False

In [12]: battery.get("level", default=0)
Out[12]: 0
```
The line `sharedmemory warning` is printed once each time a guest loses its host. `ironbark.silence_warnings()` stops it.

## The host comes back
<!-- test: run tutorial/monitor -->
```python
In [19]: monitor = ironbark.Node("monitor.json")
```
The guest has nothing to do. Its next read finds the new host, whose fields hold their defaults:
<!-- test: run tutorial/display -->
```python
In [13]: battery["level"]
Out[13]: 100
```
A guest may also start before its host. More on this: [Processes](Processes.md).

## Adding topics by calls
A topic can be added to a node without a file. Here `monitor` also hosts a numpy array.
<!-- test: run tutorial/monitor -->
```python
In [20]: import numpy

In [21]: monitor.host("camera", {
    ...:     "version": 2,
    ...:     "name": "camera",
    ...:     "fields": [{"name": "frame", "type": "numpy", "dtype": "uint8", "shape": [480, 640]}],
    ...: })

In [22]: monitor["camera"]["frame"] = numpy.full((480, 640), 7, dtype=numpy.uint8)
```
<!-- test: run tutorial/display -->
```python
In [14]: display.guest("camera")

In [15]: frame = display["camera"]["frame"]

In [16]: frame.shape, int(frame[0, 0])
Out[16]: ((480, 640), 7)
```
`frame` is a copy: changing it changes nothing in the topic. To read a large array without a copy, see `borrow` and
`process` in [Node](Node.md).

## As two programs
The same host and guest, as programs that run until they are stopped. `with` closes the node at the end.
<!-- test: run programs/monitor -->
```python
import time

import ironbark

definition = {
    "version": 2,
    "name": "battery",
    "fields": [{"name": "level", "type": "int", "default": 100}],
}

with ironbark.Node(name="monitor") as node:
    node.host("battery", definition)
    while True:
        node["battery"]["level"] -= 1
        time.sleep(1)
```
<!-- test: run programs/display -->
```python
import time

import ironbark

with ironbark.Node(name="display") as node:
    node.guest("battery")
    battery = node["battery"]
    while True:
        print("level:", battery.get("level", default="the host is not there"))
        time.sleep(1)
```
To run the two on two machines, nothing changes in them: [Several machines](Several-machines.md).
