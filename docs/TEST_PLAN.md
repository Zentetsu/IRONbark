# IRONBark 2 — Test Plan

Every test has an ID, a module and the spec it checks. One test program per module:
`project/tests/<module>/test_<module>.c`. A test never starts the real cleanup utility of SharedMemory
(`SM_CLEANUP_PATH` is empty), nor a bridge with the settings of the user: `IB_BRIDGE_PATH` is empty in every test program, C and
Python, from its first line. Only `auto` (§17) sets it, inside a test, once `HOME` is a folder of this test.

## 1. error

Spec 5. `project/tests/error/test_error.c`.

| ID | Checks | State |
|---|---|---|
| ERR-01 | every code has the value of spec 5 | written |
| ERR-02 | no two codes have the same value | written |
| ERR-03 | `ib_last_sm_error` gives `SM_ERR_OK` at first, then the last code kept | written |
| ERR-04 | the code is kept per thread: another thread neither sees it nor changes it | written |
| ERR-05 | every code of SharedMemory gives the code of spec 5 §4 | written |
| ERR-06 | the code of SharedMemory is kept when the result is `IB_ERR_SHAREDMEMORY`, and only then | written |
| ERR-07 | a code that SharedMemory does not have yet is `IB_ERR_SHAREDMEMORY` too, and is kept | written |
| ERR-08 | `ib_last_error_message` is empty at first, gives the last message kept, and is empty once cleared | written |
| ERR-09 | a message longer than the limit is cut, and still ends | written |

## 2. file

Spec 2. `project/tests/file/test_file.c`. Every file is written by the test into a folder of its own.

| ID | Checks | State |
|---|---|---|
| FIL-01 | the example of spec 2: the name, an inline topic completed with its name and version, a topic by path, a guest | written |
| FIL-02 | an inline definition that has its name and version keeps them | written |
| FIL-03 | a file with neither `host` nor `guest`, or with both empty, gives a node with no topic | written |
| FIL-04 | `info` is accepted | written |
| FIL-05 | a relative path is relative to the folder of the node file, not to the folder the program is in | written |
| FIL-06 | a node file given by a relative path gives absolute paths all the same | written |
| FIL-07 | an absolute path is used as it is | written |
| FIL-08 | a missing file is refused; the result is left untouched; the message names the file | written |
| FIL-09 | a file that is not one well-formed JSON object is refused | written |
| FIL-10 | a file larger than the limit is refused | written |
| FIL-11 | `version` is required and is 2; a file of IRONbark 1 is known by `sender` or `listener`, and the message says so | written |
| FIL-12 | `name` is required and follows the pattern of a name | written |
| FIL-13 | the pattern of a name, with its limits | written |
| FIL-14 | an unknown key is refused and named in the message; a key written twice; an `info` that is no text | written |
| FIL-15 | `host`: an object, each value a definition or a path, each key a valid name, once | written |
| FIL-16 | `guest`: a list of valid names, each once, none hosted by the node | written |
| FIL-17 | an inline definition named otherwise than its key is a name mismatch | written |
| FIL-18 | a definition by path: the file is there, is an object, has a name, and the name is the key | written |
| FIL-19 | `ib_file_check_definition`, used for a topic hosted by a call | written |
| FIL-20 | missing arguments are refused; ending nothing is accepted | written |

## 3. topic

Spec 3. `project/tests/topic/test_topic.c`. A host in another process is a child made by `fork`.

| ID | Checks | State |
|---|---|---|
| TOP-01 | a hosted topic is available, holds its defaults, and is read and written by its host | written |
| TOP-02 | a topic that a running host has can't be hosted again; the result is left untouched; the first host is not disturbed | written |
| TOP-03 | the same from another process | written |
| TOP-04 | a definition that SharedMemory refuses: `IB_ERR_SHAREDMEMORY`, its code kept, a message that says why | written |
| TOP-05 | a guest and its host read what the other wrote | written |
| TOP-06 | a guest that starts before its host: every call says absent, the value is left untouched, then a read finds the host | written |
| TOP-07 | a late host is found by `ib_topic_available`, and by a write | written |
| TOP-08 | a call on an absent host answers at once | written |
| TOP-09 | the host stops: absent; it starts again: found, with its defaults | written |
| TOP-10 | the host is replaced between two reads of a guest: the second read succeeds | written |
| TOP-11 | the host is killed: absent, 100 ms later at most; a new host takes the name, and the guest finds it | written |
| TOP-12 | the host comes back with other fields: the guest reads the new ones; an old one is an unknown field | written |
| TOP-13 | an unknown field and a field of another type, on a host and on a guest; the topic stays connected | written |
| TOP-14 | missing arguments | written |

## 4. node

Spec 6 §3 and §4. `project/tests/node/test_node.c`, through the public functions.

