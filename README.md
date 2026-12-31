# IRON-BARK: Inter Process Communication

Lightweight ROS like library, enabling communication between several programs via SharedMemory or socket.

### Features
* Module can be defined by a JSON file
* Module can communicate through:
  * SharedMemory (local)
  * socket (remote)
* A Listener can be created before its Sender: it finds it as soon as it is started

### Installation
```console
> pip install IRONbark
```
Linux and macOS, Python 3.10 or later.

Version 1.3.0rc1 is made for those who want to use the up to date [SharedMemory](https://github.com/Zentetsu/SharedMemory) (version 2) with the current IRONbark architecture. The architecture of IRONbark itself is not changed; a rework of it is planned for a later major version.

Since this version, the data of a Sender is
described by a schema (its fields and their types), not by a plain value anymore. A JSON file written for
IRONbark 1.2 must be updated, and every module that shares a data must use the same version of IRONbark.

While version 1.3 is a release candidate, install it with `pip install --pre IRONbark`; without `--pre`, pip
installs version 1.2.

### Example
```python
from IRONbark import Module

# Process 1: the Sender
m1 = Module("Module_1")
m1.addSender("sender_1", value={"fields": [{"name": "tick", "type": "int", "default": 0}]})
m1["sender_1"]["tick"] = 5

# Process 2: the Listener
m2 = Module("Module_2")
m2.addListener("sender_1")
m2["sender_1"]["tick"]      # 5
m2.getValue("sender_1")     # {"tick": 5}

m2.stopModule()
m1.stopModule()
```

### In progress
* Overloading dict methods to call Sender and Listener

### Documentation
Documentation and example are provided [here](https://github.com/Zentetsu/IRONBark/wiki)

### More
[![PyPI version](https://badge.fury.io/py/IRONbark.svg)](https://badge.fury.io/py/IRONbark)
[![Python package](https://github.com/Zentetsu/IRONbark/actions/workflows/python-package.yml/badge.svg?branch=master)](https://github.com/Zentetsu/IRONbark/actions/workflows/python-package.yml)
![Upload Python Package](https://github.com/Zentetsu/IRONbark/workflows/Upload%20Python%20Package/badge.svg)
[![Python](https://shields.io/badge/python-3.10-blue.svg)](https://www.python.org/downloads/release/python-380/)
[![License: GPL v3](https://img.shields.io/badge/License-GPL%20v3-blue.svg)](http://www.gnu.org/licenses/gpl-3.0)
