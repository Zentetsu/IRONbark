# IRONBark 2 — Decisions

Why version 2 is the way it is. The code, the tests and the specs name a decision by its number (`D-27`, `D-41`): each
one is defined here, with the question it answers, the choice, and what was considered and dropped.

The first ones were settled before any code was written, one at a time; the later ones were found while writing the
code, the tests and the bridge. Numbers are append-only: a settled item keeps its number, and a new one takes the next
free number, so the order of the file is not the order of the numbers. An item that was changed later says which item
changed it.

"1.x" is IRONbark 1.3, the last version of the old architecture. The specs are in `docs/spec/`.

## Scope

- [x] **D-01 — What IRONBark does.**
  Decision (2026-12-31): the same goal as version 1. A ROS-like system that lets programs and processes communicate
  through SharedMemory 2 or through sockets. It keeps only the communication part of what ROS provides and makes it
  as simple as possible: the user describes the communication in a JSON file, and IRONBark implements it.
  The sender/listener model of 1.x is not kept as it is: what replaces it is D-13.

- [x] **D-02 — May a listener write?** 1.x: yes when local, no when remote.
  Decision (2026-12-31): yes. Any process may write to a topic, and a consumer may update a part of it.
  A guest of a remote topic may write too (D-08).

- [x] **D-03 — Python only, or a C core with a Python binding** as SharedMemory has?
  Decision (2026-12-31): a full rewrite in C with a Python binding, as was done for SharedMemory.

- [x] **D-13 — Which ROS communication functions IRONBark 2 provides.**
  Decision (2026-12-31): all of them are carried by SharedMemory 2 on one machine.
  - **Topics**: a shared memory. Any process may write to it; a consumer may update a part of it.
  - **Services and actions**: a shared memory that lists the methods, and for each one who asks for it and where
    the result goes. Not in version 2.0: see D-16.
  - **Parameters**: a shared memory; nothing to add to SharedMemory.
  - **Discovery**: by name on one machine, as SharedMemory does; across machines by the sockets of IRONBark (D-07).

- [x] **D-14 — Does IRONBark wake or notify a process?**
  Decision (2026-12-31): no. A consumer never wakes a producer, nor a producer a consumer. The program that uses
  IRONBark decides when it reads, writes or looks for a request. Reason: when something has failed, a wake-up
  mechanism only causes more errors.

- [x] **D-15 — Who owns a topic.** SharedMemory has one creator per shared memory; when it stops, the others get
  "closed" or "abandoned".
  Decision (2026-12-31): one JSON file defines one topic. The node that hosts the topic creates it
  and owns it (D-20).

- [x] **D-16 — Layout of a service: whether its methods sit in a hosted topic or in a shared memory of their own,
  its requests, replies, sizes, and how a stopped caller or server is found and
  cleared.** Agreed (2026-12-31): both sides can be checked, and what a side that stopped abruptly left behind is
  cleared. To write: how each side is checked (SharedMemory reports a producer that was killed; a consumer is not
  reported today), and what a full list of requests gives.
  Agreed (2026-12-31): the server always declares the prototype of each method (arguments, result) in its JSON. A
  client that does not know a prototype reads it from the shared memory.
  Agreed (2026-12-31): services, and later actions, never sit in a topic. The node creates shared memories of their
  own for them, beside its hosted topics, so that a topic holds only its data.
  Decision (2026-12-31): IRONBark 2.0 has topics only, no services and no actions. A system of nodes
  that read and modify each other's topics needs none, and a service layer would make IRONBark
  heavier than wanted (D-18). A program that needs a question and its answer builds it from two topics, with a
  number that pairs them; the wiki shows this pattern. To see again later if a need appears. Notes kept for that
  day: the two points agreed above; one shared memory per service, a group of methods the user chooses, was the
  option preferred; the layer would be thin (send a request, take the next request, write the reply), with no
  function called by IRONBark.

- [x] **D-17 — A topic keeps its latest value only (a state), or also a queue of messages (events)?**
  Decision (2026-12-31): the latest value. When a queue is wanted, it is declared beforehand in the JSON of the
  topic, as a list field in place of a single value. IRONBark adds no queue of its own.

- [x] **D-18 — How much IRONBark does for the user.**
  Decision (2026-12-31): IRONBark is a low-level ROS-like solution. It gives the means to communicate; some parts
  are done by the user's program (when to read, how a queue is filled and emptied, …). When a function could be
  either in IRONBark or in the program, the default is the program.