| ID | Checks | State |
|---|---|---|
| NOD-01 | a node created by its name has no topic; an invalid name is refused | written |
| NOD-02 | the topics of a node file: one inline, one by path, one guest whose host is not there; no temporary file is left | written |
| NOD-03 | two nodes from two files: the guest of one reads what the host of the other wrote, and writes to it | written |
| NOD-04 | a node file with no topic gives a node with no topic | written |
| NOD-05 | all or nothing: when one topic can't be hosted, the topics created before it are closed again | written |
| NOD-06 | what the `file` module refuses is refused by the load, with its code | written |
| NOD-07 | an inline definition that SharedMemory refuses: its code kept, a message, no temporary file left | written |
| NOD-08 | a topic hosted by a call, and a guest added by a call in another node | written |
| NOD-09 | a name is in a node once: a second addition is refused, hosted or guest; the first is not disturbed | written |
| NOD-10 | a host by call refused for a wrong name, a wrong file or a running host; the node stays as it was and the name stays free | written |
| NOD-11 | many topics: a topic given before others were added is still the same and still works | written |
| NOD-12 | closing a node stops the topics it hosts: a guest of another node sees the host absent, and the name is free | written |
| NOD-13 | closing nothing is accepted | written |
| NOD-14 | missing arguments | written |

## 5. api

Spec 6 §7, spec 3, spec 5, D-31. `project/tests/api/test_api.c`, through the public functions only. "Fails" marks a
test that shows a difference between the library and the specs or `ironbark.h`, still to be settled.

| ID | Checks | State |
|---|---|---|
| API-01 | uint, bool and float: the defaults, then host to guest and guest to host | written |
| API-02 | a string: the default, both directions, the empty text, the longest that fits | written |
| API-03 | a numpy array with a copy: zeros at first, both directions | written |
| API-04 | a list with declared elements: the default, both directions, empty and full | written |
| API-05 | a tuple with declared elements: the default, both directions; another length is refused | written |
| API-06 | `ib_update_list` changes the elements given and no other, from both sides; past the end it is refused | written |
| API-07 | a dict: the default, both directions; `ib_update_dict` keeps the other keys | written |
| API-08 | a list and a tuple without elements: both directions, byte for byte; the one is not taken for the other | written |
| API-09 | a field never written holds none, for every type but numpy; a write ends it | written |
| API-10 | an unknown field is `IB_ERR_UNKNOWN_FIELD` for every function, on a host and on a guest | written |
| API-11 | a failed read leaves a number and `is_none` untouched (D-31) | written |
| API-12 | a failed read of a buffer leaves the length, the count, the size used and `is_none` untouched (D-31); for a buffer too small, the length or the size used says how much is needed, and a read of that size succeeds | written |
| API-13 | a refused write gives the code of SharedMemory and writes nothing | written |
| API-14 | missing arguments: the topic, the field, the place of a result, for every function | written |
| API-15 | missing arguments: a description, a value, a buffer, a function (spec 5 §2) | written |
| API-16 | a borrow shows the array, and its release is good, on a host and on a guest | written |
| API-17 | a write during a borrow is told by the release: `SM_ERR_TORN_READ` behind `IB_ERR_SHAREDMEMORY` | written |
| API-18 | a refused borrow leaves its results untouched and holds nothing: the guest finds a new host | written |
| API-19 | while a view is borrowed the guest stays on the old shared memory, with a new host there; after the last release it finds the new one | written |
| API-20 | the release of a view whose host went away is `IB_OK` when no write overlapped it; the topic then sees its host absent | written |
| API-21 | `ib_process_numpy`: one call, a second one when a write overlapped the first, none when it is refused | written |
| API-22 | the host stops during `ib_process_numpy` and the function uses the topic: nothing freed is used | written |
| API-23 | every field written together by `ib_write_group` and `ib_write_all`, read together by the other side with `ib_read_group` | written |
| API-24 | a group write with a refused item, and a `ib_write_all` with a field missing: the codes, nothing written | written |
| API-25 | a group read with a refused slot: the codes; none in a slot | written |
| API-26 | the names, kinds, types and descriptions of the fields, on a host and on a guest | written |
| API-27 | a description that can't be given leaves its result untouched (spec 6 §1) | written |
| API-28 | a guest before its host: every read, a group included, is `IB_ERR_HOST_ABSENT` and touches nothing, buffers included (D-31) | written |
| API-29 | the same after the host stopped, for each single read as first call | written |
| API-30 | the same for a group read as first call after the host stopped | written |
| API-31 | every write on an absent host is `IB_ERR_HOST_ABSENT`, before the host and after it stopped; a new host has its defaults | written |
| API-32 | whatever the first call after the host came back, read or write, it finds the new host | written |
| API-33 | that first call gives the values of the new host (a string, a group, a borrow), and a write reaches it | written |
| API-34 | the names and descriptions of the fields are `IB_ERR_HOST_ABSENT` when the host is not there, never started or stopped (`ironbark.h`) | written |
| API-35 | the host comes back with other fields: a guest that asks for the fields first gets the new ones (spec 3 §2) | written |

## 6. Python

Spec 7, spec 3, spec 5. `bindings/python/tests/`, with pytest, on the installed package: PY-01 to PY-16 `test_node.py`,
PY-20 to PY-34 `test_topic.py`, PY-40 to PY-49 `test_numpy.py`, PY-50 to PY-59 `test_connection.py`, PY-60 to PY-65
`test_errors.py`, PY-70 to PY-75 `test_package.py`.

