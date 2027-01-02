# Spec 4 — Remote Protocol

How topics are shared between machines. Decision D-08 of `docs/DECISIONS.md`.

## 1. The bridge

The **bridge** is a separate program of IRONBark. One runs on every device that takes part in a network. It does
all the network work; a node has no network code and no thread for it, and a network fault stays in the bridge.

```
Dedicated computer                     Robot's board
simulator -> sim_positions -> bridge == network == bridge -> sim_positions (copy) -> motion
```

| Machine | What the bridge does |
|---|---|
| of the host | it is a normal guest of the topic, and sends its values |
| of a guest | it re-creates the topic as a local shared memory, the **copy**, and keeps it up to date |

**A node never knows whether a topic is remote.** It uses the copy as it uses any topic: same code, same JSON.
A read has the speed of a local read; only the age of the value depends on the network.

## 2. Starting

The bridge starts by itself with the first node of a device, and **only when a group name is set on that device**.
Without a group name IRONBark stays local and nothing goes on the network.

### The file of the machine

A device has one bridge, and a bridge has one group: the group is a setting of the device, not of a node. It is written
in one file, `~/.ironbark/bridge.json` (D-40):

```json
{
    "group": "robot",
    "key_file": "~/.ironbark/robot.key"
}
```

| Key | Required | Meaning |
|---|---|---|
| `group` | yes | the name of the group (§3) |
| `key_file` | no | the path of the file that holds the secret key (§3); without it the group has no key. `~/` at its start is the home folder; a relative path is relative to the folder of `bridge.json` |
| `port` | no | the TCP port the bridge listens on, as `--port` (§5): 47800 without it, any free one with 0 |
| `peers` | no | a list of other bridges to connect to, each `"<host>"` or `"<host>:<port>"`, as `--peer` (§5): for a network that the announcements do not cross (§4) |
| `discovery` | no | `false`: neither announce this bridge nor listen to the announcements, as `--no-discovery` (§5). `true` without it |
| `stop_after` | no | how many seconds the bridge goes on once no node is left, 0 to 1000000, a part of a second allowed: 10 without it |

**An unknown key is refused**, and so is a key written twice: `"keyfile"` let through would be a bridge without a key.

The home folder is the one of the variable `HOME`. Without it there is no file, and no bridge is started.

| Case | Result |
|---|---|
| the file is there, a node starts, no bridge runs | the node starts the bridge with this group and this key |
| the file is there, a bridge runs already | nothing: the node uses it |
| no file | no bridge is started: the topics stay on the device |
| `ib_bridge` started by hand, with its options (§5) | as before: the file is not needed, and not read |
| the file is wrong, its key file can't be read, or the program can't be started | the node works with the topics of the device, and says why once (below) |

The files of the nodes do not change, and a node does not know whether its device is in a group: moved to another
device, it needs no change.

### When it stops

A bridge that a node started ends when no node has been left on the device for 10 seconds (D-41). A node that is
restarted at once finds the bridge and its connections to the other devices; a device where every node was stopped
runs nothing 10 seconds later. The 10 seconds are `stop_after`, and count from the start of the bridge too. It stops as
with SIGTERM, and its last line is `no node left: the bridge stops`.

A bridge started by hand, with its options, never stops by itself (D-44).

**How the bridge knows that a node is left.** Each node holds a shared lock (`flock`) on one file, from the end of its
creation to its close, whether the device is in a group or not. The bridge asks for the exclusive lock every 100 ms, and
gets it only when no node is there; it gives it back at once. The system releases the lock of a process that ends,
killed or not. The request list (§5) can't tell it: a node that only hosts writes nothing there.

| System | The file |
|---|---|
| Linux | `/dev/shm/ironbark-nodes-<user number>` |
| macOS | `/tmp/ironbark-nodes-<user number>` |

It is where SharedMemory has its own lock files: a place that is there whenever a topic can be, that is never on a
network disk, and that needs no folder in the home of a user who has no bridge. The file is empty, for its owner only, and
is never removed. `IB_NODES_LOCK` gives another file: it is for the tests.

