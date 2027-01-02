Version 2 is a rewrite, in C with a Python package. A program written for version 1 needs changes, and so do its JSON files.
The two versions do not talk to each other: the programs that share data change together.

Both versions have the same name for pip, so an environment holds one of them. To stay on version 1:
```console
> pip install "IRONbark<2"
```

## The words
| Version 1 | Version 2 |
|---|---|
| module, `Module` | **node**, `ironbark.Node` |
| sender | a topic that the node **hosts** |
| listener | a topic that the node is a **guest** of |
| the data of a sender | a **topic**: several named fields, each with a type |

The two roles are not exactly the old ones. A sender wrote and a listener read. A host creates the topic, and both the host
and its guests read and write.

## The JSON file
Version 1:
<!-- not tested: a file of version 1 -->
```json
{
    "name": "Module_1",
    "sender": {
        "battery": {"level": 100, "voltage": 12.6}
    },
    "listener": {
        "goal": []
    }
}
```
Version 2 refuses this file, and says why:
```text
IBInvalidFileError: The file 'Module_1.json' has the key "sender": is it a file of IRONbark 1?
```
Version 2:
<!-- test: file new/module_1.json -->
```json
{
    "version": 2,
    "name": "Module_1",
    "host": {
        "battery": {
            "fields": [
                {"name": "level", "type": "int", "default": 100},
                {"name": "voltage", "type": "float", "default": 12.6}
            ]
        }
    },
    "guest": ["goal"]
}
```
- `"version": 2` is required.
- A sender was described by its first value. A topic is described by its fields: the first value of each one is its
  `default`. Every type is in [JSON](JSON.md).
- A single value, such as a list, becomes a topic with one field.
- `listener` was an object. `guest` is a list of names.

## Call by call
| Version 1 | Version 2 |
|---|---|
| `from IRONbark import Module` | `import ironbark` |
| `Module(file="m.json")` | `ironbark.Node("m.json")` |
| `Module(name="m")` | `ironbark.Node(name="m")` |
| `m.addSender(name, value)` | `node.host(name, definition)` |
| `m.addListener(name)` | `node.guest(name)` |
| `m.startModule()` | nothing to call: a node starts when it is created |
| `m.stopModule()` | `node.close()`, or a `with` block |
| `m.restartModule()` | close the node and create it again. A guest has nothing to do when its host restarts |
| `m.getValue(name)` | `node[name]["field"]`, or `node[name].read()` for every field |
| `m.setValue(name, value)` | `node[name]["field"] = value`, or `node[name].write({...})` for several fields |
| `m[name]` | `node[name]` |
| `m.getLSAvailability(...)` | `node[name].available`, for one topic |
| `m.startRemote(...)`, `m.stopRemote(...)` | nothing to call: the bridge starts and stops by itself |
| `silent=True` | `ironbark.silence_warnings()` |
| `m.delSender(name)`, `m.delListener(name)` | none: the topics of a node end with the node |
| `m.getLSName(...)`, `m.dumpJSON(path)` | none |

There is no alias of the old names.

## An example
Version 1:
<!-- not tested: version 1 -->
```python
from IRONbark import Module

m = Module(file="Module_1.json")
m.startModule()
m.setValue("battery", {"level": 80, "voltage": 12.4})
print(m.getValue("battery"))
m.stopModule()
```
Version 2:
<!-- test: run new/module -->
```python
import ironbark

with ironbark.Node("module_1.json") as node:
    node["battery"].write({"level": 80, "voltage": 12.4})
    print(node["battery"].read())
```
<!-- test: prints new/module -->
```text
{'level': 80, 'voltage': 12.4}
```

## Between machines
In version 1, the JSON of the sender gave an `ip` and a `port` under `remote`, and the JSON of the listener repeated them.

In version 2, the files of the nodes say nothing about the network. Remove these addresses. Each machine has one small file,
`~/.ironbark/bridge.json`, with the name of a group, and the machines find each other: see
[Several machines](Several-machines.md).

What is different for a program:
- every topic can be read from another machine, when a node there asks for it;
- a guest on another machine may write too;
- a read never waits for the network: it reads a copy on its own machine.

## When the other side is absent
`getValue` could give `None`. In version 2, reading a topic whose host is not there raises `IBHostAbsentError`. To get a value
in place of the error: `node["battery"].get("level", default=None)`. See [Processes](Processes.md).

## The errors
| Version 1 | Version 2 |
|---|---|
| `IRONMultiInputError` | `TypeError` |
| `IRONNameExist` | `IBTopicExistsError` |
| `IRONNameNotExist` | `IBUnknownTopicError` |
| `IRONKeyMissing` | `IBInvalidFileError` |
| `IRONSenderListenerEmpty` | none: a node may have no topic |

All of them: [IBError](IBError.md).