- [x] **D-19 — Words for the roles.**
  Decision (2026-12-31):
  - "Producer" and "consumer" are SharedMemory words (who created the shared memory, who opened it). IRONBark does
    not use them for its own roles; they appear only when a spec speaks of the shared memory underneath.
  - A node **hosts** a topic it created, and is a **guest** of a topic it opened.
  - Giving or using values has no role name: a node writes to a topic or reads from it.
  - The two sides of a service, if services are added one day (D-16): **server** and **client**.
  - An IRONBark instance is a **node** (the ROS word): `ib_node_t` in C, `ironbark.Node` in Python. "Module", the
    word of 1.x, is not used: in Python it means a `.py` file.

- [x] **D-20 — What an IRONBark instance (a node, D-19) is.**
  Decision (2026-12-31): one node is a combination of topics it hosts and topics it is a guest of: in
  SharedMemory words, producers and consumers. It may host several topics, as 1.x could.

- [x] **D-21 — The edges of a node.**
  Decision (2026-12-31):
  - A node may have only hosted topics, or only topics it is a guest of.
  - Hosted topics and guest topics are both given the same two ways: listed in the JSON of the node, or added
    by calls.
  Services are not in version 2.0 (D-16).

## Connection

- [x] **D-04 — A guest whose host is not there.** 1.x: `module[name]` is `None`, so `module[name]["tick"]`
  raises `TypeError`.
  Decision (2026-12-31):
  - The topic object always exists: `node["camera"]` gives it whether the host is there or not.
  - Reading or writing a field of a topic whose host is not there is an error, one IRONBark error made for this
    case. No `None`, no warning ("`None` plus a warning" was considered and dropped).
  - `node["camera"].available` says whether the host is there, without any error. A program checks it first, or
    catches the error.
  - Three ways to read are allowed (2026-12-31): catch the error; ask `available` first; or
    `node["camera"].get("tick", default=0)`, which gives the default when the host is not there and never raises
    for that reason. `get` covers an absent host only: a field that does not exist is still an error.

- [x] **D-05 — When a guest looks for its host again.** 1.x: at each call, once, without waiting.
  Decision (2026-12-31): IRONBark follows the mechanism of SharedMemory (a handle that follows its producer, checked
  when the program reads or writes, without a thread), and opens the topic again by name in the cases where
  SharedMemory gives up: a host that was never started, one away longer than SharedMemory's wait, one that comes
  back with other fields. The program calls nothing: the topic works again at its next read, write or `available`.
  - A call on an absent host answers at once: it does not wait for the host. A program that wants to wait does it
    itself, with `available`.

- [x] **D-06 — What a host does when another host of the same topic is running or was killed.**
  Decision (2026-12-31): what SharedMemory does, with nothing added.
  - The other host is still running: an error for the node that tried to host the topic.
  - The other host is dead (killed, it left its shared memory behind): success. The new host takes the name and
    creates the topic afresh; the guests find it at their next call (D-05).

## Remote

- [x] **D-07 — Keep the remote (socket) transport?** 1.x: TCP, JSON text, no authentication, the first sender of a
  module only, one value asked at a time.
  Decision (2026-12-31): yes, implemented inside IRONBark. It is what covers discovery and communication across
  machines, which SharedMemory cannot do. Its protocol is D-08.