| Case | Result |
|---|---|
| two nodes in one process | one lock each: the bridge stops after the last one |
| a node is restarted | the bridge sees at most a gap, shorter than `stop_after` |
| a node that comes while the bridge stops | the bridge ends its request list, then looks for a node once more: if there is one, it starts again. A node has its lock before it looks for a bridge, so it is seen, or it starts a bridge itself |
| a process made by `fork` from one that has a node | the lock is held until both have ended, or closed the node |
| a program started by a node (`exec`) | does not have the lock |
| a node can't open or lock the file | it works, and says so once if the device has a file `bridge.json`. The bridge does not see it: when no other node is there, the bridge stops while this one runs |
| the bridge can't open the file | it can't tell, so it does not stop by itself |
| macOS: a node that ran for days without a bridge | the system may have removed the file from `/tmp`: the bridge started after that sees the newer nodes only. While a bridge runs, it keeps the file |

### How a node starts it

At the end of the creation of a node, from a file or by its name; a node that is refused starts nothing. In this order:

1. it takes its lock;
2. `IB_BRIDGE_PATH` is set and empty, or there is no file `bridge.json`: nothing more;
3. a bridge runs, which is that the request list (§5) has a host: nothing more;
4. it checks the file, and that the key file can be read;
5. it starts `ib_bridge --auto --log`. No setting is on the command line, where every user of the device could read it: the
   program reads the file itself.

The node waits for the start of the program, a few milliseconds, and for nothing else. It asks for its topics as always
(§5): a look that came before the bridge had its list is made again at the next read, write or `available`.

The bridge is apart from the node: it is in a session of its own, so Ctrl-C in the terminal of the node does not reach it; it
is a child of nobody, so it survives the node and leaves no zombie; it has no open file of the node, and no signal that the
node blocks is blocked for it. When a bridge ends in another way (killed, a failure), the next node that is created starts
another one; the nodes that are there do not.

**The program** is looked for as SharedMemory looks for `sm_cleanup` (D-42):

| `IB_BRIDGE_PATH` | The program |
|---|---|
| a path | this one |
| set, and empty | none: a node never starts a bridge |
| not set | `ib_bridge`, in the folders of `PATH` |

The Python package has its own `ib_bridge`, and sets `IB_BRIDGE_PATH` to it at its import, unless it is set already (spec 7).

**Two bridges started at once** by two nodes: the one that gets the lock of the log file goes on, the other ends and writes
nothing. Where there is no log, the request list decides (§5).

**The log.** `--log` writes what the bridge prints (§5), its output and its errors, in `~/.ironbark/bridge.log`, emptied at
each start. Its first line is `process: <number>`: the process to stop by hand. When the file can't be written, the bridge
runs without.

### When it can't start

Never an error for the program: the node is created, its topics on the device work, and **one warning per process** is
written on its errors. It names the file, or the places looked at, and the reason:

```
ironbark: warning: no bridge is started, the topics stay on this machine: The file '/home/me/.ironbark/bridge.json': unknown key "keyfile"
```

The bridge itself refuses a wrong file, or a key file that can't be used, with the exit code 1: it never runs without the key
that the file asks for. What a node can't see (a key file whose first line is empty, a port that is taken) is in the log
only. `ib_bridge --auto`, typed by hand, shows it in the terminal.

## 3. Group and key

A bridge talks only to the bridges of its group.

| Setting | Required | Effect |
|---|---|---|
| group name | yes, to use the network | bridges of another group are ignored: two robots on one network do not mix |
| secret key | no | when set, a bridge must prove that it has the same key before anything is exchanged with it, and every message after that is signed |

⚠ **Without a key, any machine that can reach the bridge and knows the name of the group can read and write its topics**, and
the name is no secret (§4). On a robot, to write a topic may be to move it. Without a key a bridge says so when it starts, by
one line on its errors (§5). A bridge that a node started writes in its log, where nobody looks: the node that starts it says
the same on its own errors, once per program (D-45). A node that finds the bridge there says nothing.

### The key

Decision D-38. The key says who may join the group, and signs what its bridges send each other. It is proven when two bridges connect, and **never sent**.

| Bridge A | Bridge B | Result |
|---|---|---|
| a key | the same key | connected |
| a key | another key | refused; each of the two says so |
| a key | no key | refused; each of the two says so |
| no key | no key | connected |

