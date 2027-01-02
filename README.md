# IRONBark

[![PyPI version](https://img.shields.io/pypi/v/IRONbark?include_prereleases&label=PyPI)](https://pypi.org/project/IRONbark/)
[![Downloads](https://img.shields.io/pypi/dm/IRONbark?label=downloads)](https://pypi.org/project/IRONbark/)
[![Tests](https://github.com/Zentetsu/IRONbark/actions/workflows/tests.yml/badge.svg?branch=main)](https://github.com/Zentetsu/IRONbark/actions/workflows/tests.yml)
[![Python](https://img.shields.io/badge/Python-3.10_--_3.14-blue.svg)](https://www.python.org/downloads/)
![Platforms](https://img.shields.io/badge/Linux_|_macOS-lightgrey.svg)
[![License: GPL v3](https://img.shields.io/badge/License-GPL%20v3-blue.svg)](http://www.gnu.org/licenses/gpl-3.0)

Share data between programs, on one machine or on several: a small ROS-like library, in Python and in C.

A program creates a **node**. A node **hosts** topics, and is a **guest** of the topics of other nodes. A **topic** is a set of
named values. The host and its guests read and write them as a dict.

On one machine, a topic is a shared memory, made with [SharedMemory](https://github.com/Zentetsu/SharedMemory) version 2.
Between machines, a program named the **bridge** copies the topics that are asked for. The code of a node is the same in the
two cases.

Linux and macOS. Python 3.10 or later. C11.

> **Version 2 is a full rewrite** of [IRONbark 1.x](https://github.com/Zentetsu/IRONbark/tree/master), in C with a Python
> package. A program written for version 1 needs changes: see [Coming from version 1](docs/wiki/Migration.md). Version 1
> stays on the branch `master`.

## In short
The host:
<!-- test: run short/host -->
```python
import time
import ironbark

definition = {"version": 2, "name": "battery", "fields": [
    {"name": "level", "type": "int", "default": 100}, {"name": "voltage", "type": "float"}]}

with ironbark.Node(name="monitor") as node:
    node.host("battery", definition)
    while True:
        node["battery"].write({"level": 80, "voltage": 12.4})
        time.sleep(0.1)
```
A guest, in another program:
<!-- test: run short/guest -->
```python
import time
import ironbark

with ironbark.Node(name="display") as node:
    node.guest("battery")
    while True:
        if node["battery"].available:
            print(node["battery"].get("level", default="the host is not there"))
        time.sleep(1)
```
The topics of a node can also be listed in a JSON file: `ironbark.Node("monitor.json")`.

To run the two on two machines, write `{"group": "robot"}` in `~/.ironbark/bridge.json` on each of them. The programs do not
change. Read [Several machines](docs/wiki/Several-machines.md) first: without a secret key, any machine of the network can
read and write the topics.

## Installation
From this repository, with a C compiler:
```console
> python tools/fetch_sharedmemory.py
> pip install .                       # or: pip install ".[numpy]" for fields of type numpy
```
The first line downloads the C code of SharedMemory, once. There is nothing else to build or to start.

Version 2 is a release candidate (`2.0.0rc1`). Once it is on PyPI: `pip install --pre IRONbark`. Without `--pre`, pip installs
version 1. More: [Installation](docs/wiki/Installation.md).

## Limits
* A topic holds its latest value. There is no queue, no service and no action.
* Nothing wakes a program when a value changes: each program decides when it reads.
* A node and its topics are used by one thread.
* Between machines, the values are not encrypted, with a key or without. The bridge reads a topic every 10 ms.
* IRONBark tells how old a remote value may be (`age`, `delay`), and never acts on it.
* Names of nodes and topics: a letter, then letters, digits or `_`, 25 characters at most.
* No Windows.

## Documentation
For users, the pages of the wiki:
* [Home](docs/wiki/Home.md)
* [Installation](docs/wiki/Installation.md), [Tutorial](docs/wiki/Tutorial.md)
* [JSON](docs/wiki/JSON.md): the file of a node and the definition of a topic
* [Processes](docs/wiki/Processes.md): absent hosts, crashes, restarts
* [Several machines](docs/wiki/Several-machines.md): the bridge
* [Node](docs/wiki/Node.md), [IBError](docs/wiki/IBError.md), [C API](docs/wiki/C-API.md)
* [How it works](docs/wiki/How-it-works.md), [Coming from version 1](docs/wiki/Migration.md)

For who works on the code:
* [the specifications](<docs/spec/0 - Index.md>), the reference for every expected value
* [ARCHITECTURE.md](docs/ARCHITECTURE.md), [TEST_PLAN.md](docs/TEST_PLAN.md), [DECISIONS.md](docs/DECISIONS.md), [RULES.md](docs/RULES.md)

To run the tests: `pip install -e ".[test]"`, then `pytest`. Those of the C library:
```console
> cmake -S . -B build -DBUILD_TESTS=ON
> cmake --build build
> ctest --test-dir build
```

## License
GPL-3.0, see [LICENSE](LICENSE).