- [x] **D-08 — The socket part: its protocol, how a process on another machine is found, which functions it
  carries (topics only, or parameters too), whether a remote consumer may write, and who may connect.**
  Needs (2026-12-31): a robot monitored from a laptop (reads only), and a node on a dedicated computer (a
  simulator) that reads the robot's topics and whose topics the robot's nodes read.
  Agreed (2026-12-31): the code is the same for a local and a remote topic, as 1.x aimed at; only the node's JSON
  says that a topic is on another machine. A remote read is slower and its value may be older.
  Agreed (2026-12-31): the network work is done by a separate program, a "bridge", one per machine, in the way
  `sm_cleanup` serves SharedMemory. It is a normal guest of the local topics and passes them to the other
  machines. A node has no network code and no thread for it; a network fault stays in the bridge. The thread
  inside the node, as in 1.x, was considered and dropped.
  Agreed (2026-12-31): on the receiving machine the bridge re-creates a remote topic as a local shared memory and
  keeps it up to date. A node only ever uses shared memory and never knows whether a topic is remote: neither its
  code nor its JSON says so (this replaces "only the node's JSON says", above). When the network is lost the
  bridge closes the copy, and the guest sees "host not there" (D-04). The user does not handle the bridge: one runs
  on every device and manages the communication with the other connected devices.
  Agreed (2026-12-31): the bridge copies a topic on demand only: when a node asks for a topic that is not on its
  own machine, its bridge asks the other devices; the copying stops when no node of the machine uses the copy any
  more. Copying every topic all the time was considered and dropped (camera images would travel for nothing).
  Agreed (2026-12-31): the bridges find each other by themselves on the local network (each announces itself); a
  list of addresses can be added on a device for a network where the announcements do not pass.
  Agreed (2026-12-31): a guest may write on the copy of a remote topic, as on a local topic (D-02); the bridge
  sends the change back to the machine of the host, where it is written into the real topic. Two writers of one
  field: the last change to arrive wins, as on one machine. A read-only copy was considered and dropped.
  Agreed (2026-12-31): a bridge talks only to the bridges of its group: same group name, and, when a secret key
  is set (a file on each device), proof of holding the same key. The key is optional. Talking to any bridge
  found was considered and dropped: anyone on the network could move the robot, and two robots would mix.
  Agreed (2026-12-31): the bridge starts by itself with the first node of a device, and only when a group name is
  set on that device. Without a group name IRONBark stays local and nothing goes on the network.
  Agreed (2026-12-31): a topic name is unique in a group. When two machines answer for one name, the bridge that
  asked makes no copy and records the conflict; the node sees "host not there". A node on a machine that hosts
  the topic uses its local one. Taking the first answer was considered and dropped.
  Agreed (2026-12-31): between two bridges every value travels by TCP in version 2.0; UDP is used only for the
  announcements. A UDP mode for chosen topics may be added later without changing any node.
  Decision (2026-12-31): the points agreed above, together. The network carries topics only (D-16). The details
  (messages, ports, how often a bridge reads a topic, how a node's request reaches its bridge, where the group
  name and the key are stored) are written in spec 4.

## Description file and API

- [x] **D-09 — The JSON files.**
  Decision (2026-12-31): one JSON defines one topic (D-15), and the JSON of a node lists its hosted and guest
  topics (D-21). In the node file, a hosted topic is given either inline, in the style of 1.x, or by the path of
  its own file. The definition of a topic is written the same way in both places: what is inline is exactly what
  the file would contain.
  The keys of the node file are D-22.

- [x] **D-22 — The keys of the two files.**
  Decision (2026-12-31):
  - The definition of a topic is a SharedMemory 2 schema, with no IRONBark key added.
  - **In a file of its own** it is complete, with its `name` and its `version`: the file can be used with
    SharedMemory alone, without IRONBark.
  - **Inline in the node file**, `name` and `version` may be left out. IRONBark adds them when it creates the shared
    memory of the topic: the name is the key the topic has in the node file, the version is the one of the
    SharedMemory schema format IRONBark is built for.
  - The node file lists its topics under the keys `host` and `guest` (1.x: `sender`, `listener`).
  - A `name` in a definition, inline or in a file, must equal the key the topic has in `host`. A different name is
    an error (as `IRONNameMismatch` in 1.3); the key does not win.
  - The node file carries a required `"version": 2` of its own. It lets IRONBark 2 recognise a 1.x file and say
    so, and leaves room to change the format.
  - A relative path in `host` is relative to the folder of the node file, not to the folder the program was
    started from.
  A topic on another machine is listed in `guest` like a local one (D-08).

- [x] **D-23 — Shape of the C functions.**
  Decision (2026-12-31), for spec 6:
  - Every function that can fail returns an error code, and gives its result through a pointer, as the C API of
    SharedMemory does.
  - **When a read fails, the value it was given is left untouched.** A program sets its default before the call:
    this is the C form of `get` with a default (D-04).
  - `get` with a default exists in the Python binding only. It calls the same C read and gives the default when the
    code is "host absent"; any other code is raised.

