/*
 * net.c — the sockets of the bridge: TCP on IPv4, and no call waits but the search for the address of a name.
 *
 * Spec: docs/spec/4 - Remote Protocol.md, §8.
 */
#include "net/net.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/tcp.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#include "error/error.h"

/* A peer that is gone must not end the program with SIGPIPE: said at each send on Linux, once per socket on macOS. */
#ifdef __linux__
#define SEND_FLAGS MSG_NOSIGNAL
#else
#define SEND_FLAGS 0
#endif

/* ---- Helpers ---- */

static bool set_option(int descriptor, int level, int option, int value) { return setsockopt(descriptor, level, option, &value, sizeof(value)) == 0; }

/* Prepare a socket that carries messages. An option that the system refuses is done without, but SO_NOSIGPIPE: macOS
 * refuses it on a socket whose peer is gone already, and that socket is of no use. */
static bool prepare_connection(int descriptor) {
    if (!ib_bridge_net_prepare(descriptor)) return false;

#ifdef SO_NOSIGPIPE
    if (!set_option(descriptor, SOL_SOCKET, SO_NOSIGPIPE, 1)) return false;
#endif
    set_option(descriptor, IPPROTO_TCP, TCP_NODELAY, 1); /* a small change is sent at once */

    set_option(descriptor, SOL_SOCKET, SO_KEEPALIVE, 1);
#if defined(TCP_KEEPIDLE)
    set_option(descriptor, IPPROTO_TCP, TCP_KEEPIDLE, IB_BRIDGE_NET_ALIVE_IDLE_S);
#elif defined(TCP_KEEPALIVE)
    set_option(descriptor, IPPROTO_TCP, TCP_KEEPALIVE, IB_BRIDGE_NET_ALIVE_IDLE_S); /* its name on macOS */
#endif
#ifdef TCP_KEEPINTVL
    set_option(descriptor, IPPROTO_TCP, TCP_KEEPINTVL, IB_BRIDGE_NET_ALIVE_INTERVAL_S);
#endif
#ifdef TCP_KEEPCNT
    set_option(descriptor, IPPROTO_TCP, TCP_KEEPCNT, IB_BRIDGE_NET_ALIVE_COUNT);
#endif

    /* The questions are not asked while bytes wait for their acknowledgement: that case has a limit of its own. */
    int alive_s = IB_BRIDGE_NET_ALIVE_IDLE_S + IB_BRIDGE_NET_ALIVE_INTERVAL_S * IB_BRIDGE_NET_ALIVE_COUNT;
#if defined(TCP_USER_TIMEOUT)
    set_option(descriptor, IPPROTO_TCP, TCP_USER_TIMEOUT, alive_s * 1000);
#elif defined(TCP_RXT_CONNDROPTIME)
    set_option(descriptor, IPPROTO_TCP, TCP_RXT_CONNDROPTIME, alive_s);
#else
    (void)alive_s;
#endif

    return true;
}

/* ---- Internal API ---- */

ib_err_t ib_bridge_net_parse(const char* text, uint16_t default_port, ib_bridge_address_t* address) { return ib_machine_read_address(text, default_port, address->host, &address->port); }

bool ib_bridge_net_prepare(int descriptor) {
    int flags = fcntl(descriptor, F_GETFL);

    return flags != -1 && fcntl(descriptor, F_SETFL, flags | O_NONBLOCK) != -1 && fcntl(descriptor, F_SETFD, FD_CLOEXEC) != -1;
}

void ib_bridge_net_text(const struct sockaddr_in* address, char text[IB_BRIDGE_NET_TEXT_SIZE]) {
    char host[INET_ADDRSTRLEN] = "?";

    inet_ntop(AF_INET, &address->sin_addr, host, sizeof(host));
    snprintf(text, IB_BRIDGE_NET_TEXT_SIZE, "%s:%u", host, (unsigned)ntohs(address->sin_port));
}