**The key file.** Each device has the key in a file, given to the bridge by `key_file` (§2) or `--key-file` (§5). The key is the first line of
the file without its end (`\n`, or `\r\n`): 1 to 256 bytes, any, spaces included. What follows the first line is ignored. A
file that is missing, can't be read, or whose first line is empty or too long stops the program. When others than the owner
have a right on the file, the bridge says so and goes on.

The bridge never writes the key anywhere, and gives it in no line and no error. A long random key is to be chosen, and not
a word: who hears a greeting, or connects to a bridge, can try keys on its own machine as fast as it wants.

```
head -c 32 /dev/urandom | base64 > robot.key     # once, then copied to each device by a safe way
chmod 600 robot.key
```

### The proof

Each HELLO (§8) has a **challenge**: 32 bytes, drawn at random by the system for each connection. When both bridges have a
key, each answers the HELLO of the other with a PROOF: 32 bytes, HMAC-SHA-256 (RFC 2104, FIPS 180-4) with the key, of these
bytes one after the other:

| Bytes | Hold |
|---|---|
| 21 | the text `IRONBark bridge proof` |
| 32 | the challenge that this bridge received |
| 32 | the challenge that this bridge sent |
| 8 | the id of this bridge, little-endian |
| 8 | the id of the other bridge, little-endian |
| 1 | the length of the name of the group |
| length | the name of the group |

"This bridge" is the one that gives the proof. The other one computes the same, and compares in a time that does not depend
on where they differ.

- A proof heard on an earlier connection is wrong on another: the challenge of the one that checks is new.
- A bridge can't be made to give the proof that it waits for: all it computes has its own id first, and what it waits for
  has the id of the other first. A HELLO with its own id is refused.

**Before the proof is checked** the bridge sends nothing but its HELLO and its PROOF, and accepts nothing but those of the
other: any other message closes the connection at its first byte. What the HELLO says is not believed either: a
connection that has still to prove the key does not count in the rule of the two connections (§8), so who gives the id of
a peer that is connected does not disturb it.

### The signature of each message

Decision D-39. When both bridges have a key, **every message after the PROOF is signed**: WANT, DEFINITION, VALUES, GONE,
DROP, PING, PONG, and any other. HELLO and PROOF are not: the proof covers what the two HELLOs say. Without a key nothing is
signed, and the bytes after the greeting are the ones of §8 alone.

The signature comes **after** the message, and its 32 bytes are not in the length:

| Bytes | Hold |
|---|---|
| 1 | the type of the message (§8) |
| 4 | the length of the content; its limit is the same with a key and without |
| length | the content |
| 32 | the signature |

It is HMAC-SHA-256, with the key of the direction, of:

| Bytes | Hold |
|---|---|
| 8 | the number of the message in its direction, little-endian: 0 for the first one after the PROOF, then one more each time |
| 5 + length | the type, the length and the content, as they are sent |

The number is not sent: each side counts, in each direction.

**The key of a direction** is made by the two bridges from the key and the greeting, and is never sent. First a secret that
is for this connection only: HMAC-SHA-256, with the key of the group, of:

| Bytes | Hold |
|---|---|
| 22 | the text `IRONBark bridge secret` |
| 32 | the challenge sent by the bridge with the smaller id |
| 32 | the challenge sent by the other one |
| 8 | the smaller id, little-endian |
| 8 | the larger id, little-endian |
| 1 | the length of the name of the group |
| length | the name of the group |

Then, for each of the two directions, HMAC-SHA-256, with this secret, of:

| Bytes | Hold |
|---|---|
| 25 | the text `IRONBark bridge direction` |
| 8 | the id of the bridge that sends, little-endian |
| 8 | the id of the bridge that receives, little-endian |

The secret is forgotten once the two keys are made, and they are wiped when the connection closes.

**The one that receives** checks the signature before it uses the message, in a time that does not depend on where it is
wrong. Only the type and the length are looked at before, as they say where the signature is: an unknown type and a length
above the limit close the connection at once, as without a key. A wrong signature closes the connection, for the reason
`a message with a wrong signature`, and nothing of the message is done. A message without a signature is refused the same
way: what follows it is taken for its signature.

With a key, the age of a topic (§9) counts from the last message whose signature was right.

### What the key protects