- [x] **D-10 — Names of the API.** 1.x: `addSender`, `getValue`, `getLSAvailability`… Move to PEP 8 names
  (`add_sender`)? Keep the old names as aliases for a time?
  Agreed (2026-12-31): new names only, in the style of each language (`snake_case` in Python), built on the words
  of D-19. No alias of a 1.x name: the JSON and the behaviour change too, so aliases would give a false impression
  of compatibility. A program that is not ready stays on 1.3.
  Agreed (2026-12-31), Python: `ironbark.Node(file)` or `ironbark.Node(name=...)`; `node.host(name, definition)`;
  `node.guest(name)`; `node[name]` gives the topic; `topic[field]` to read and to write one field; `topic.read()`,
  `topic.write({...})`; `topic.get(field, default=...)`; `topic.available`; `node.close()`. `read`, `write`,
  `available` and `close` are the words of SharedMemory.
  Agreed (2026-12-31), C: `ib_node_load(path, &node)`, `ib_node_create(name, &node)`;
  `ib_node_host(node, name, definition_path)` (a path only, as `sm_create`; the `dict` of Python is written to a
  temporary file by the binding, agreed 2027-01-01); `ib_node_guest(node, name)`; `ib_node_topic(node, name, &topic)`;
  `ib_read_<type>(topic, field, &value, &is_none)` and `ib_write_<type>`, one for one with the `sm_read_` and
  `sm_write_` families; `ib_topic_available(topic, &available)`; `ib_node_close(node)`. Types `ib_node_t`,
  `ib_topic_t`; success is `IB_OK`.
  Decision (2026-12-31): the principle and the two lists above. Exact signatures are written in specs 6 and 7.

- [x] **D-11 — Threads.** A SharedMemory handle is used by one thread. Is a node used by one thread only, or does
  IRONBark give each thread its own handle?
  Decision (2026-12-31): a node is used by one thread, the one that created it, like a SharedMemory handle.
  IRONBark starts no thread of its own (the network work is in the bridge, D-08). A program with several threads
  gives each thread its own node, or protects one node with its own lock.

- [x] **D-12 — Package name and version.** `ironbark` 2.0.0, released from the IRONbark repository?
  Decision (2026-12-31): the PyPI project stays `IRONbark` (`pip install IRONbark` gives version 2); the code
  imports `ironbark`, all lower case; the version is 2.0.0, preceded by release candidates (`2.0.0rc1`); it is
  released from the IRONbark repository; version 1
  stays available as 1.3.x, and a program written for it asks for `IRONbark<2` once 2.0.0 is final.

- [x] **D-24 — The errors.**
  Decision (2026-12-31): six errors of IRONBark, all under `ironbark.IBError`: host absent, already hosted,
  unknown topic, unknown field, name mismatch, invalid file ("fine for the moment": the list may change). An
  error of SharedMemory that is none of these reaches the program as one IRONBark error that carries the original
  code and message: `IBSharedMemoryError`, `IB_ERR_SHAREDMEMORY`. Passing SharedMemory's error as it is, and one
  IRONBark error per SharedMemory error, were considered and dropped. Spec 5.

- [x] **D-25 — Small rules of the node file.**
  Decision (2027-01-01): a node name follows the pattern of a SharedMemory name (`[a-zA-Z][a-zA-Z0-9_]*`, 1 to 25
  characters); an unknown key is an error, `info` excepted; a file with neither `host` nor `guest` is accepted and
  gives a node with no topic.

- [x] **D-26 — How a node tells the bridge what it wants.**
  Decision (2027-01-01): through a request list, a small shared memory that the bridge hosts. The library writes
  the name of a guest topic that is not on the machine once, when the guest is set up; again only if the bridge
  has restarted (seen at a read that finds the host absent); and removes it when the node closes. Nothing is
  written at a normal read or write. Without a bridge the list does not exist and nothing is written. Spec 4.

- [x] **D-27 — How IRONBark gets SharedMemory's C code.** `pip install sharedmemory` compiles the C code inside the
  Python module and leaves no C library to link.
  Decision (2027-01-01):
  - C library, with CMake: an installed SharedMemory is used when its version is right (2.x at or above the one
    IRONBark is written for, never a 3); an installed one of a wrong version stops the build with a message; with
    none installed, a fixed commit of SharedMemory is pulled and built.
  - Python package: SharedMemory's C files are pulled once, when a release is made, and put inside the source
    package. A user of pip or conda downloads nothing more and builds nothing by hand; conda builds with no network.
  - The pull is fixed on a commit, not on a tag name.
  - Carrying SharedMemory as a git submodule, and asking the user to install the C library first, were considered
    and dropped.
  - Later improvement: a conda package of SharedMemory that also installs the C library, so that conda users have
    one copy.

