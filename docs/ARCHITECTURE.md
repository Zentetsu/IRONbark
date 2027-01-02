# IRONBark 2 — Architecture

How the code is cut. The expected values are in `docs/spec/`; this file says where each responsibility lives.
The pages for users are in [`docs/wiki/`](wiki/Home.md).

## 1. Two programs

| Program | Stage | Is |
|---|---|---|
| the node library | 1 | the C library `ironbark` and its Python binding; works on one machine |
| the bridge | 2 | a separate program, one per device, that copies topics between machines (spec 4) |

They meet only through two shared memories of the bridge, the request list and the status (spec 4), and one file that the nodes
lock and the bridge looks at. A node may start the bridge, as a program of its own (spec 4 §2). A node has no network code
and no thread. The bridge is built on the internal modules of the node library (errors, names, the lines
of the request list, the fields of the status).

## 2. The node library

One module, one responsibility.

```
ib_node_load("robot.json")              ib_read_int(topic, "tick", ...)
          |                                      |
          v                                      v
   file  -->  node  -->  topic  ----------->  SharedMemory 2
                            |
                          error
```

| Module | Responsibility | Spec |
|---|---|---|
| `file` | reads a node file and checks it; gives a plain description (name, hosted topics, guest topics). Creates nothing | 2 |
| `node` | holds a node and the list of its topics; creates and closes them, all or nothing | 6 |
| `topic` | one topic: its SharedMemory handle, hosted or guest, and the finding of an absent host | 3 |
| `request` | the line a guest topic writes in the request list of the bridge, when its host is not on the machine | 4 |
| `status` | the two times the bridge measured about a topic, its age and its delay, read when the program asks | 4 |
| `machine` | reads the file of the machine, `~/.ironbark/bridge.json`, and checks it; gives a plain description. Starts nothing | 4 |
| `presence` | the lock by which a node says that it is there; the look of the bridge at it | 4 |
| `starter` | starts the bridge with a node, if the machine has one and it does not run; gives the warning | 4 |
| `error` | turns an error of SharedMemory into an error of IRONBark; keeps the last code of SharedMemory | 5 |
| `ironbark.c` | the public functions, each one a few lines that call the modules above | 6 |

Rules between modules:

- `file` knows neither `node` nor SharedMemory: it is tested with JSON files alone.
- `machine` is used by both programs: the node tells that the file is wrong, `ib_bridge` does what it says.
- `presence` and `starter` know no node: `node` calls them, once it is made.
- `topic` knows no node file: it is tested with SharedMemory alone.
- Only `topic` and `error` call SharedMemory; `request` and `status` do it through a topic, the
  request list and the status being two.
- The Python binding calls the public functions only, and holds no behaviour of its own except `get` (spec 7).

### The bridge

One thread, and no call that waits but `poll`. The program only calls `ib_bridge_step` in a loop.

| Module | Responsibility |
|---|---|
| `link` | the bridge: listens, connects, greets, keeps one connection per peer, gives each message to the side it concerns, does one round of work |
| `imports` | the side of the guests: what is asked to the peers, and the copies made |
| `exports` | the side of the host: what the peers asked, and the sources read |
| `connection` | one connection: the messages that wait to be sent, the bytes received, the signature of each message, added and checked, the round trip and when the peer was last heard |
| `discovery` | the announcements: its UDP socket, where they are sent and when, and those of the other bridges; connects to nobody |
| `net` | the TCP sockets and the addresses; knows nothing of the messages |
| `wire` | the messages as bytes; no socket |
| `proof` | what a bridge gives to prove that it has the key of the group; `link` sends it and checks the one of the peer. Also what signs the messages after it, used by `connection` |
| `digest` | SHA-256 and HMAC-SHA-256, at once or in parts, the comparison of two digests, the wiping of a secret; knows nothing of the bridge |
| `event` | what the program is told |
| `source`, `copy`, `values`, `definition`, `requests`, `measures` | SharedMemory: one topic read, one copy hosted, its values, its definition, the request list, the status; no network |

`imports` and `exports` only mark a connection as broken; `link` alone closes it, so that nobody uses a closed one.
The key file is read by the program; the bridge is given its bytes. So are the settings of the file of the machine, the log, and
the stop after the last node (`--auto`): `link` knows nothing of them.
`discovery` only tells `link` who was heard; `link` decides whether to connect, for it knows the connections.

## 3. Folders

```
project/ib/include/ironbark/    public header
project/ib/src/                 file/  node/  topic/  request/  status/  error/
                                machine/  presence/  starter/  ironbark.c
project/bridge/src/             the bridge: requests/ (its side of the request list), measures/
                                (its side of the status), source/ (a topic read on
                                the machine of its host), copy/ (its copy on another machine), definition/ and
                                values/ (what the two exchange), wire/ (the messages), digest/ and proof/ (the key
                                of the group), net/ and connection/ (the
                                sockets), discovery/ (the announcements), imports/ and exports/ (the two sides of a topic), event/, link/ (the
                                bridge itself)
project/tools/ib_bridge/        the bridge program
project/tests/                  one folder of tests per module, then the public API
bindings/python/                the package ironbark and its tests
```