A **relay** is a machine without the key, between two bridges that have it, that gives each the HELLO and the PROOF of the
other. Each takes it for the other.

| What a machine without the key may try | With a key |
|---|---|
| join the group | refused at the proof |
| change a message, or write one of its own, as a relay | wrong signature: closed |
| send again a message of this connection or of another | wrong signature: closed |
| leave a message out, or change the order | the next one has a wrong signature: closed |
| send a message back to the bridge that wrote it | wrong signature: closed |
| **read the topics** | **possible**: the values are in clear |
| delay all the messages, or cut the connection | possible, as for any machine on the way |

- **The values are not encrypted.** They cross the network in clear, with a key as without one: who can listen to the
  network can read the topics. Encryption: possible later addition, not in 2.0.
- **A delay is not refused.** When nothing comes, the age of a copy grows (§9). When every message comes late by the same
  time, the age stays small: the round trip and the delay (§9) show it, the age does not.
- **The key is the same for all.** A machine that has it may do all that a bridge may.
- It does not hide the name of the group, nor the bridge: the announcements (§4) are the same with a key and without, and
  do not say whether there is one.

## 4. Finding the other bridges

Each bridge announces itself on the local network, and the others hear it (D-37). Nothing is to be configured but the
name of the group. Addresses can be added by hand on a device (`peers`, §2, or `--peer`, §5), for a network where the announcements do
not pass; the two work together.

### The announcement

One UDP datagram, sent once a second, the first one when the bridge starts. Numbers are little-endian.

| Bytes | Hold |
|---|---|
| 4 | `IRBA` |
| 1 | the version of the protocol, the one of HELLO (§8): 4 |
| 8 | the id of the bridge, the one of its HELLO; never 0 |
| 2 | the TCP port it listens on; never 0 |
| 1 | the length of the name of the group, 1 to 25 |
| length | the name of the group |

Nothing follows: 17 to 41 bytes in all.

| What | Is |
|---|---|
| UDP port | 47800, the same number as the TCP port. Each bridge listens on it, and sends to it |
| sent to | 255.255.255.255, and the broadcast address of each IPv4 interface that is up and has one: a system sends the first through one interface only. The interfaces are looked for at each announcement |

An announcement that can't be sent (no network) is no error and is not told: the next one may pass.

### When one is heard

A datagram is ignored, without a word, when it is not exactly as above, or is of another version, of another group, or of
the bridge itself: anyone may send anything to this port. Otherwise the bridge connects over TCP to **the address the
datagram came from and the port it announces**, unless:

- it is linked to this bridge (the same id), or a connection made for this id is in progress;
- it is a peer given by hand (the same address and port, or a connection in progress with this id): that one is already
  connected to again and again;
- it tried this id less than a second ago.

The greeting (§8) then goes as for any peer. Two bridges hear each other and often both connect: rule 4 of the greeting
keeps one connection, the same for both, and neither connects again while it lasts.

A bridge that was found is **not** tried again by itself. When the connection fails or is lost, the next announcement
starts another one: a machine that has left is not searched for.

A bridge remembers 64 of those it heard. When there is no place for a new one, it takes the place of one that is not
connected and was silent for 10 periods; if there is none, the new one is ignored until there is.

### Limits

- **Broadcasts stay on the local network.** They do not cross a router, a VPN most of the time, nor some Wi-Fi access
  points that isolate their clients; a firewall may stop UDP port 47800. There, `--peer` is the way.
- **The name of the group is visible** to every machine of the local network: the user chose the name in clear over a
  fingerprint (D-37). It is no secret, and does not protect the topics; the key (§3) says who may join.
- **The UDP port is taken** by another program: the bridge goes on without discovery, and says so once.

## 5. Which topics are copied

**On demand only.**

1. A node lists a topic as a guest, as usual.
2. The topic is not on its machine: its bridge asks the other bridges of the group.
3. The bridge of the machine that hosts it starts sending: the definition first, then the values (§8); the bridge
   that asked creates the copy.
4. When no node of the machine uses the copy any more, the sending stops.

### The request list

The bridge hosts one small shared memory of its own, the **request list**. It is the only place where a node and
the bridge meet, and a node uses it as a guest, with ordinary writes (D-02): no network code, no thread.