- [x] **D-28 — Why a call was refused.**
  Decision (2027-01-01): `ib_last_error_message()`, on the pattern of `sm_last_error_message()`: the sentence that
  says why the last call that creates a node or a topic was refused in this thread. In Python it is the text of
  the exception.

- [x] **D-29 — The warning SharedMemory prints when a guest loses its host.**
  Decision (2027-01-01): left as it is. The program silences it with SharedMemory's own call
  (`sm_set_warning_handler`, `sharedmemory.silence_warnings()`). IRONBark silencing it by default was considered
  and dropped: SharedMemory has one warning setting for the whole process, and IRONBark would override the choice
  of a program that also uses SharedMemory directly.
  Addition (2027-01-01): in Python the package `ironbark` carries its own copy of SharedMemory, which
  `sharedmemory.silence_warnings()` does not reach. `ironbark.silence_warnings(silent=True)` passes the request to
  that copy. The default is unchanged: the warning is shown.

- [x] **D-30 — A topic added twice to a node, and three codes added while writing the code.**
  Decision (2027-01-01): a name is in a node once; adding it again, hosted or guest, is `IB_ERR_TOPIC_EXISTS`
  (`IBTopicExistsError`), an error of its own and not `IB_ERR_ALREADY_HOSTED`, which means that another running
  node hosts the topic. Added while writing the code, and confirmed in D-44: `IB_ERR_INVALID_NAME`
  (a wrong name given by a call), `IB_ERR_NO_MEMORY`, `IB_ERR_INVALID_ARGUMENT` (a missing argument).

- [x] **D-31 — What a failed read leaves untouched.** D-23 says: the value. SharedMemory sets its results before it
  knows whether a read succeeds.
  Decision (2027-01-01): a number (int, unsigned int, bool, float) is left untouched: IRONBark reads it apart and
  copies it on success. For a buffer (string, numpy, list, dict), the length, the count and `is_none` are left
  untouched, and the content of the buffer is not to be used after a failed read. A read on a topic whose host is
  not there touches nothing at all. One exception, on the pattern of SharedMemory (agreed 2027-01-01):
  for a buffer too small, the length or the size used says how much is needed. Leaving buffers untouched too was considered and dropped: every large read
  (a camera image) would be copied twice.

- [x] **D-32 — The inside of the request list** (D-26).
  Decision (2027-01-01): a shared memory `ironbark_requests` (a reserved name) with a dict of lines and an `id`.
  Each node writes its own lines only: key "process number / topic name", value true, or none once closed. A topic
  is wanted while one line says true and its process is alive, so a crashed node asks for nothing. The bridge
  cleans the list from time to time and changes `id`; a node writes its line again when `id` is not the one it
  wrote under. Detail added while writing the tests: the key also has a serial,
  `<process number>.<serial>/<topic name>`, so that two nodes of one process have a line each. Spec 4 §5.

- [x] **D-33 — What two bridges exchange about a topic.**
  Decision (2027-01-01): the definition once, as the JSON text that SharedMemory gives for an open shared memory
  (`sm_definition`, added to SharedMemory 2.0.0rc3 for this): the bridge of the host is a guest and never sees the
  host's JSON file. Then the values as one block, all fields from the same moment. The layout of the block was
  chosen while writing the code: spec 4 §8. SharedMemory is pinned on the
  commit of 2.0.0rc3.

- [x] **D-34 — The link between two bridges: what was chosen while writing the code.** Confirmed in D-44.
  Agreed (2027-01-01): five messages, WANT, DEFINITION, VALUES, GONE, DROP. The rest, in spec 4 §5 to §8:
  - a sixth message, HELLO, the handshake the five imply: magic `IRBK`, version 1 (2 since D-36), a random id, the group;
  - TCP port 47800; the options `--port` and `--peer`, and the lines the program prints;
  - the request list read every 100 ms, topics and copies every 10 ms;
  - only the fields that changed are sent, both ways; what is received is not sent back;
  - of two connections between the same bridges, the one that the smaller id started stays;
  - a peer tried again every second, every 10 seconds when the name of its machine is unknown; the address of a name is
    asked once and kept, and asking may stop the bridge for some seconds: an IPv4 address never does;
  - a greeting within 5 seconds; a machine that is cut is lost after 5 seconds;
  - limits: 256 MiB per message, 1 MiB waiting per peer, 64 connections, 4096 topics wanted per peer;
  - after a conflict, or after a DROP because the topic is hosted on the machine or its definition is refused, the topic
    is not asked again until it is no longer wanted and wanted again.
  Writes that cross: settled by D-35.