| ID | Checks | State |
|---|---|---|
| PY-01 | the topics of a node file: inline, by path, a guest whose host is not there; no temporary file is left | written |
| PY-02 | the path of a node file as text, bytes or `pathlib.Path` | written |
| PY-03 | a node by its name has no topic | written |
| PY-04 | both a file and a name, neither, or a value of another type: `TypeError` | written |
| PY-05 | a topic hosted from the path of its definition | written |
| PY-06 | a topic hosted from a `dict`: no temporary file is left, after a success and after a refusal; the `dict` is unchanged | written |
| PY-07 | a refused addition leaves the name free | written |
| PY-08 | a `dict` is a complete definition: a missing `name` or `version` is refused, as in a file | written |
| PY-09 | a guest before and after its host; both directions | written |
| PY-10 | each name gives its own topic, the same object each time, with many topics | written |
| PY-11 | the `with` block closes the node, also when it raises | written |
| PY-12 | after `close`: no crash, `available` is `False`, a topic is absent, a node refuses; closing twice | written |
| PY-13 | a forgotten node is closed; a topic that is kept keeps its node | written |
| PY-14 | a forked child that exits or forgets the node does not stop the topics of its parent | written |
| PY-15 | the end of a program closes its node; the objects can still be used in an exit handler | written |
| PY-16 | all or nothing: a node file with a topic already hosted leaves none hosted | written |
| PY-20 | each type of field: the default, then host to guest and guest to host, with its limits | written |
| PY-21 | the same through `read`, `write` and `write_all` | written |
| PY-22 | a field that holds none is `None`, for every type but numpy; `None` can't be written | written |
| PY-23 | `keys`, in the order of the definition, on both sides | written |
| PY-24 | `read`: every field, some, none; plain values; wrong names | written |
| PY-25 | `write`: together or not at all; the text names the field refused | written |
| PY-26 | `write_all`: a missing field is refused | written |
| PY-27 | `update`: a part of a list, of a tuple, of a dict; what it refuses | written |
| PY-28 | a key or an element assigned in a dict or a list is written to the topic; another change in place warns | written |
| PY-29 | `get` gives its default for an absent host only | written |
| PY-30 | a value a field can't hold: one error, which names the field; nothing is written | written |
| PY-31 | wrong names of fields: unknown, with a NUL character, not a text | written |
| PY-32 | values larger than the buffers; more than 64 levels | written |
| PY-33 | subclasses, ranges and named tuples | written |
| PY-34 | `read` gives fields of one moment while another node writes | written |
| PY-40 | numpy: every dtype, zeros at first, both directions, alone and in a group | written |
| PY-41 | an array read is a copy; an array in another order is written right | written |
| PY-42 | an array of another shape or dtype is refused | written |
| PY-43 | numpy numbers and arrays in the other types of fields | written |
| PY-44 | `borrow`: a read-only view, not a copy, on both sides, two at a time | written |
| PY-45 | a write during a borrow: `SM_ERR_TORN_READ`; the program's own error comes first | written |
| PY-46 | `borrow` and `process` on a field that is not numpy or does not exist | written |
| PY-47 | the node closed during a borrow or a `process`: the view stays good, the topics stop at the end | written |
| PY-48 | `process`: one, two or three calls as writes overlap them; the result of the last | written |
| PY-49 | an exception in the function of `process` is raised as it is, and the function is not called again | written |
| PY-50 | a guest before its host: every call is `IBHostAbsentError`, at once; then the host is found | written |
| PY-51 | a host that stops and starts again, whatever the first call after it | written |
| PY-52 | a host replaced between two reads: no error | written |
| PY-53 | a host back with another type for a field: nothing of the old description is used | written |
| PY-54 | the same for the shape and the dtype of an array, with `borrow` and `process` | written |
| PY-55 | a host replaced during a borrow: the view stays good, the new host is found after it | written |
| PY-56 | a host in another process: both directions; the topic can't be hosted twice | written |
| PY-57 | a host killed in another process is seen absent | written |
| PY-58 | a new host after a killed one is found | written |
| PY-59 | without a bridge, `age` and `delay` are `0.0`, for a hosted and a guest topic, with and without a host; the two names of the bridge are refused | written |
| PY-60 | each code of the C library has its exception, under `IBError`, but `MemoryError` | written |
| PY-61 | unknown topic, host absent, unknown field: the text names the topic and the field | written |
| PY-62 | topic exists, already hosted, name mismatch, invalid name | written |
| PY-63 | invalid file, for a node and for a topic: the text names the file and the reason | written |
| PY-64 | an error of SharedMemory: `sm_code`, and the name of the code and the reason in the text | written |
| PY-65 | an exception goes through `pickle` | written |
| PY-70 | the public names and the version; numpy is not imported by the package | written |
| PY-71 | `sm_cleanup` is installed and runs | written |
| PY-72 | `SM_CLEANUP_PATH` is set at import, unless it is set already, even to nothing | written |
| PY-73 | the warning of SharedMemory is left as it is (D-29) | written |
| PY-74 | the module has the 43 functions of `ironbark.h` | written |
| PY-75 | `ironbark.silence_warnings()` stops the warning of SharedMemory and no error; `silence_warnings(False)` lets it through again | written |
| PY-76 | `ib_bridge` is installed, runs, and says the version of the package | written |
| PY-77 | `IB_BRIDGE_PATH` is set at import, unless it is set already, even to nothing | written |

## 7. request

`project/tests/request/test_request.c`: the node's side and the bridge's side of the request list together, in one
process (spec 4 §5). The list has one name for the machine: the tests that host it never run at the same time.

