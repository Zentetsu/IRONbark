# IRONBark 2 — Specs

The specs are the reference for every expected value. Each one is written, then reviewed, before its code.
The pages for users are in [`docs/wiki/`](../wiki/Home.md).
⚠ **D-nn** marks a part that depends on an open decision of `docs/DECISIONS.md`.

| # | Spec | Says | State |
|---|------|------|-------|
| 1 | Concepts and Scope | the goal; the communication functions provided; what IRONBark leaves to SharedMemory | written |
| 2 | JSON Files | the JSON of a topic and the JSON of a node | written |
| 3 | Connection Policy | what happens when a host is absent, stops, is killed or comes back | written |
| 4 | Remote Protocol | the bridge: its rules, and the bytes exchanged between two machines | written |
| 5 | Error Definition | every error, its class and when it is raised | written |
| 6 | C API | every public function, its arguments and results | written and reviewed |
| 7 | Python API | the binding: every public name, and how it maps to the C API | written and reviewed |

## What is already fixed

- IRONBark 2 is built on SharedMemory 2, at the commit that `cmake/SharedMemory.cmake` names (D-27): the data of a topic is
  described by a SharedMemory schema, and its fields are read and written through SharedMemory. The Python package has
  its own copy of SharedMemory's C code, and does not depend on the package `sharedmemory`.
- Connection management is the job of IRONBark, not of SharedMemory: SharedMemory reports that a producer is absent,
  closed or abandoned; IRONBark decides what to do then.
- IRONBark 2 is a full rewrite in C11 with a Python binding (D-03).
- Installation by `pip` or `conda` only.