- [x] **D-35 — A host and a remote guest that write the same field at the same moment.** The two values cross on the
  network, and the topic and its copy would keep different values until the next change of the field.
  Decision (2027-01-01): the topic is the reference. The bridge of the host sends back what the topic holds for each
  field it has written from a copy; the copy always ends with the values of its topic. Leaving it as it was, was
  considered and dropped. Spec 4 §6.

- [x] **D-36 — How old the values of a remote topic are.** The program needs to know how late its values may be.
  Decision (2027-01-01): two numbers, reported only: on the guest side the age, `topic.age`, `ib_topic_age`: the time since
  the bridge last heard from the machine of the host; on the host side the delay, `topic.delay`, `ib_topic_delay`: how long
  the values take to reach the slowest remote guest. IRONBark never acts on them: the program decides what is stale.
  Spec 4 §9, specs 6 and 7.
  Chosen while writing the code, and confirmed in D-44:
  - two messages, PING and PONG, every 100 ms; the protocol is now version 2, and a bridge of version 1 is refused: both
    machines must have the new bridge;
  - the delay is half the last round trip, not an average; it keeps its last value while the peer is silent;
  - the age is 0 when there is no number, also once the lost copy is closed (5 seconds, spec 4 §7): it is read together with
    `available`;
  - a second shared memory `ironbark_status` (a reserved name), written by the bridge only, with two dicts, 2048 topics in
    each; above, a topic has no number;
  - the program prints one line at the first round trip of a connection.

- [x] **D-37 — How the bridges find each other.** Until now each one was given by hand.
  Decision (2027-01-01): each bridge announces itself once a second by UDP broadcast on the local network, with the name of
  its group in clear, and connects over TCP to the bridges of its group that it hears. A fingerprint of the name in its
  place was considered and dropped. `--peer` is kept, for the networks that broadcasts do not cross, and both work together.
  Spec 4 §4.
  Chosen while writing the code, and confirmed in D-44:
  - UDP port 47800, the same number as the TCP port, and no option to change it; the magic `IRBA`, and the version of the
    protocol, which stays 2;
  - sent to 255.255.255.255 and to the broadcast address of each interface, looked for again each second;
  - a bridge that was found is connected to when it is heard, at most once a second, and never by itself;
  - 64 bridges remembered; the place of one that is silent for 10 seconds and not connected may be given to another;
  - the UDP port is taken: the bridge goes on without discovery; an announcement that can't be sent is never told;
  - the option `--no-discovery`, and the lines `discovery:`, `discovery failed:` and `found:`.

- [x] **D-38 — The optional secret key of a group.** Until now any machine that knew the name of the group could join it.
  Decision (2027-01-01): a key proves who may join. It is proven when two bridges connect, and never sent; it does not
  encrypt the values, which still cross the network in clear (encryption: possible later addition, not in 2.0). It is given
  through a file: `ib_bridge --group robot --key-file <path>`. The same key on both sides, or none on both: connected;
  another key, or a key on one side only: refused, with a line that says so. Spec 4 §3.
  Chosen while writing the code, and confirmed in D-44:
  - HMAC-SHA-256, written in the bridge, with no library added; a ninth message, PROOF; HELLO has a byte of flags and 32
    random bytes more; the protocol is now version 3: all the machines must have the new bridge, with a key or without;
  - the key is the first line of the file, 1 to 256 bytes, the spaces included; a file that others can read is told, and used;
  - the key file is refused with the exit code 1; the line `key: yes` or `key: no` is the third one, after `listening:`;
  - without a key the 32 bytes of HELLO are zeros; a HELLO with an unknown flag is refused;
  - the HELLO and the PROOF together have the 5 seconds of the greeting;
  - a bridge refused for its key is told once per id, the last 64 remembered; it is still tried each second, in silence;
  - with a key, a peer given by `--peer` that answers with the id of this bridge is tried again each second (without a key it
    never is): what is not proven stops nothing for good;
  - a limit at that time: the messages after the proof were not signed, so a machine without the key, between two bridges that
    have it, could pass the greeting of each to the other and then read and write topics. Closed by D-39, but for reading.