| ID | Checks | State |
|---|---|---|
| REQ-01 | without a bridge, a guest topic works as before and no list is created | written |
| REQ-02 | a guest topic that is not on the machine is asked for when it is set up, by one line | written |
| REQ-03 | a topic on the machine is not asked for; it is, once a call finds its host absent, and not before | written |
| REQ-04 | the line is written once: later calls with the host absent write nothing | written |
| REQ-05 | the guest topics of a node file are asked for; the names come sorted, each once | written |
| REQ-06 | two nodes of one process have a line each: the topic is wanted until the last one closes | written |
| REQ-07 | nodes of two processes: the topic is wanted until the last one closes; a close makes the line none | written |
| REQ-08 | the line of a process that was killed asks for nothing | written |
| REQ-09 | after the bridge restarted, a node asks again at the first call that finds the host absent, not before | written |
| REQ-10 | the bridge stops: the nodes go on and close without an error; a new list does not want their old topics | written |
| REQ-11 | a pair that is not a line (16 wrong keys and values, a nested dict) asks for nothing and hides no good line | written |
| REQ-12 | 32 lines that ask for nothing: no cleaning; 33: the list is cleaned, the good line stays, the id changes; a close after it still withdraws the line | written |
| REQ-13 | a line lost by a cleaning is written again at the next call that finds the host absent | written |
| REQ-14 | no topic may have the name of the list: `IB_ERR_INVALID_NAME` by a call, `IB_ERR_INVALID_FILE` in a node file | written |
| REQ-15 | a second list is `IB_ERR_ALREADY_HOSTED` while the first is there, and accepted after | written |

## 8. bridge

`project/tests/bridge/test_bridge.c`: the `ib_bridge` program, started and stopped by the test.

| ID | Checks | State |
|---|---|---|
| BRG-01 | wrong arguments, ports and peers, a key file given twice or without a path: exit code 2 and the usage or the reason; `--help`, `--version`: 0; nothing is created | written |
| BRG-02 | the program hosts the list and prints a topic when it starts and when it stops being wanted | written |
| BRG-03 | SIGTERM and SIGINT stop it with 0, and the list is gone | written |
| BRG-04 | a second bridge ends with 1 and says why; the first goes on | written |
| BRG-05 | `--port 0`: the port is printed; a connection to it is greeted, then printed as connected, with its first round trip, and as disconnected when it closes | written |
| BRG-06 | `--no-discovery` is accepted, and no line tells of a discovery; `key: no` is the third line, and the warning the only one after it | written |
| BRG-07 | `--key-file`: the first line of the file, `\r\n` taken off; `key: yes`; a peer without a key is refused, one that proves it is connected; the key is in no line; a file that others can read is told, and used | written |
| BRG-08 | a key file that is missing, a folder, empty, with an empty first line, with 257 bytes: exit code 1, the file and the reason, nothing of what it holds; 256 bytes are accepted | written |
| BRG-09 | without a key, one line on the errors says the risk and names `--key-file`, once; nothing more on the output; with a key, nothing on the errors | written |

Every bridge of this program is started with `--no-discovery`: the program announces itself to the whole network, and has
no option to do otherwise. So its lines `discovery:`, `discovery failed:` and `found:` are not tested; their events are
(LNK-33, LNK-34, LNK-40).

## 9. copy

`project/tests/copy/test_copy.c`: a topic read by the bridge on the machine of its host (source) and copied on
another (copy). The two machines are one here and the test is the network; the copy takes another name, changed in
the definition by the test.

| ID | Checks | State |
|---|---|---|
| CPY-01 | the copy has the definition of the topic, to the letter but for the name; no temporary file is left | written |
| CPY-02 | a new copy holds none in every field (zeros in a numpy array) | written |
| CPY-03 | the values of every type arrive: the defaults of the host, then what it writes (13 fields) | written |
| CPY-04 | a field that holds none in the topic holds none in the copy, until the host writes it | written |
| CPY-05 | a text and a list that fill their field arrive whole; a shorter value leaves nothing of the longer one | written |
| CPY-06 | numpy arrays of float64, int16, complex64, complex128, U4 and S3 | written |
| CPY-07 | a topic with no host is no source; a host that stopped or came back with other fields is `IB_ERR_HOST_ABSENT`; opened again, the source gives the new definition | written |
| CPY-08 | a copy that stops is a host that is not there; a guest finds the copy made again; no copy of a topic hosted on the machine (`IB_ERR_ALREADY_HOSTED`) | written |
| CPY-09 | a wrong block is refused whole: cut at every byte, too long, another number of fields, a wrong state, a wrong size; the copy keeps its values | written |
| CPY-10 | a wrong definition makes no copy and leaves no temporary file | written |
| CPY-11 | what a guest writes on the copy goes back to the topic; the other fields keep their values | written |
| CPY-12 | with the request list: a guest asks, the bridge sees it and makes the copy, the guest reads it at its next call; it closes, the topic is no longer wanted | written |
| CPY-13 | the changes of a source: first every field that is not none, then only what changed (a size alone is a change), all again once forgotten; a whole reading does not count | written |
| CPY-14 | the changes of a copy: none when it is new (numpy zeros included) nor after values received; then what its guest wrote | written |
| CPY-15 | a write of one field on the copy takes no other field of the topic back to an older value; the topic confirms it once; the copy sends back nothing it receives | written |
| CPY-16 | a refused block, or one without a value, changes nothing of what is known; a byte that is no bool is refused | written |

