# IRONBark documentation

IRONBark is a small ROS-like library: it lets several programs share data, in Python or in C, on Linux and macOS.

A program creates a **node**. A node **hosts** topics, and is a **guest** of the topics of other nodes. A **topic** is a
set of named values, such as the level and the voltage of a battery. The host and its guests read and write these values
as they read and write a dict.

On one machine, a topic is a shared memory, made with [SharedMemory](https://github.com/Zentetsu/SharedMemory)
version 2. Between machines, a program named the **bridge** copies the topics over the network. The code of a node is the
same in the two cases.

This is the documentation of **version 2**, a full rewrite. Programs written for version 1 need changes:
[Coming from version 1](Migration.md).

# Getting Started

* [Installation instructions](Installation.md)
* [Tutorial](Tutorial.md): a host and a guest, step by step
* [JSON](JSON.md): the file of a node and the definition of a topic
* [Processes](Processes.md): what happens when a host is absent, stops, crashes or comes back
* [Several machines](Several-machines.md): the bridge

# Package Reference

* [Node](Node.md): `ironbark.Node`, and the topics it gives
* [IBError](IBError.md): the errors and the warnings
* [C API](C-API.md): the same library from C

# More

* [How it works](How-it-works.md): a topic on one machine and on two, in two diagrams
* [Coming from version 1](Migration.md)
