A node on one machine can be a guest of a topic that another machine hosts. The code and the files of the nodes do not
change. Each machine only needs one small file.

This page uses two machines, `robot` and `laptop`. A node on `robot` hosts the topic `battery`. A node on `laptop` is a
guest of it, and was written as in the [Tutorial](Tutorial.md).

## The bridge
The **bridge** is a program, `ib_bridge`, that comes with IRONBark. One runs on each machine. It does all the network
work.

| Machine | What its bridge does |
|---|---|
| of the host | reads the topic, and sends its values |
| of the guest | makes a **copy** of the topic on its own machine, and keeps it up to date |

The guest reads the copy as it reads any topic. A topic is copied only while a node asks for it.

## The file of the machine
Write this file on each of the two machines, as `~/.ironbark/bridge.json`:
<!-- test: bridge.json -->
```json
{
    "group": "robot"
}
```
The **group** is a name that you choose. A bridge talks only to the bridges of its own group. Without this file, no bridge
is started and the topics stay on the machine.

Then start the two programs as usual. That is all.

| Key | Required | |
|---|---|---|
| `group` | yes | The name of the group: a letter, then letters, digits or `_`; 25 characters at most. |
| `key_file` | no | The path of the file that holds the [secret key](#the-secret-key). `~/` is the home folder; a relative path starts from the folder of `bridge.json`. |
| `peers` | no | A list of bridges to connect to, each `"<host>"` or `"<host>:<port>"`: for a network that [broadcasts do not cross](#finding-the-other-machines). |
| `port` | no | The TCP port that the bridge listens on. 47800 by default; 0: any free one. |
| `discovery` | no | `false`: the bridge does not announce itself and does not listen to the others. Only `peers` is used. `true` by default. |
| `stop_after` | no | How many seconds the bridge goes on after the last node. 10 by default. |

An example with every key:
<!-- test: bridge.json -->
```json
{
    "group": "robot",
    "key_file": "~/.ironbark/robot.key",
    "peers": ["192.168.1.10", "robot.local:47801"],
    "port": 47800,
    "discovery": true,
    "stop_after": 10
}
```
No other key is accepted: `"keyfile"` let through would be a bridge without a key.

## Start and stop
The first node that is created on the machine starts the bridge. The bridge stops by itself 10 seconds after the last node
of the machine has ended: a program that is restarted at once finds it, and its connections, still there.

If the bridge can't be started, the program goes on with the topics of its own machine. It prints one line that says why:
```text
ironbark: warning: no bridge is started, the topics stay on this machine: The file '/home/me/.ironbark/bridge.json': unknown key "keyfile"
```
`ironbark.silence_warnings()` does not stop this line. To never start a bridge, set the environment variable
`IB_BRIDGE_PATH` to an empty value.

When a bridge is killed, the nodes that are running do not start another one. The next node that is created does.

## The secret key
⚠ Without a key, any machine that can reach the bridge and knows the name of the group can read **and write** the topics.
The name of the group is not a secret: each bridge announces it on the network. On a robot, writing a topic may move it.

A key closes that door. Make one, once:
```console
> head -c 32 /dev/urandom | base64 > ~/.ironbark/robot.key
> chmod 600 ~/.ironbark/robot.key
```
Copy this file to each machine of the group by a safe way, such as `scp`. Then name it in each `bridge.json`:
<!-- test: bridge.json -->
```json
{
    "group": "robot",
    "key_file": "~/.ironbark/robot.key"
}
```
The key is the first line of the file, 1 to 256 bytes. It is never sent over the network. Two bridges connect only if both
have the same key, or if neither has one.

What the key does, and what it does not do:

| Another machine, without the key | |
|---|---|
| joins the group | no |
| changes, adds or repeats a message | no: every message is signed, and a wrong signature closes the connection |
| **reads the values on the network** | **yes: the values are not encrypted** |
| delays the messages, or cuts the connection | yes |

If nobody else may read the values, use a network that encrypts them, such as a VPN.

A bridge without a key says so when it starts. When a node started it, the program of this node prints the warning, once:
```text
ironbark: warning: the bridge of this machine is started without a key: any machine that can reach this one and knows the name of the group can read and write the topics ("key_file" in '/home/me/.ironbark/bridge.json' gives the group a secret key)
```
A program that finds the bridge already there prints nothing.

## Finding the other machines
Each bridge announces itself on the local network once a second, by a broadcast: a message to every machine of this
network. The bridges of the same group that hear it connect to it. There is no address to write.

Broadcasts do not cross a router, nor most VPNs. Some Wi-Fi access points and firewalls stop them too. There, give the
address by hand. One of the two machines is enough:
<!-- test: bridge.json -->
```json
{
    "group": "robot",
    "key_file": "~/.ironbark/robot.key",
    "peers": ["192.168.1.10"]
}
```

## What changes for a program
- **A guest may write**, as on one machine. Its bridge sends the change to the machine of the host. When two programs write
  the same field, the last change to arrive wins.
- **The bridge reads a topic every 10 ms.** A topic that changes faster gives its latest value at each reading, and the
  values in between are not sent.
- **A topic name is unique in a group.** When two other machines host the same name, no copy is made: the guest sees
  "host not there", and the log says `conflict:`. A node whose own machine hosts the topic always uses that one.
- **While a copy is there, its name is taken** on the machine: a node that wants to host it gets `IBAlreadyHostedError`.
- **The network is lost:** the guest keeps reading the last values for about 5 seconds. Then the copy is closed, and the
  guest sees "host not there". When the network is back, its next calls find the topic again.

## How old is a value
A topic gives two numbers, in seconds. They are measured by the bridge.

| | |
|---|---|
| `battery.age` | For a guest: how long ago its machine last heard from the machine of the host. On a good network it stays near or below 0.1 s, as the bridges speak to each other every 100 ms. It grows when the network is cut. |
| `battery.delay` | The time that values take from the machine of the host to the other one: at most 10 ms before the bridge reads the topic, and the time on the network. For a host with guests on several machines, the longest. |

Both are `0.0` when there is nothing to measure: no bridge, a topic that is on one machine only, a host that is not there.
So an age of 0 does not say that the host is there: `available` does.

IRONBark reports these numbers and never acts on them. The program decides.

**A guest** checks that a value is not too old: the value that it has just read left the host at most `age + delay` ago.
<!-- test: run old/display -->
```python
import ironbark

node = ironbark.Node(name="display")
node.guest("battery")
battery = node["battery"]

level = battery.get("level")
if not battery.available or battery.age + battery.delay > 0.5:      # 0.5 s: the choice of this program
    level = None
```
**A host** writes less often when the delay grows:
<!-- test: run old/monitor -->
```python
import time

import ironbark

with ironbark.Node(name="monitor") as node:
    node.host("battery", {
        "version": 2,
        "name": "battery",
        "fields": [{"name": "level", "type": "int", "default": 100}],
    })
    battery = node["battery"]
    while True:
        battery["level"] -= 1
        time.sleep(max(0.05, 2 * battery.delay))                    # 0.05 s, or more on a slow network
```

## The log
A bridge that a node started writes what happens in `~/.ironbark/bridge.log`. The file is emptied at each start. On
`laptop`, for a program that read `battery` and ended:
```text
process: 1295931
group: robot
listening: 47800
key: yes
discovery: 47800
found: 192.168.1.10:47800
peer connected: 192.168.1.10:45786
round trip: 192.168.1.10:45786 0.023 ms
wanted: battery
copy started: battery from 192.168.1.10:45786
copy stopped: battery from 192.168.1.10:45786
peer disconnected: 192.168.1.10:45786 (closed by the peer)
no longer wanted: battery
no node left: the bridge stops
```
`process` is the number of the process, to stop it by hand (`kill 1295931`). On `robot`, the line `export started: battery
to ...` says that the topic is being sent.

## Two machines do not connect
Look at `~/.ironbark/bridge.log` on both machines while the two programs run.

| The log says | What to check |
|---|---|
| there is no log, or it is an old one | The file `~/.ironbark/bridge.json` is there, and the program printed no `ironbark: warning`. |
| no line `found:` nor `peer connected:` | The same `group` on both machines: another group is ignored without a word. The same version of IRONBark on both. Port 47800 open in the firewall of both, in UDP and in TCP. If broadcasts do not pass, add `peers`. |
| `found:`, and no `peer connected:` | Port 47800 open in TCP on both machines. |
| `peer refused: ... (it has another key)` | The same content in the key file of both machines. |
| `peer refused: ... (it has a key, and this bridge has none)` | `key_file` in the `bridge.json` of both machines. |
| `peer refused: ... (it is of the group 'lab')` | The same `group` on both machines. |
| `discovery failed:` | Another program uses UDP port 47800. Stop it, or use `peers`. |
| `peer connected:`, and no `copy started:` | The name of the topic is the same on both sides, its host runs, and there is no line `conflict:`. |

After a change of `bridge.json`, stop every node of the machine and wait for the bridge to stop: it reads the file when it
starts.

## Starting the bridge by hand
To see its lines in a terminal, or to use it without the file. Stop the other bridge of the machine first: a second one
ends at once.
```console
> ib_bridge --group robot --key-file ~/.ironbark/robot.key --peer 192.168.1.10
```

| Option | |
|---|---|
| `--group <name>` | The name of the group. Required. |
| `--key-file <path>` | The file of the secret key. |
| `--port <n>` | The TCP port, 47800 by default. |
| `--peer <host>[:<port>]` | Another bridge to connect to. Given once per bridge. |
| `--no-discovery` | Use `--peer` only. |
| `--auto` | Take the settings of `~/.ironbark/bridge.json` in place of the options above, and stop after the last node. |
| `--log` | With `--auto`: write in `~/.ironbark/bridge.log`. This is how a node starts the bridge. |
| `--help` | Print the options. |
| `--version` | Print the version. |

Started with `--group`, the bridge does not read `bridge.json`, and runs until it is stopped (Ctrl-C).

The Python package keeps the program inside its own folder. This prints its path:
```console
> python -c "import ironbark, os; print(os.path.join(os.path.dirname(ironbark.__file__), 'bin', 'ib_bridge'))"
```