## 10. wire

`project/tests/wire/test_wire.c`: the messages between two bridges, as bytes (spec 4 §3, §4 and §8). No socket.

| ID | Checks | State |
|---|---|---|
| WIR-01 | a HELLO, byte by byte and decoded, without a key and with one; the longest name of a group | written |
| WIR-02 | the five messages about a topic, byte by byte and decoded; the longest name; an empty body | written |
| WIR-03 | a message cut at any byte is not whole yet, never an error; two that follow each other are taken one at a time | written |
| WIR-04 | the 247 unknown types are refused at their first byte | written |
| WIR-05 | a length above the limit of its type is refused from the header alone, the limit is not; a message too long is not encoded | written |
| WIR-06 | wrong names: empty, cut, a wrong character, a zero inside, 26 characters, the names of the request list and of the status; bytes after the name | written |
| WIR-07 | wrong greetings: magic, version, no id, unknown flags, group, every wrong length | written |
| WIR-08 | 200000 random or damaged messages: no crash, no read past the end | written |
| WIR-09 | a PING and a PONG, byte by byte and decoded; cut at any byte; every wrong length | written |
| WIR-10 | an announcement, byte by byte and decoded; the longest name of a group | written |
| WIR-11 | wrong announcements: cut at any byte, a byte too many, magic, version, no id, no port, wrong names; no error message is set | written |
| WIR-12 | 100000 random or damaged announcements: no crash, no read past the end, and one that is accepted is encoded again to the same bytes | written |
| WIR-13 | a PROOF, byte by byte and decoded; cut at any byte; every wrong length | written |
| WIR-14 | the size of a message, known from its type and its length alone; a wrong type, a length above the limit | written |

## 11. link

`project/tests/link/test_link.c`: one bridge, run by the test one round at a time; the test is the other bridge, on
sockets of 127.0.0.1 (spec 4 §3 to §8). Two real bridges can't run on one machine: one request list, and a copy has the
name of its topic. The discovery is off but in LNK-33 to LNK-43 and LNK-53, where the bridge has any free UDP port and announces
itself to a socket of the test on 127.0.0.1: nothing is ever broadcast.