| Moment | What the library writes in the list |
|---|---|
| a guest is set up (node file, or `guest` call) and its topic is not on the machine | the name of the topic, once |
| reads and writes, the topic being there or not | nothing |
| a read finds the host absent, and the list is a new one (the bridge restarted) | the name again |
| the node closes | removes the name |

The bridge reads its list in its loop and keeps asking the other bridges for each name, for as long as the name
is in the list. A node never asks twice and never waits.

When no bridge runs (no group name), the list does not exist, the library writes nothing, and IRONBark stays
local. A topic that is only not started yet on the same machine is asked to the other bridges too; none has it,
no copy is made, and the guest finds the local host when it starts (spec 3).

**The shared memory of the list** is named `ironbark_requests`. No topic may have this name
(`IB_ERR_INVALID_NAME`; `IB_ERR_INVALID_FILE` in a node file). The same holds for `ironbark_status` (§9).

| Field | Type | Holds |
|---|---|---|
| `id` | unsigned int, 64 bits | a number that changes each time lines may have been lost: the bridge started, or cleaned the list. 0 while the bridge is starting |
| `wanted` | dict, 65536 bytes | the lines |

**A line** is one pair of the dict. Each guest topic writes its own line and no other, with a dict update, so two
nodes never erase each other's lines.

| Part | Is |
|---|---|
| key | `<process number>.<serial>/<topic name>`, as `4211.1/camera` |
| value | true: wanted. None: no longer wanted (the node closed) |

The serial is a number that each guest topic takes in its process, so that two nodes of one process that want the
same topic have a line each.

**A topic is wanted** while at least one line says true and the process of that line is alive. The line of a node
that crashed asks for nothing: its process is gone. A pair that is not a line (another key, another value) asks
for nothing.

**Cleaning.** When more than 32 lines ask for nothing, or the list is half full, the bridge writes the list again
with the other lines only, and a new `id`, the two in one write.

**When a node writes its line.** Each time a look finds no host on the machine, the node reads `id`; it writes its
line if it has none under this `id`. So the line is written once, and again only after the bridge restarted or
cleaned the list. A line that arrived while the bridge was cleaning, and was lost, is written again the same way.

The bridge reads its list every 100 ms.

A second bridge on a machine ends at once with an error.

### The program

`ib_bridge --group <name> [--key-file <path>] [--port <n>] [--peer <host>[:<port>]]... [--no-discovery]`

`ib_bridge --auto [--log]`

| Option | Is |
|---|---|
| `--group` | the name of the group (§3) |
| `--key-file` | the file of the secret key of the group (§3); without it, no key. A file that can't be used ends the program with the exit code 1 |
| `--port` | the TCP port it listens on: 47800 without the option, any free one with 0 |
| `--peer` | another bridge to connect to, by its IPv4 address or the name of its machine, with port 47800 if none is given. Once per bridge. One of two bridges is enough to give the other |
| `--no-discovery` | neither announce this bridge nor listen to the announcements (§4): only `--peer` is used |
| `--auto` | take the settings from `~/.ironbark/bridge.json` (§2) in place of the options above, which are then refused, and stop after the last node. How a node starts it |
| `--log` | with `--auto` only: write in `~/.ironbark/bridge.log`, in place of the output and the errors |

Without a key it prints once, on its errors, when it has started:

```
ib_bridge: warning: no key: any machine that can reach this one and knows the name of the group can read and write the topics (--key-file gives the group a secret key)
```

With `--auto` the last words name `"key_file"` and the file of the machine. There is no option to hide it. On its output it prints one line per event: `group: robot` first (`process: <number>` before it with `--auto`), then `listening: 47800`, then `key: yes` or `key: no`, then `discovery: 47800`, the UDP port (or
`discovery failed: 47800 (<why>)`; nothing with `--no-discovery`); then `found: 192.168.1.12:47800`, once per id of a
bridge of the group that is heard; `peer connected:`,
`peer disconnected:`, `peer refused:`, `wanted: camera`, `no longer wanted: camera`, `copy started:`, `copy stopped:`,
`export started:`, `export stopped:`, `conflict:`, `topic refused:`; and `round trip: 192.168.1.12:47800 1.204 ms`, once
per connection, at the first measure (§9). An export is a topic of this machine that is sent
to another bridge. The program stops on SIGINT or SIGTERM; with `--auto`, also by itself (§2).

