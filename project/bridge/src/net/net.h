/*
 * net.h — the sockets of the bridge: TCP on IPv4, and no call waits but the search for the address of a name.
 *
 * Spec: docs/spec/4 - Remote Protocol.md, §8.
 * Internal: not installed. Knows nothing of what the sockets carry.
 */
#ifndef IB_BRIDGE_NET_H
#define IB_BRIDGE_NET_H

#include <netinet/in.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ironbark/ironbark.h"
#include "machine/machine.h"

/* ---- Defines ---- */

/** The longest name of a machine, its final zero included. */
#define IB_BRIDGE_NET_HOST_SIZE IB_MACHINE_HOST_SIZE
/** An address as a text, "255.255.255.255:65535", its final zero included. */
#define IB_BRIDGE_NET_TEXT_SIZE 22

/*
 * A machine that is cut from the network says nothing: TCP asks it after IDLE seconds of silence, then each INTERVAL
 * seconds, and gives the connection up after COUNT questions without an answer: 5 seconds in all. Chosen, to be
 * confirmed.
 */
#define IB_BRIDGE_NET_ALIVE_IDLE_S 2
#define IB_BRIDGE_NET_ALIVE_INTERVAL_S 1
#define IB_BRIDGE_NET_ALIVE_COUNT 3

/* ---- Types ---- */

/** Where a peer is, as the user wrote it: "<host>[:<port>]". */
typedef struct {
    char host[IB_BRIDGE_NET_HOST_SIZE];
    uint16_t port;
} ib_bridge_address_t;

/* ---- Functions ---- */

/**
 * Read an address: an IPv4 address or the name of a machine, then a port if it is not the default one.
 * @param text The text.
 * @param default_port The port when the text has none.
 * @param address The address; left untouched when the function fails.
 * @return IB_OK; IB_ERR_INVALID_ARGUMENT.
 */
ib_err_t ib_bridge_net_parse(const char* text, uint16_t default_port, ib_bridge_address_t* address);

/**
 * Prepare a socket: no call on it waits, and a program started by this one does not get it.
 * @return false when the system refuses.
 */
bool ib_bridge_net_prepare(int descriptor);

/** Write an address as a text. */
void ib_bridge_net_text(const struct sockaddr_in* address, char text[IB_BRIDGE_NET_TEXT_SIZE]);

/**
 * Listen on every network of the machine.
 * @param port The port; 0 for any free one.
 * @param listener The socket; to close. Left untouched when the function fails.
 * @param real_port The port it listens on.
 * @return IB_OK; IB_ERR_INVALID_ARGUMENT when the port can't be had. ib_last_error_message says why.
 */
ib_err_t ib_bridge_net_listen(uint16_t port, int* listener, uint16_t* real_port);

/**
 * Take one connection that waits on a listener.
 * @param listener The listener.
 * @param text The address it comes from.
 * @param failed true when the system could give none (too many files open, for example): to try again later.
 * @return The socket, to close; -1 when none waits.
 */
int ib_bridge_net_accept(int listener, char text[IB_BRIDGE_NET_TEXT_SIZE], bool* failed);

/**
 * Find the IPv4 address of a host. An address is read at once; the name of a machine is asked to the system, which may
 * wait for some seconds.
 * @param address The host and its port.
 * @param found The result; left untouched when the function fails.
 * @return false when nothing is known of this name.
 */
bool ib_bridge_net_find(const ib_bridge_address_t* address, struct sockaddr_in* found);

/**
 * Start to connect. The socket can be written to once this is done: ib_bridge_net_is_connected then tells how it went.
 * @param to The address.
 * @param text The same as a text.
 * @return The socket, to close; -1 when it is refused at once.
 */
int ib_bridge_net_connect(const struct sockaddr_in* to, char text[IB_BRIDGE_NET_TEXT_SIZE]);

/** Tell whether a connection that was started is made. */
bool ib_bridge_net_is_connected(int descriptor);

/**
 * Send what the system takes now. A peer that is gone is an error, never the signal SIGPIPE.
 * @return The bytes taken, 0 when none can be now; -1 when the connection is lost.
 */
ptrdiff_t ib_bridge_net_send(int descriptor, const uint8_t* bytes, size_t size);

/**
 * Receive what is there now.
 * @param ended true when the peer closed the connection, or when it is lost.
 * @param lost true when it is lost: the peer did not close it (a machine that is cut, a reset).
 * @return The bytes received; 0 when there is none now.
 */
size_t ib_bridge_net_receive(int descriptor, uint8_t* bytes, size_t size, bool* ended, bool* lost);

#endif /* IB_BRIDGE_NET_H */