| ID | Checks | State |
|---|---|---|
| LNK-01 | the greeting, with a peer that connects and with one that is connected to; connected only once both greeted | written |
| LNK-02 | a wrong group, 10 wrong peers, a port that is taken: refused, and nothing is left behind | written |
| LNK-03 | wrong greetings close the connection and say why, once per reason; the bridge goes on | written |
| LNK-04 | two connections between the same bridges: the one of the smaller id stays, in the four cases; no new connection while linked, one after | written |
| LNK-05 | a second connection from the same side is closed; a bridge given its own address says so once | written |
| LNK-06 | a peer not there yet, then there, lost, and back: connected and asked again each time | written |
| LNK-07 | random bytes, a second greeting, an endless message: closed; another peer still gets its values | written |
| LNK-08 | a topic wanted is asked once to each peer, also to one that comes later | written |
| LNK-09 | the definition makes the copy, the values arrive, one field alone changes this field alone; nothing is sent back | written |
| LNK-10 | a write of a guest goes to the peer: this field only, once | written |
| LNK-11 | GONE: the host is not there; the next definition, with other fields, makes a copy without being asked again | written |
| LNK-12 | the peer is lost: its copies stop; it comes back: asked again | written |
| LNK-13 | no longer wanted: DROP to every peer asked, the copy stops; late messages are ignored; wanted again: asked again | written |
| LNK-14 | a definition, values or an end never asked for, another name inside, no JSON, a wrong block: closed | written |
| LNK-15 | a topic hosted on the machine: DROP, no copy; the late values of the peer do not go into it | written |
| LNK-16 | a definition that SharedMemory refuses: DROP, the connection stays | written |
| LNK-17 | a conflict: the copy stops, none is made, a new peer is not asked; over once no longer wanted | written |
| LNK-18 | a topic sent: its definition, every field that is not none, then only the changes; asked twice, answered once | written |
| LNK-19 | asked before its host is there; the host stops: GONE; back with other fields: a new definition | written |
| LNK-20 | values of a peer go into the topic, these fields only; what the topic then holds for them goes back to the peer, once, and reaches another peer | written |
| LNK-21 | values that the topic can't take: nothing is written, every value is sent again | written |
| LNK-22 | DROP: nothing more; wanted again: everything again; the peer is lost: the export stops | written |
| LNK-23 | a copy is never sent to another peer; the topic is, once a host of the machine has it | written |
| LNK-24 | messages that come byte by byte, or several at once | written |
| LNK-26 | the host and a guest of the peer write the same field at the same moment: the peer ends with the value of the topic | written |
| LNK-25 | a peer that does not read: little is kept for it, the others get their values, and it gets the latest when it reads | written |
| LNK-27 | a PING to a greeted peer at each period, each with a larger number; none before the greeting | written |
| LNK-28 | a PING is answered by a PONG with its number, whatever it is; before the greeting it is refused | written |
| LNK-29 | the first round trip is told once; an answer to no ping, or given twice, closes the connection | written |
| LNK-30 | `ib_topic_age` of a copy: small while the peer talks, grows while it is silent, small again after, 0 once the copy stops; the time in the status follows; the delay of the copy: 0 before an answer of the peer, then as for a host, 0 once the copy is closed | written |
| LNK-31 | `ib_topic_delay` of a hosted topic: 0 before an answer, then the 10 ms of a round and half a round trip made long by the peer; the slowest of two peers; never under the 10 ms; 0 once nobody has the topic | written |
| LNK-32 | a peer that reads nothing: one ping only is kept for it, and its own are answered once, for the last one | written |
| LNK-33 | the bridge announces its id, its TCP port and its group at each period; once a second by default; `discovery` is told after `listening` | written |
| LNK-34 | a bridge that is heard is told once, connected to at the port it announced, greeted and asked; not connected to again, before nor after the greeting | written |
| LNK-35 | another group, version or magic, cut, too long, empty, random bytes, the bridge's own announcement: no connection, no event; then a good one is heard | written |
| LNK-36 | heard while linked by a connection of its own: no second connection | written |
| LNK-37 | found, then lost: no connection until it is heard again; one that is heard all the time and refused: tried once a second, told once; nobody at its port: nothing told | written |
| LNK-38 | both connect to each other: the connection of the smaller id stays, in both orders of the ids, and nothing changes in 3 seconds of announcements; lost: connected again | written |
| LNK-39 | a peer given by hand that is heard too: one connection, before and after its greeting; still tried again by itself once lost | written |
| LNK-40 | the UDP port is taken: told once, and the bridge works with its peers | written |
| LNK-41 | no discovery: nothing is sent, nobody is heard, no event | written |
| LNK-42 | a wrong address to announce to is refused and nothing is left behind; the broadcast addresses of the machine are found (nothing is sent to them) | written |
| LNK-43 | more bridges than can be remembered: the last ones are ignored, and heard once the others are silent | written |
| LNK-44 | the same key, another key, a key on one side only (each side), no key: connected and a topic copied, or refused with the reason and nothing else sent; with the bridge that connects and with the one connected to | written |
| LNK-45 | the proof of the bridge is the one of the spec; no WANT and no PING before the one of the peer; another challenge at each connection | written |
| LNK-46 | a wrong proof, by one bit, by another key, zeros: closed, what follows it is not looked at, told once; then the right one is accepted | written |
| LNK-47 | each other message in place of the proof, or of the HELLO, closes at its first byte; a proof before the HELLO: closed; a proof in two parts is accepted | written |
| LNK-48 | a proof that is not asked for: without a key, before and after the greeting; with one, given twice: closed | written |
| LNK-49 | a right proof of an earlier connection, with the same HELLO: refused | written |
| LNK-50 | a bridge made to answer its own challenge, on another connection and on the same: refused; its own HELLO sent back: refused | written |
| LNK-51 | a HELLO with the id of a connected peer disturbs neither its connection nor its copy, whichever id is the smaller and whichever comes first; with the right proof the rule of LNK-04 holds | written |
| LNK-52 | a peer given by hand with another key: tried each second, told once; an id that is not proven does not stop it; connected once it has the key | written |
| LNK-53 | bridges with another key that are heard and that connect, in turn, for 2 seconds: each told once; a peer that gives no proof is closed after 5 seconds | written |
| LNK-54 | keys of 1 and 256 bytes accepted; 257 bytes, a size without a key, a key without a size: refused, and nothing is left behind | written |
| LNK-55 | with a key, the side of a guest from WANT to DROP: each message of the two sides signed, those of the bridge checked with their number | written |
| LNK-56 | the same for the side of a host, from DEFINITION to GONE | written |
| LNK-57 | a bit of the signature or a value changed, no signature, a message given again, left out, swapped, sent back to its author under its own number: closed, told once, the topic or the copy keeps its values | written |
| LNK-58 | old values given again: refused, the topic keeps the new ones | written |
| LNK-59 | a relay: the greeting is right, then a message signed with another key is refused | written |
| LNK-60 | without a key: no signature; 32 bytes more after a message close the connection | written |
| LNK-61 | with a key, a message that is not whole does not keep the age of a copy small; once whole and right, it counts | written |
| LNK-62 | a connection that the system gives up (a reset, a machine that is cut) is told as lost, not as closed by the peer | written |

**LNK-59 is all that a relay is reduced to.** A second real bridge can't run here, so the relay is not built: the test
does the greeting with the key, as the honest peer does it through a relay, then signs with another key, as a relay has to,
for it can pass the greeting but does not learn the key from it. What a relay may do with the messages of the honest peer
is LNK-57 and LNK-58.

## 12. status

`project/tests/status/test_status.c`: the bridge's side and the node's side of the status together, in one process (spec 4
§9). The numbers are given by the test. The status has one name for the machine, as the request list.

