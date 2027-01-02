/*
 * discovery.c — how bridges find each other: the announcement that each one sends again and again by UDP broadcast, and
 * those of the others.
 *
 * Spec: docs/spec/4 - Remote Protocol.md, §4.
 */

/* The interfaces of a machine are not in POSIX. With _POSIX_C_SOURCE and _XOPEN_SOURCE alone, glibc hides IFF_UP and
 * IFF_BROADCAST (net/if.h), and SO_REUSEPORT in its recent versions. Asked for in this file only, before any header. */
#if defined(__linux__) && !defined(_DEFAULT_SOURCE)
#define _DEFAULT_SOURCE
#endif

#include "discovery/discovery.h"

#include <arpa/inet.h>
#include <errno.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#include "error/error.h"
#include "net/net.h"

/** How many announcements a bridge may miss before its place is given to another. */
#define SILENCE_PERIODS 10

struct ib_bridge_discovery {
    int descriptor; /* -1: not open */
    uint16_t port;
    int64_t period;
    int64_t due_at;

    struct sockaddr_in* to; /* NULL: the broadcast addresses, looked for each time: a network may come and go */
    size_t to_count;

    ib_bridge_announcement_t own;
    uint8_t bytes[IB_BRIDGE_WIRE_ANNOUNCEMENT_MAX]; /* the same, as it is sent */
    size_t size;
};

/* ---- Internal API ---- */

ib_err_t ib_bridge_discovery_new(const char* const* announce_to, size_t count, int period_ms, ib_bridge_discovery_t** discovery) {
    ib_bridge_discovery_t* result = calloc(1, sizeof(*result));
    if (!result) return ib_error_refuse(IB_ERR_NO_MEMORY, "The discovery: not enough memory");

    result->descriptor = -1;
    result->period = period_ms > 0 ? period_ms : IB_BRIDGE_ANNOUNCE_PERIOD_MS;

    ib_err_t err = IB_OK;
    if (count > 0) {
        result->to = calloc(count, sizeof(*result->to));
        if (!result->to) err = ib_error_refuse(IB_ERR_NO_MEMORY, "The discovery: not enough memory");
    }
    for (size_t i = 0; err == IB_OK && i < count; i++) {
        ib_bridge_address_t address;

        err = ib_bridge_net_parse(announce_to[i], IB_BRIDGE_DISCOVERY_PORT, &address);
        if (err == IB_OK && !ib_bridge_net_find(&address, &result->to[i])) err = ib_error_refuse(IB_ERR_INVALID_ARGUMENT, "'%s' has no known address", announce_to[i]);
        result->to_count = i + 1;
    }
    if (err != IB_OK) {
        ib_bridge_discovery_free(result);
        return err;
    }

    *discovery = result;
    return IB_OK;
}

void ib_bridge_discovery_free(ib_bridge_discovery_t* discovery) {
    if (!discovery) return;

    if (discovery->descriptor >= 0) close(discovery->descriptor);
    free(discovery->to);
    free(discovery);
}