- [x] **D-39 — Signed messages, and a warning without a key.** The proof of D-38 is given once, at the connection; nothing said
  that the messages after it came from the bridge that gave it.
  Decision (2027-01-01): when a key is set, every message after the greeting is signed. A message that was changed, made by
  another machine, given again or left out closes the connection, and nothing of it is done. The values stay in clear: a
  machine on the way can still read them (encryption: not in 2.0). Without a key nothing is signed, and the bridge says at its
  start, by a warning, that any machine that can reach it and knows the name of the group can read and write the topics.
  Spec 4 §3.
  Chosen while writing the code, and confirmed in D-44:
  - HMAC-SHA-256, 32 bytes after each message and not counted in its length; the number of the message is signed and not sent;
  - one key per direction, made from the key of the group, the two challenges, the two ids and the name of the group;
  - the protocol is now version 4: all the machines must have the new bridge, with a key or without;
  - with a key, the age of a topic counts whole messages with a right signature only: otherwise a machine on the way could
    hold the values back and keep the age small. The age grows while a large message arrives;
  - a machine on the way can still delay everything by the same time: the age does not show it, the round trip does;
  - the warning is one line on the errors, once the bridge has started, so a bridge that can't start gives its error alone;
    there is no option to hide it;
  - the cost: each side computes the SHA-256 of all that is sent, about 150 MiB per second on a recent laptop (not measured on
    a small board, which is slower): 6 ms for an image of 640 x 480 in colour, on each side, during which the bridge does nothing else.

- [x] **D-40 — Where the group and the key of a device are written.** A device has one bridge and a bridge one group,
  so the group belongs to the device and not to each node.
  Decision (2027-01-02): one file per device, `~/.ironbark/bridge.json`, with `group` and, optional, `key_file`. A
  node that starts while this file is there and no bridge runs starts the bridge; without the file nothing is
  started and the topics stay on the device. `ib_bridge` by hand still works. The files of the nodes do not change.
  A `"group"` line in each node file was considered and dropped: the same line in every file, and two nodes of one
  device could name two groups. Spec 4 §2.
  When the bridge stops: D-41. What a wrong file gives, and how a node finds the program of the bridge: D-42.

- [x] **D-41 — When a bridge that a node started stops.** Three ways were weighed: with the last node, after a
  delay, never by itself.
  Decision (2027-01-02): after a delay. The bridge ends when no node has been left on the device for 10 seconds: a
  node that is restarted at once (a crash, a change of its code) finds the bridge and its connections, and a device
  where everything was stopped is clean 10 seconds later. Spec 4 §2.
  Corrected while writing the code: the bridge knows the nodes by a file that each of them locks, and not by the request
  list, where a node that only hosts writes nothing (D-43).
  A bridge started by hand does not stop by itself: it runs until it is stopped (D-44).

- [x] **D-42 — How a node finds the program of the bridge, and what happens when it can't be started.**
  Decision (2027-01-02): as SharedMemory finds `sm_cleanup`. The variable `IB_BRIDGE_PATH` gives the path of the program;
  set and empty, no bridge is ever started; not set, `ib_bridge` is looked for through `PATH`. The Python package has its own
  copy of `ib_bridge` beside `sm_cleanup` and points to it by itself, without changing a value of the user: `pip install` is
  enough. When the program can't be found or started, or when the file of the device is wrong, the node starts all the same,
  with the topics of the device, and says so once per process, by a warning that names the file or the places looked at,
  and the reason. A missing bridge never stops a program. Spec 4 §2, specs 5 to 7.

- [x] **D-43 — The automatic start: what was chosen while writing the code.** Confirmed in D-44. Spec 4 §2.
  - four more keys in `~/.ironbark/bridge.json`, all optional: `port`, `peers`, `discovery`, `stop_after`, since nobody types
    options any more; an unknown key is refused; a relative `key_file` is relative to the folder of the file;
  - the node starts `ib_bridge --auto --log`: `--auto` reads the file and stops after the last node, `--log` writes in a
    file. The two can be typed by hand; `--auto` refuses the other options;
  - a bridge knows that a node is left by a file that each node locks for its whole life: `/dev/shm/ironbark-nodes-<user>` on
    Linux, `/tmp/ironbark-nodes-<user>` on macOS, beside the lock files of SharedMemory. `IB_NODES_LOCK` gives another one, for
    the tests;
  - the log `~/.ironbark/bridge.log`, emptied at each start, whose first line is the process number of the bridge; the lock
    of this file keeps one of two bridges started at once;
  - a bridge started by hand does not stop by itself;
  - a bridge that was killed is started again by the next node that is created, and not by those that are there;
  - the warning is a line of IRONBark on the errors, `ironbark: warning: ...`: neither the handler of SharedMemory nor
    `silence_warnings` reaches it; `IB_BRIDGE_PATH` empty stops it, with the bridge;
  - the node also checks that the key file can be read, for its warning; what it can't see is in the log only;
  - the `ib_bridge` of the Python package says the version of the package (`2.0.0rc1`), the one of CMake `2.0.0`.