| ID | Checks | State |
|---|---|---|
| STA-01 | without a bridge both numbers are 0: a hosted topic, a guest topic without its host and with it | written |
| STA-02 | a missing argument is refused, the place of the answer is untouched | written |
| STA-03 | the numbers published are the ones read, each by its topic; not given again: 0; a time to come: 0; a hosted topic has no age | written |
| STA-04 | of several delays of a topic, the longest, in any order | written |
| STA-05 | the bridge stops and another starts, three times: the topics follow; `ib_last_error_message` is left alone | written |
| STA-06 | one topic too many, with the longest names: the last by name has no number, the bridge goes on; one fewer: all are there | written |
| STA-07 | a status without its fields, or with numbers of another type: 0, no error | written |
| STA-08 | no topic may have the name of the status: `IB_ERR_INVALID_NAME` by a call, `IB_ERR_INVALID_FILE` in a node file | written |
| STA-09 | a node in another process reads the same numbers, and can't write them | written |

## 13. digest

`project/tests/digest/test_digest.c`: SHA-256, HMAC-SHA-256, the proof of the key and the signatures (spec 4 §3). The expected values are
the published ones.

| ID | Checks | State |
|---|---|---|
| DIG-01 | the examples of FIPS 180-4: "abc", the empty message, 448 bits, a million 'a' | written |
| DIG-02 | bytes given in two parts, cut anywhere, for each size up to 130: the same as at once | written |
| DIG-03 | RFC 4231, cases 1 to 4, 6 and 7 | written |
| DIG-04 | two digests that differ by one bit, each of the 256, are not the same | written |
| DIG-05 | a digest that is ended and a secret that is wiped hold zeros only | written |
| DIG-06 | the proof is the HMAC of the bytes of spec 4 §3, built by hand; it changes with each of its parts | written |
| DIG-07 | RFC 4231 in parts: cases 2 and 7 in three parts cut anywhere, case 3 byte by byte; nothing of the key is left at the end | written |
| DIG-08 | the keys of the two directions are made of the bytes of spec 4 §3, built by hand; the same on the two sides, different from each other, changed by each part | written |
| DIG-09 | a signature is the HMAC of the number and of the message, given in one part or two; a second use of it is refused; a number of more than 32 bits | written |

## 14. connection

`project/tests/connection/test_connection.c`: one connection without the bridge, on a pair of local sockets (spec 4 §3 and
§8).

| ID | Checks | State |
|---|---|---|
| CON-01 | a signed message, byte by byte, each way, three in a row; without a key no signature | written |
| CON-02 | each bit of a small message changed, in its type, length, content and signature: never given, and refused; a length made larger is refused once the bytes that follow fill it | written |
| CON-03 | given again, left out, swapped, sent back, without a signature: closed with the reason, and what follows is not looked at | written |
| CON-04 | a signed message of 3 MiB through sockets that take it in parts; one too long is not counted | written |
| CON-05 | when the peer was last heard moves only with a right signature; with each byte without a key | written |
| CON-06 | a closed connection holds none of its secrets | written |

## 15. machine

`project/tests/machine/test_machine.c`: the file of the machine (spec 4 §2), written by the test into a folder of its own,
which is also its home folder.

| ID | Checks | State |
|---|---|---|
| MCH-01 | a group alone: everything else has the value of the spec | written |
| MCH-02 | every key, in any order; the limits of the numbers | written |
| MCH-03 | `key_file`: `~/` is the home folder, a relative path is relative to the folder of the file; `~/` without `HOME` is refused | written |
| MCH-04 | 27 wrong texts, a missing file and a folder in its place: refused, with the name of the file and the reason; an unknown key is named | written |
| MCH-05 | the path of the file; none without `HOME`, or with one that is empty or too long | written |
| MCH-06 | the address of a peer: with a port or not, the longest name; 11 wrong ones, which touch nothing | written |

## 16. presence

`project/tests/presence/test_presence.c`: the lock of the nodes (spec 4 §2), on a file of the test.

| ID | Checks | State |
|---|---|---|
| PRS-01 | two locks in one process: the place is empty once both have ended, in any order; a look keeps nothing | written |
| PRS-02 | a node holds its lock from its creation to its close, by its name or from a file; a node that is refused holds none | written |
| PRS-03 | a node of another process is seen, and no more once it is killed, even if a program that it started still runs | written |
| PRS-04 | a file that can't be made, or a link in its place: refused with its name; the node is made, with no message left; the place is never said empty | written |
| PRS-05 | a node that comes while a bridge holds the exclusive lock gets its own a moment later | written |

## 17. auto

`project/tests/auto/test_auto.c`: the automatic start and stop (spec 4 §2), with the real program. `HOME`, the lock of the
nodes and the log are in a folder of the test; each file of the machine has `"port": 0` and `"discovery": false`. The test stops
each bridge that it caused, also when an assertion fails.