## 6. Writing on a copy

A guest may write on a copy, as on a local topic (D-02). The bridge sends the change back to the machine of the
host, where it is written into the real topic. When two writers change one field, the last change to arrive wins,
as on one machine; IRONBark does not arbitrate.

Only the fields that changed travel, in both directions (§8): a guest that writes one field does not take the others
back to older values.

**The topic is the reference** (D-35). When the bridge of the host has written values received from a copy, it
sends back what the topic holds for these fields. So a copy always ends with the values of its topic, also when the
host and a remote guest wrote the same field at the same moment and the two values crossed on the network. The
bridge of a copy does not send back what it receives.

## 7. Faults

| Case | Result for the node |
|---|---|
| the network is lost, or the host stops | the bridge closes the copy: "host not there" (spec 3) |
| the host comes back | the bridge re-creates the copy; the guest finds it at its next call (spec 3) |
| two machines host the same name | no copy is made and the bridge records the conflict: "host not there" |

A conflict lasts until no node of the machine wants the topic any more, even if one of the two hosts stops.

A machine that is cut from the network says nothing. TCP asks it after 2 seconds of silence, then each second, and the
connection is lost after 3 questions without an answer: 5 seconds in all. The bridge then says `the connection is lost`; a peer
that closes says `closed by the peer`.

**A topic name is unique in a group.** A node on a machine that hosts the topic always uses its local one.

## 8. Transport

| What | How |
|---|---|
| announcements | UDP |
| values, in both directions | TCP |

A UDP mode for chosen topics may be added in a later version without changing any node.

### What two bridges exchange about a topic

**Its definition, once.** The bridge of the host is a guest of the topic like any other: it never sees the JSON
file of the host. It takes the definition from the shared memory itself, as a JSON text (`sm_definition`,
SharedMemory 2.0.0rc3), and the other bridge creates the copy from that text. The copy has the same fields, the
same sizes and the same lock settings as the topic. The text carries no value and no default: the fields of a new
copy hold none until the first values arrive.

**Its values, as one block**, all fields read at the same moment. Numbers are little-endian (every machine
IRONBark runs on is).

| Bytes | Hold |
|---|---|
| 4 | the number of fields |
| then, per field, in the order of the definition: | |
| 1 | 1: a value follows; 0: the field holds none |
| 4 | the size of the value in bytes; 0 for none |
| size | the value |

| Field | Its value in the block |
|---|---|
| int | 8 bytes, signed or not as the field is |
| float | 8 bytes, a double |
| bool | 1 byte |
| string | its text, without a final zero |
| numpy | the data of the array |
| list or tuple with `elements` | its elements, one after the other |
| dict, list or tuple without `elements` | the bytes SharedMemory stores for it |

The bridge that receives a block checks all of it against the definition before it writes anything: a block that
is cut, too long, or with a wrong size for a field is refused whole. The fields are then written together. A
field that holds none in the block is left as it is in the copy. A bool is 0 or 1, and any other byte is refused.

**Only what changed.** A bridge keeps, per topic and per peer, what the other side is known to hold: what it sent, and
what it received. A block gives a value to the fields that differ from it, and the state 0 to the others. At first
nothing is known: the first block has every field that is not none. A field that holds a value never holds none again
(SharedMemory has no such write), so nothing is lost by using 0 for "unchanged" too.

A write on a copy (§6) goes back the same way: a block of the fields written on the copy, written into the topic. What
a new copy holds before its first values (zeros in a numpy field) is no write of a guest and is not sent.

### The messages

On one TCP connection, in both directions. Numbers are little-endian.

| Bytes | Hold |
|---|---|
| 1 | the type of the message |
| 4 | the length of what follows, at most 268435456 (256 MiB) |
| length | the content |

When both bridges have a key, the 32 bytes of the signature (§3) follow each message but HELLO and PROOF.

A **name** is 1 byte for its length, then its characters: the pattern of the name of a topic, 1 to 25 characters.