## 4. SharedMemory at build time

D-27. The logic is in `cmake/SharedMemory.cmake`.

| Case | What the build does |
|---|---|
| SharedMemory installed, version 2.x at or above the one needed | uses it |
| SharedMemory installed, another major version | stops with a message |
| none installed | pulls the fixed commit, builds it on its own, installs it inside the build folder, and uses it |

SharedMemory is built as its own project and not added to IRONBark's: its options and install rules stay apart.
`-DIB_SHAREDMEMORY_SOURCE=<folder>` builds a local copy of the sources in place of the pulled commit, with no
network.

The Python package does not use this file to build: see section 5.

## 5. Python package

D-27. `pip install` compiles everything; no CMake, nothing to build by hand.

| Built | From | By |
|---|---|---|
| `ironbark._core`, the extension module | IRONBark's C files (`project/ib/src`), SharedMemory's C files, and `flat.c`, together | `bindings/python/build_ffi.py` (cffi) |
| `ironbark/bin/sm_cleanup`, the cleanup utility of SharedMemory | SharedMemory's C files | `setup.py` |
| `ironbark/bin/ib_bridge`, the bridge; it prints the version of the package | `project/bridge/src`, `project/tools/ib_bridge`, and the C files of the module | `setup.py` |

cJSON, which both libraries carry in the same version, is compiled from IRONBark's copy.

**Where SharedMemory's C files come from.** They are in `dependencies/sharedmemory/`, which git ignores.
`tools/fetch_sharedmemory.py` puts them there: it reads the repository and the commit in
`cmake/SharedMemory.cmake`, the one place where they are written.

| Case | What to do |
|---|---|
| install from the repository | run `python tools/fetch_sharedmemory.py` once, and again when the commit changes; then `pip install .`. Without the folder the build stops and names the script |
| no network | `IB_SHAREDMEMORY_SOURCE=<git checkout>` makes the script take the same commit from it |
| install from a source package | nothing: `MANIFEST.in` puts the folder inside the source package |

The modules of the package, one responsibility each:

| Module | Responsibility |
|---|---|
| `_node` | the class `Node` |
| `_topic` | the class `Topic`: reads and writes the fields, one by one, together, or without a copy |
| `_fields`, `_codec`, `_values`, `_dtypes` | the values of Python and of C, from one to the other: the code of SharedMemory's binding, adapted |
| `errors` | the exceptions, one per code |
| `_runtime` | at import: tells SharedMemory where the packaged cleanup utility is, and IRONBark where the packaged bridge is |

A topic asks the library for the description of a field at each call: its host may have come back with other
fields, and only the library knows.

## 6. Installed files

D-46. `cmake --install` is how a C program gets IRONBark without its sources; a Python program has pip (section 5).

| Installed | Where, under the prefix | From |
|---|---|---|
| the library `libironbark` | `lib` (`lib64` on some systems) | `project/ib/CMakeLists.txt` |
| the public headers `ironbark.h`, `error.h` | `include/ironbark` | the same |
| the CMake package: `find_package(IRONBark)`, target `IRONBark::ironbark` | `lib/cmake/IRONBark` | the same, and `cmake/IRONBarkConfig.cmake.in` |
| the program `ib_bridge` | `bin` | `project/tools/ib_bridge/CMakeLists.txt` |
| SharedMemory, when it was pulled: library, headers, CMake package, `sm_cleanup` | the same folders | `cmake/SharedMemory.cmake` |

Not installed: the static libraries, the internal headers, the tests, Unity.

- **The package asks for SharedMemory.** `ironbark.h` includes SharedMemory's header, so `find_package(IRONBark)` looks
  for SharedMemory too, first beside IRONBark.
- **A SharedMemory that was pulled is installed with IRONBark**: without it, what is installed can't be used. The build
  of SharedMemory (section 4) is given IRONBark's folders and builds `sm_cleanup`, so that its own install, inside the
  build folder, is copied as it is.
- **Another SharedMemory is never replaced.** If the prefix holds one whose version file is not the same, nothing is
  installed and the message says to configure IRONBark again with this prefix: it then uses that one (section 4).
- **The installed files can be moved together.** `libironbark` and `ib_bridge` look for SharedMemory from their own
  folder (`$ORIGIN`, `@loader_path` on macOS), then where it was found at build time when it was an installed one.
- **A second configuration of a build folder** forgets where the pulled SharedMemory was found: it is not an
  installed one, and it is built again if the commit changed.
