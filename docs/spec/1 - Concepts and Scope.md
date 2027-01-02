# 1 - Concepts and Scope

## 1. Goal

IRONBark is a ROS-like system: it lets several programs or processes communicate, through SharedMemory 2 when they
run on one machine, or through sockets.

Of what ROS provides, IRONBark keeps only the communication, and makes it as simple as possible: the user describes
the communication of a program in **one JSON file**, and IRONBark implements it. The program then reads and writes
values; it writes no communication code.

IRONBark 2 has the same goal as IRONbark 1. It is a full rewrite: a C11 library with a Python binding.

**IRONBark is low level** (D-18). It gives the means to communicate; some parts are left to the user's program.
When a function could be either in IRONBark or in the program, it is in the program.

## 2. Communication functions

On one machine, every function is carried by SharedMemory 2 (D-13).

| Function | What it is | Carried by |
|----------|------------|------------|
| Topic | named values that processes share | a shared memory. Its host and its guests may write to it; a guest may update a part of it (D-02) |
| Service, action | a method one process offers and others call | not in version 2.0 (D-16); two topics and a number that pairs them, written by the program |
| Parameter | a setting read and changed at run time | a shared memory, as it is |
| Discovery | finding a topic | its name, on one machine; the bridges of IRONBark across machines (D-08) |

### Node, host, guest

A **node** is one IRONBark instance in a program (D-19). It is a combination of topics (D-20):

- the topics it **hosts**: it created them and owns them;
- the topics it is a **guest** of: another node hosts them, and it opened them.

A node may host several topics. It may also have only hosted topics, or only topics it is a guest of (D-21).
Both kinds are given the same two ways: listed in the JSON of the node, or added by calls.

**One JSON defines one topic** (D-15), in a file of its own or inline in the JSON of a node (spec 2).

Writing and reading are not roles: a host and a guest may both write to a topic and read from it (D-02).

### Words of SharedMemory

"Producer" and "consumer" are SharedMemory words: the producer created the shared memory, a consumer opened it.
IRONBark does not use them for its own roles (D-19). A host is always the producer of the shared memory of its
topic, and a guest always a consumer of it.

### Question and answer

**IRONBark 2.0 has topics only: no services and no actions** (D-16). A program that needs a question and its
answer builds it from two topics, with a number that pairs them:

```
mission  hosts  goal  { id: 12, x: 2.0, y: 0.5 }
planner  hosts  path  { goal_id: 12, points: [...] }
```

The node that asks writes the goal with a new number; the node that answers writes its result with the same
number, so the first one knows which question the answer belongs to. Services may be added in a later version if a
need appears; the words kept for them are **server** and **client**.

### Latest value

**A topic holds its latest value** (D-17). A value that must be queued is declared as a list field in the JSON of
the topic, in place of a single value; the program fills and empties the list. IRONBark adds no queue of its own.

## 3. What IRONBark does not do

- **It does not wake or notify a process** (D-14). A guest never wakes a host, nor a host a guest. The
  program decides when it reads, writes or looks for a request. When something has failed, a wake-up mechanism only
  causes more errors.
- **It does not store, describe or lock the values**: SharedMemory 2 does, and reports that the owner of a shared
  memory is absent, closed or killed. IRONBark decides what to do with that report (spec 3).

## 4. Across machines

SharedMemory works on one machine. Across machines the work is done by the **bridge**, a separate program of
IRONBark, one per device, in the way `sm_cleanup` serves SharedMemory (D-07, D-08).

- **A node never knows whether a topic is remote.** Its code and its JSON are the same wherever the host runs. A
  node has no network code and no thread for it.
- On the machine of a guest, the bridge re-creates the remote topic as a local shared memory and keeps it up to
  date. On the machine of the host, the bridge is a normal guest of the topic.
- The user does not handle the bridge: it starts by itself, once a group name is set on the device. Without a
  group name IRONBark stays local.

The rules of the bridge and the bytes exchanged are in spec 4.