- [x] **D-44 — Confirmation of what was chosen while writing the code, in D-30 to D-43.** The choices are of two kinds. Those inside the bridge
  (the bytes of the messages, HMAC-SHA-256, which of two connections stays, the limits) stay as they are: they can change
  later without any change to a program or a file, since all the devices of a group have the same version. Those that the
  user types, reads or relies on are gone through in five groups.
  - Group 1, the file of the device: confirmed (2027-01-02). The four optional keys `peers`, `port`, `discovery`,
    `stop_after`; an unknown key is refused; a relative `key_file` is relative to the folder of the file; a bridge started by
    hand with `--group` does not read the file and never stops by itself.
  - Group 2, the ports and the periods: confirmed (2027-01-02). TCP 47800, that `port` changes; UDP 47800, fixed; topics and
    copies read every 10 ms, the request list every 100 ms, a ping every 100 ms, an announcement every second, a device that
    is cut lost after 5 seconds. Reason: the age and the delay are there mostly for the program to deal with values
    that come late, such as those that the 10 ms leave out.
  - Group 3, what the programs print: confirmed (2027-01-02). The lines of the bridge at its start (`group:`, `listening:`,
    `key:`, `discovery:`) and those of what happens (found, connected, round trip, wanted, copy, export, conflict, peer
    refused, no node left); in the terminal for a bridge started by hand, in `~/.ironbark/bridge.log` for one that a node
    started. The warning of a node whose bridge can't start is not silenced by `silence_warnings`: it says that the topics
    do not reach the other devices. `IB_BRIDGE_PATH` empty removes it, with the bridge.
  - Group 4, the age and the delay: confirmed with a change (2027-01-02). The delay left out the 10 ms a value may wait
    before the bridge reads it, and a guest had no delay at all, so a program could take for fresh a value that was not.
    Now the delay is these 10 ms and half the round trip, and a guest of a remote topic has it too: the value it has just
    read left the host at most the age and the delay ago. Reason: the program should be able to adjust the speed
    of the host with it. The rest stays: the last measure and not an average; an age of 0 does not say that the host is
    there, `available` does; both are told and never acted on.
  - Group 5, the three error codes of D-30: confirmed (2027-01-02). `IB_ERR_INVALID_NAME` (`IBInvalidNameError`): a wrong
    name given by a call, while a wrong name in a file stays `IB_ERR_INVALID_FILE`; `IB_ERR_NO_MEMORY` (`MemoryError` of
    Python); `IB_ERR_INVALID_ARGUMENT`, for C only: the Python package always gives its arguments.
  All five groups are confirmed: D-34 and D-43 are closed with this one.

- [x] **D-45 — The warning without a key, when a node starts the bridge.** D-39 gives a warning when no key is set. A bridge that a node starts writes it in its log only: in normal use nobody saw it.
  Decision (2027-01-02): the node that starts the bridge says it too, on its own errors, once per program. Every node saying
  it was dropped (as many warnings as nodes at each start), and so was leaving it in the log. A node that finds the bridge
  there says nothing. Spec 4 §3.
  With it: the bridge tells a key file that other users can read after its first lines, and no longer before, so that a
  log always begins with the process number of the bridge.

- [x] **D-46 — What `cmake --install` installs.** Decision (2027-01-02), on SharedMemory's
  model: the library, its headers, a CMake package (`find_package(IRONBark)`, `IRONBark::ironbark`), and `ib_bridge` in
  `bin`, where a node finds it through PATH (D-42).
  **A SharedMemory that was pulled (D-27) is installed with IRONBark**,
  with `sm_cleanup`. Without it, an installed IRONBark can't be used: its header includes SharedMemory's. The other way,
  to refuse to install until SharedMemory has been installed by hand, is two installs in place of one.
  With it: another SharedMemory that is already in the folder is never replaced (the install stops); Unity is no
  longer installed with the tests; a build folder that is configured a second time no longer takes the SharedMemory it
  pulled for an installed one. ARCHITECTURE §6, TEST_PLAN §19.