ib_err_t ib_bridge_discovery_open(ib_bridge_discovery_t* discovery, uint16_t port, const ib_bridge_announcement_t* own) {
    struct sockaddr_in address = {.sin_family = AF_INET, .sin_port = htons(port)};
    socklen_t size = sizeof(address);
    int on = 1;

    address.sin_addr.s_addr = htonl(INADDR_ANY);

    int descriptor = socket(AF_INET, SOCK_DGRAM, 0);
    if (descriptor == -1) return ib_error_refuse(IB_ERR_INVALID_ARGUMENT, "%s", strerror(errno));

    /* The port is shared with the programs that agree to share it: each one gets every broadcast. */
    setsockopt(descriptor, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
#ifdef SO_REUSEPORT
    setsockopt(descriptor, SOL_SOCKET, SO_REUSEPORT, &on, sizeof(on));
#endif

    if (!ib_bridge_net_prepare(descriptor) || setsockopt(descriptor, SOL_SOCKET, SO_BROADCAST, &on, sizeof(on)) != 0 || bind(descriptor, (const struct sockaddr*)&address, sizeof(address)) != 0 ||
        getsockname(descriptor, (struct sockaddr*)&address, &size) != 0) {
        int error = errno;
        close(descriptor);
        return ib_error_refuse(IB_ERR_INVALID_ARGUMENT, "%s", strerror(error));
    }

    discovery->descriptor = descriptor;
    discovery->port = ntohs(address.sin_port);
    discovery->own = *own;
    discovery->size = ib_bridge_wire_announcement(discovery->bytes, own);
    return IB_OK;
}

uint16_t ib_bridge_discovery_real_port(const ib_bridge_discovery_t* discovery) { return discovery->port; }

int ib_bridge_discovery_socket(const ib_bridge_discovery_t* discovery) { return discovery->descriptor; }

int64_t ib_bridge_discovery_due_at(const ib_bridge_discovery_t* discovery) { return discovery->due_at; }

int64_t ib_bridge_discovery_silence(const ib_bridge_discovery_t* discovery) { return discovery->period * SILENCE_PERIODS; }

void ib_bridge_discovery_announce(ib_bridge_discovery_t* discovery, int64_t now) {
    struct sockaddr_in broadcasts[IB_BRIDGE_BROADCASTS_MAX];
    const struct sockaddr_in* to = discovery->to;
    size_t count = discovery->to_count;

    if (now < discovery->due_at) return;
    discovery->due_at = now + discovery->period;

    if (!to) {
        struct in_addr addresses[IB_BRIDGE_BROADCASTS_MAX];

        count = ib_bridge_discovery_broadcasts(addresses, IB_BRIDGE_BROADCASTS_MAX);
        for (size_t i = 0; i < count; i++) broadcasts[i] = (struct sockaddr_in){.sin_family = AF_INET, .sin_port = htons(discovery->port), .sin_addr = addresses[i]};
        to = broadcasts;
    }

    /* One that fails (no network, a full buffer) is not told: the next one may pass. */
    for (size_t i = 0; i < count; i++) (void)sendto(discovery->descriptor, discovery->bytes, discovery->size, 0, (const struct sockaddr*)&to[i], sizeof(to[i]));
}

bool ib_bridge_discovery_hear(ib_bridge_discovery_t* discovery, ib_bridge_heard_t* heard) {
    uint8_t bytes[IB_BRIDGE_WIRE_ANNOUNCEMENT_MAX + 1]; /* one more: a datagram too long is cut to this, and refused */
    struct sockaddr_in from = {0};
    socklen_t from_size = sizeof(from);
    ib_bridge_announcement_t announcement;
    ssize_t size = 0;

    do {
        size = recvfrom(discovery->descriptor, bytes, sizeof(bytes), 0, (struct sockaddr*)&from, &from_size);
    } while (size < 0 && errno == EINTR);
    if (size < 0) return false;

    heard->id = 0;
    if (!ib_bridge_wire_decode_announcement(bytes, (size_t)size, &announcement)) return true;
    if (announcement.id == discovery->own.id || strcmp(announcement.group, discovery->own.group) != 0) return true;

    heard->id = announcement.id;
    heard->address = (struct sockaddr_in){.sin_family = AF_INET, .sin_port = htons(announcement.port), .sin_addr = from.sin_addr};
    return true;
}

size_t ib_bridge_discovery_broadcasts(struct in_addr* addresses, size_t most) {
    struct ifaddrs* interfaces = NULL;
    size_t count = 0;

    addresses[count++].s_addr = htonl(INADDR_BROADCAST);
    if (getifaddrs(&interfaces) != 0) return count;

    for (const struct ifaddrs* at = interfaces; at && count < most; at = at->ifa_next) {
        struct sockaddr_in address;

        if (!at->ifa_addr || at->ifa_addr->sa_family != AF_INET) continue;
        if (!(at->ifa_flags & IFF_UP) || !(at->ifa_flags & IFF_BROADCAST) || !at->ifa_broadaddr) continue;

        memcpy(&address, at->ifa_broadaddr, sizeof(address));
        if (address.sin_addr.s_addr == htonl(INADDR_ANY) || address.sin_addr.s_addr == htonl(INADDR_BROADCAST)) continue;
        addresses[count++] = address.sin_addr;
    }

    freeifaddrs(interfaces);
    return count;
}