| Type | Message | Content | Sent by | Says |
|---|---|---|---|---|
| 1 | HELLO | see below | both | first message of each side |
| 2 | WANT | name | the bridge of a guest | do you host this topic? |
| 3 | DEFINITION | name, then the JSON text to the end | the bridge of the host | make the copy from this |
| 4 | VALUES | name, then a block to the end | either | these fields changed |
| 5 | GONE | name | the bridge of the host | the host stopped: the copy is closed |
| 6 | DROP | name | the bridge of a guest | no node wants it any more: stop sending |
| 7 | PING | 8 bytes, a number | both, once greeted | answer at once |
| 8 | PONG | 8 bytes, the number of the PING | both | the answer to this PING |
| 9 | PROOF | 32 bytes (§3) | both, when both have a key | I have the key |

The content of HELLO, 48 to 72 bytes:

| Bytes | Hold |
|---|---|
| 4 | `IRBK` |
| 1 | the version of the protocol: 4 |
| 8 | the id of the bridge; never 0 |
| 1 | flags: bit 0, this bridge has a key; the others are 0, and a HELLO with another one is refused |
| 32 | the challenge (§3); zeros, and not looked at, when the bridge has no key |
| 1 | the length of the name of the group, 1 to 25 |
| length | the name of the group |

WANT, DEFINITION, VALUES, GONE and DROP are the five messages of D-34; HELLO is the handshake they imply.
PING and PONG measure the link (§9); they came with version 2 of the protocol. PROOF, and the flags and the challenge of
HELLO, came with version 3. The signatures came with version 4: a bridge without a key has the new version too. A bridge of an older version is refused at the greeting, and its announcements are ignored. (One
of version 2 finds the new HELLO too long, and says that in place of the version.)

**Errors.** An unknown type, a length above the limit, a wrong name (`ironbark_requests` and `ironbark_status` are two),
a content that is not as above, a second HELLO, a PROOF that is not waited for, a DEFINITION, VALUES or GONE about a topic that was never asked for on
this connection, a definition with another name inside, a wrong signature, or a PONG that answers no PING waiting for an answer: the
connection is closed. A message that was right when it was sent (values that cross a DROP or a GONE) is not an error and
is ignored.

### Greeting

1. Each bridge listens, and connects to each peer it was given. A connection that is refused or lost is tried again
   every second (every 10 seconds when the system does not know the name of the machine). It also connects to each bridge
   it hears (§4).
2. Once connected, each side sends HELLO without waiting for the other. The id is a random number, never 0, chosen when
   the bridge starts.
3. Another magic, version or group, or a key on one side only: the connection is closed. When both have a key, each side
   sends its PROOF as soon as it has the HELLO of the other, and waits for the other's (§3); a wrong one closes the
   connection. 5 seconds after the start without the HELLO, or without the PROOF: closed too. The bridges are connected
   once all this is done.
4. **Two connections between the same two bridges**, when each was given the other or heard it: the one that the bridge with the
   smaller id started stays, and the other is closed. Both sides know the two ids, so both close the same one. When the
   same bridge started the two, the first one stays. With a key, only a connection whose proof is done counts. A bridge does not connect again to a peer that is linked to it.

**A refusal is told once.** A peer given by `--peer` is tried again every second, for its key may be corrected, and the same
reason is not told again. A bridge that was found is tried again when it is heard, as any other. One that is refused for its
key is told once per id, whichever of the two connects; the last 64 are remembered.

### A topic, from the first message to the last

| Moment | Bridge of the guest | Bridge of the host |
|---|---|---|
| a node wants the topic, or a peer connects | WANT, once per peer | remembers it; looks for the host at each round |
| the host is there | makes the copy | DEFINITION, then VALUES with every field that is not none |
| a field changes in the topic | writes it in the copy | VALUES |
| a guest writes on the copy | VALUES | writes it in the topic |
| the host stops | closes the copy; asks nothing again | GONE; looks for the host again: a new DEFINITION when it is back |
| no node wants it any more | DROP; closes the copy | forgets it |
| the connection is lost | closes the copy | forgets it |
| a host of the guest's own machine has the topic | DROP, no copy | forgets it |
| a second peer sends a DEFINITION | conflict (§7): DROP to both, no copy | forgets it |

A bridge never sends a copy to another bridge: only the machine of the host answers. Values that the topic can't take
are not written, and every value of the topic is sent again, so that the copy is right.

