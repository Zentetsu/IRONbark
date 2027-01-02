"""Print the announcements of the bridges heard on this machine, for ten seconds.

    python3 examples/discovery_listen.py

It sends nothing. It can run beside a bridge. One line per sender: its address, how many
announcements came from it, and the group it announces.
"""

import socket
import time

PORT = 47800

listener = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
if hasattr(socket, "SO_REUSEPORT"):
    listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEPORT, 1)
listener.bind(("", PORT))
listener.settimeout(0.5)

heard: dict[str, list[bytes]] = {}
end = time.monotonic() + 10
while time.monotonic() < end:
    try:
        data, (address, _) = listener.recvfrom(2048)
    except socket.timeout:
        continue
    heard.setdefault(address, []).append(data)

for address, datagrams in heard.items():
    first = datagrams[0]
    group = first[16:].decode(errors="replace") if first[:4] == b"IRBA" else "not a bridge"
    print(f"{address}: {len(datagrams)} announcements, group {group}")
if not heard:
    print("nothing heard")