| ID | Checks | State |
|---|---|---|
| AUT-01 | a file and no bridge: a node starts one, its lines are in the log; a second node starts none | written |
| AUT-02 | no file, `IB_BRIDGE_PATH` empty, or no `HOME`: no bridge, no log, no warning | written |
| AUT-03 | a program that is not there, can't be executed, or is not in `PATH`: two nodes work, one warning for both, with the place and the reason | written |
| AUT-04 | without `IB_BRIDGE_PATH` the program is found through `PATH` | written |
| AUT-05 | a wrong file (no JSON, no group, an unknown key), a key file that is missing: the nodes work, one warning with the file and the reason, no bridge | written |
| AUT-06 | a node from a file starts the bridge too; a node that is refused starts none | written |
| AUT-07 | the bridge has no open file of the node, is not its child, is in another session, can be stopped by a signal that the node blocks; it survives the node and a SIGINT to the group of the node | written |
| AUT-08 | two nodes that start two bridges at once: one is left, its log is whole, the other has ended | written |
| AUT-09 | after a bridge that was killed, the next node starts another one | written |
| AUT-10 | a guest whose first look came before the bridge had its list: one look later the topic is asked to the peer of `"peers"`, and its value arrives. The bridge is held until that first look is made | written |
| AUT-11 | it stops `stop_after` after the last node, not before; not while a node that only hosts is left | written |
| AUT-12 | a node that was killed has ended | written |
| AUT-13 | a node that comes as the bridge stops, 20 times: there is a bridge a moment later | written |
| AUT-14 | a bridge started by hand does not stop by itself, whatever the file says; a node starts no other | written |
| AUT-15 | `--auto` with no file, an unknown key, a key file that is missing or empty: exit code 1, the file and the reason; `--auto` with an option, `--log` without `--auto`: 2; with a good key, `key: yes`, and the key is not in the log | written |
| AUT-16 | a log that can't be written: the bridge runs, and stops; a lock that can't be had: the node works, and one warning says it | written |
| AUT-17 | the node that starts a bridge without a key says so on its errors, once; a program that starts none says nothing, nor does one whose group has a key | written |

Not tested: a file of the machine with the discovery on or with the default port, which would reach the network of the
machine.

## 18. wiki

`bindings/python/tests/test_wiki.py`: the pages of `docs/wiki/` and `README.md`. What they show is run, so that they stay true.
A page says what to do with a block of code by an HTML comment on the line before it, which GitHub does not show:

| Comment | The block |
|---|---|
| `<!-- test: run tutorial/monitor -->` | Python: runs in the session `monitor` of the scenario `tutorial`. Each session is a process; the blocks of a scenario are run in the order of the page. With the prompts `In [1]:`, what it shows is compared |
| `<!-- test: prints tutorial/monitor -->` | what the last block of this session printed |
| `<!-- test: file tutorial/monitor.json -->` | JSON: written in the folder of the scenario |
| `<!-- test: definition -->`, `<!-- test: fields -->` | JSON: a topic is hosted with it |
| `<!-- test: bridge.json -->` | JSON: a file of the machine, accepted by a node. No bridge is started |
| `<!-- test: signature Node.host -->` | Python: the arguments of a method |
| `<!-- test: program monitor -->`, `<!-- test: fragment -->` | C: compiled, and run if it is a program |
| `<!-- not tested: why -->` | nothing is done |

`input()` and the fourth `time.sleep()` of a block wait until its session is used again or the scenario ends, so that a program
with `while True` can be shown as it is. The names of the topics are replaced by names of the test. The top of the file says the
rest.

| ID | Checks | State |
|---|---|---|
| DOC-01 | each `python`, `json` and `c` block has a comment that says how it is tested, or why it is not | written |
| DOC-02 | the examples run, a host and its guest in two processes, and show what the page says | written |
| DOC-03 | each complete definition is accepted | written |
| DOC-04 | each field shown alone is accepted | written |
| DOC-05 | each `bridge.json` is accepted by a node. Skipped while a bridge runs on the machine | written |
| DOC-06 | the signatures are those of the package | written |
| DOC-07 | each public method, exception, C function, error code, key of `bridge.json` and option of `ib_bridge` is in its page | written |
| DOC-08 | each link leads to a page, a file and a title that exist; the side bar has every page | written |
| DOC-09 | the C programs compile without a warning, run, and print what the page says | written |
| DOC-10 | the C fragments compile without a warning | written |
| DOC-11 | the CMake project of `C-API.md` is, to the letter, the one that INS-02 builds | written |

Not tested: what needs two machines or a real bridge (the lines of the log in `Several-machines.md`), the commands of a terminal,
the blocks of version 1.

## 19. install

`project/tests/install/test_install.cmake`, run by CTest as `test_install`: `cmake --install` in a folder of the build,
then `project/tests/install/consumer`, a project of its own, built from what was installed. That project is built as
IRONBark was (a library with the sanitizers needs a program with them).

| ID | What is checked | State |
|---|---|---|
| INS-01 | installed: the library, its two headers, `ib_bridge`, the four files of the CMake package; nothing else of IRONBark, nothing of Unity | written |
| INS-02 | a project with `find_package(IRONBark 2 CONFIG REQUIRED)` and `IRONBark::ironbark` finds IRONBark in the installed files, is built, and its program hosts a topic and reads it as a guest | written |
| INS-03 | the installed `ib_bridge` starts: it finds SharedMemory from where it is | written |
| INS-04 | a SharedMemory that was pulled is installed too, with `sm_cleanup`, and the project finds it beside IRONBark; a second install in the same folder works; a SharedMemory that was not pulled is not installed | written |
| INS-05 | the version a project asks for: 2, 2.0 and 2.0.0 are found; 1, 3 and 2.1 are not | written |
| INS-06 | a folder that holds another SharedMemory: nothing is installed there, the message says so, and that one is as it was | written |

Not tested: macOS until it is run there; a prefix of the system (`/usr/local`), which needs `sudo`.

## 20. To write

Two real bridges on two machines, found by real broadcasts. A machine cut from the
network (the 5 seconds of spec 4 §7).