### Periods

Confirmed in D-44.

| What | Every |
|---|---|
| the request list is read | 100 ms |
| topics that are sent, and copies, are read; the status is written if it changed (§9) | 10 ms |
| a PING is sent to each peer (§9) | 100 ms |
| the bridge announces itself (§4; agreed, D-37) | 1 s |

A topic that changes faster gives its latest value at each reading (D-17). While more than 1 MiB waits to be sent to a
peer, nothing new is read for it: a slow network gets fewer values, always the latest, and memory does not grow.

**Without a key, any machine that reaches the port and knows the name of the group can read and write the topics** (§3).

## 9. Age and delay

Two times that a program may read about a topic (D-36). IRONBark reports these numbers and never acts on them: no value is
refused, erased or marked because it is old. The program decides what is too old.

| Number | For | Is |
|---|---|---|
| age | a guest | the time since the bridge of this machine last received anything from the bridge the copy comes from |
| delay | a host, and a guest of a remote topic | the longest time a value takes between the two machines: the 10 ms it may wait before the bridge reads it (§8), and half the last round trip measured between the two bridges; for a host with several guests, the longest |

Each is 0 when there is nothing to measure:

| Case | Age | Delay |
|---|---|---|
| no bridge on this machine | 0 | 0 |
| the topic is hosted on this machine | 0 | measured, if another machine has it |
| the topic is a copy | measured | measured: the two bridges measure the same round trip |
| the host is absent, and no copy is there | 0 | 0 |
| sent to a peer that has answered no PING yet | 0 | 0 |

**An age of 0 does not say that the host is there**: `available` does. While a machine is cut from the network the age of
its topics grows, up to the 5 seconds of §7; then the copy is closed, `available` is false and the age is 0.

The age is about the link, and not about the host: a host that runs and writes nothing has a small age.

**What a program does with them** (D-44). A guest: the value it has just read left the host at most the age and the delay
ago. A host: when the delay grows, its values reach the other machines late, and it may write less often. IRONBark does
neither by itself.

### How they are measured

Every 100 ms a bridge sends a PING to each peer it has greeted. The peer answers at once with a
PONG that has the same number. Each bridge uses its own clock only: no clock is compared between two machines. The number
has a meaning for its sender only (it is the time of the sending, in nanoseconds), and each is larger than the one before.

Anything received counts for the age: a PING of the peer, values, a part of a large message. With a key (§3) only a whole
message with a right signature counts, so that nobody else can keep the age small; while a large message arrives, the age
grows until its end.

Messages leave in order: a PING waits behind the values sent before it, so a slow network is seen in the round trip. While
more than 1 MiB waits for a peer (§8), one PING only waits for its answer, and the PINGs of this peer are answered once
less waits, by one PONG for the last of them: a peer that reads nothing makes nothing grow.

While a peer is silent the delay keeps its last value, until the connection is lost.

### The status

The bridge hosts a second small shared memory beside the request list, the **status**, named `ironbark_status`: a reserved
name, as the one of the list (§5). Only the bridge writes it: SharedMemory refuses a write of anyone else
(`consumer_write: false`).

| Field | Type | Holds |
|---|---|---|
| `heard` | dict, 81924 bytes | the copies of this machine: key, the name of the topic; value, when the bridge last received something from its peer |
| `delay` | dict, 81924 bytes | the topics of this machine that are sent: key, the name of the topic; value, the delay in nanoseconds |

The values are ints of 64 bits. `heard` is a time in nanoseconds of the clock `CLOCK_MONOTONIC`, which is one clock for
all the processes of a machine: the library computes the age when the program asks for it, with the time of that moment. So
an age also grows when the bridge itself is stuck.

The bridge writes both dicts together, every 10 ms at most, and only when something changed. A topic that is no longer
copied, or no longer sent, is no longer there at the next writing: 100 ms at most.

**Limit**: 2048 topics in each dict. Above, the last ones in the order of the names are left out, their number is 0, and
the bridge goes on.

A node opens the status as a guest, at the first age or delay that its program asks for, and looks for it again as for any
topic (spec 3 §2). A program that asks for neither never opens it. A status that can't be read gives 0, and no error.
