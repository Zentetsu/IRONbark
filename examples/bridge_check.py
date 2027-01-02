"""Check the bridge between two machines.

On each machine, start the bridge with the address of the other one, then this program:

    machine A:   ib_bridge --group check --peer <address of B>
                 python examples/bridge_check.py host

    machine B:   ib_bridge --group check --peer <address of A>
                 python examples/bridge_check.py guest

The host writes a counter ten times a second. The guest prints the counter it reads, and writes
it back in another field, which the host prints: the values travel both ways. Stop with Ctrl-C.
On one machine, without a bridge, the two programs talk through the topic directly.
"""

import sys
import time

import ironbark

TOPIC = "bridge_check"
DEFINITION = {
    "version": 2,
    "name": TOPIC,
    "fields": [
        {"name": "tick", "type": "int", "default": 0},
        {"name": "seen", "type": "int", "default": 0},
    ],
}


def host() -> None:
    """Write a counter, and print the last counter the guest says it has seen."""
    with ironbark.Node(name="check_host") as node:
        node.host(TOPIC, DEFINITION)
        topic = node[TOPIC]
        tick = 0
        while True:
            tick += 1
            topic["tick"] = tick
            if tick % 10 == 0:
                delay = topic.delay * 1000
                print(
                    f"host: tick {tick}, the guest has seen {topic['seen']}, delay {delay:.1f} ms"
                )
            time.sleep(0.1)


def guest() -> None:
    """Print the counter of the host once a second, and write it back."""
    with ironbark.Node(name="check_guest") as node:
        node.guest(TOPIC)
        topic = node[TOPIC]
        while True:
            if topic.available:
                tick = topic.get("tick", default=None)
                if tick is not None:
                    topic["seen"] = tick
                    late = (topic.age + topic.delay) * 1000
                    print(f"guest: tick {tick}, at most {late:.1f} ms old")
            else:
                print("guest: the host is not there")
            time.sleep(1)


if __name__ == "__main__":
    roles = {"host": host, "guest": guest}
    if len(sys.argv) != 2 or sys.argv[1] not in roles:
        sys.exit("usage: python examples/bridge_check.py host|guest")
    ironbark.silence_warnings()
    try:
        roles[sys.argv[1]]()
    except KeyboardInterrupt:
        pass