ib_err_t ib_bridge_net_listen(uint16_t port, int* listener, uint16_t* real_port) {
    struct sockaddr_in address = {.sin_family = AF_INET, .sin_port = htons(port)};
    socklen_t size = sizeof(address);

    address.sin_addr.s_addr = htonl(INADDR_ANY);

    int descriptor = socket(AF_INET, SOCK_STREAM, 0);
    if (descriptor == -1) return ib_error_refuse(IB_ERR_INVALID_ARGUMENT, "No socket can be made: %s", strerror(errno));

    /* The port of a bridge that just stopped can be taken again at once. */
    set_option(descriptor, SOL_SOCKET, SO_REUSEADDR, 1);

    if (!ib_bridge_net_prepare(descriptor) || bind(descriptor, (const struct sockaddr*)&address, sizeof(address)) != 0 || listen(descriptor, 16) != 0 ||
        getsockname(descriptor, (struct sockaddr*)&address, &size) != 0) {
        int error = errno;
        close(descriptor);
        return ib_error_refuse(IB_ERR_INVALID_ARGUMENT, "The port %u can't be listened on: %s", (unsigned)port, strerror(error));
    }

    *listener = descriptor;
    *real_port = ntohs(address.sin_port);
    return IB_OK;
}

int ib_bridge_net_accept(int listener, char text[IB_BRIDGE_NET_TEXT_SIZE], bool* failed) {
    *failed = false;

    for (;;) {
        struct sockaddr_in address = {0};
        socklen_t size = sizeof(address);

        int descriptor = accept(listener, (struct sockaddr*)&address, &size);
        if (descriptor == -1) {
            if (errno == EINTR || errno == ECONNABORTED) continue;
            *failed = errno != EAGAIN && errno != EWOULDBLOCK;
            return -1;
        }
        if (prepare_connection(descriptor)) {
            ib_bridge_net_text(&address, text);
            return descriptor;
        }
        close(descriptor);
    }
}

bool ib_bridge_net_find(const ib_bridge_address_t* address, struct sockaddr_in* found) {
    struct sockaddr_in result = {.sin_family = AF_INET, .sin_port = htons(address->port)};

    if (inet_pton(AF_INET, address->host, &result.sin_addr) != 1) {
        struct addrinfo hints = {.ai_family = AF_INET, .ai_socktype = SOCK_STREAM};
        struct addrinfo* list = NULL;

        if (getaddrinfo(address->host, NULL, &hints, &list) != 0 || !list) return false;

        struct sockaddr_in first;
        memcpy(&first, list->ai_addr, sizeof(first));
        freeaddrinfo(list);
        result.sin_addr = first.sin_addr;
    }

    *found = result;
    return true;
}

int ib_bridge_net_connect(const struct sockaddr_in* to, char text[IB_BRIDGE_NET_TEXT_SIZE]) {
    ib_bridge_net_text(to, text);

    int descriptor = socket(AF_INET, SOCK_STREAM, 0);
    if (descriptor == -1) return -1;

    /* Interrupted by a signal, the connection goes on by itself, as one in progress. */
    if (!prepare_connection(descriptor) || (connect(descriptor, (const struct sockaddr*)to, sizeof(*to)) != 0 && errno != EINPROGRESS && errno != EINTR)) {
        close(descriptor);
        return -1;
    }
    return descriptor;
}

bool ib_bridge_net_is_connected(int descriptor) {
    int error = 0;
    socklen_t size = sizeof(error);

    return getsockopt(descriptor, SOL_SOCKET, SO_ERROR, &error, &size) == 0 && error == 0;
}

ptrdiff_t ib_bridge_net_send(int descriptor, const uint8_t* bytes, size_t size) {
    for (;;) {
        ssize_t count = send(descriptor, bytes, size, SEND_FLAGS);

        if (count >= 0) return (ptrdiff_t)count;
        if (errno == EINTR) continue;
        return errno == EAGAIN || errno == EWOULDBLOCK ? 0 : -1;
    }
}

size_t ib_bridge_net_receive(int descriptor, uint8_t* bytes, size_t size, bool* ended, bool* lost) {
    for (;;) {
        ssize_t count = recv(descriptor, bytes, size, 0);

        if (count > 0) return (size_t)count;
        if (count < 0 && errno == EINTR) continue;
        if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return 0;

        /* Nothing more will come: the peer closed (0), or the system gave the connection up (an error). */
        *ended = true;
        if (count < 0) *lost = true;
        return 0;
    }
}
