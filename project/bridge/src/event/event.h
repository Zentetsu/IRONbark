/*
 * event.h — what a bridge tells the program that runs it: one call of a function per event.
 *
 * Spec: docs/spec/4 - Remote Protocol.md, §4 and §8.
 * Internal: not installed.
 */
#ifndef IB_BRIDGE_EVENT_H
#define IB_BRIDGE_EVENT_H

#include <stdint.h>

/* ---- Types ---- */

typedef enum {
    IB_BRIDGE_EVENT_LISTENING,         /* port */
    IB_BRIDGE_EVENT_PEER_CONNECTED,    /* peer */
    IB_BRIDGE_EVENT_PEER_DISCONNECTED, /* peer, why */
    IB_BRIDGE_EVENT_PEER_REFUSED,      /* peer, why */
    IB_BRIDGE_EVENT_WANTED,            /* topic */
    IB_BRIDGE_EVENT_NO_LONGER_WANTED,  /* topic */
    IB_BRIDGE_EVENT_COPY_STARTED,      /* topic, peer */
    IB_BRIDGE_EVENT_COPY_STOPPED,      /* topic, peer */
    IB_BRIDGE_EVENT_EXPORT_STARTED,    /* topic, peer */
    IB_BRIDGE_EVENT_EXPORT_STOPPED,    /* topic, peer */
    IB_BRIDGE_EVENT_CONFLICT,          /* topic, peer: the second one that hosts it */
    IB_BRIDGE_EVENT_TOPIC_REFUSED,     /* topic, peer, why: it is not copied from, or not sent to, this peer */
    IB_BRIDGE_EVENT_ROUND_TRIP,        /* peer, round_trip: the first one measured with this peer */
    IB_BRIDGE_EVENT_DISCOVERY,         /* port: the UDP one; the bridge announces itself and hears the others */
    IB_BRIDGE_EVENT_DISCOVERY_FAILED,  /* port, why: the bridge goes on without */
    IB_BRIDGE_EVENT_FOUND              /* peer: a bridge of the group, heard for the first time */
} ib_bridge_event_kind_t;

/** An event. The comment of its kind says which members it has; the others are NULL or 0. Good during the call only. */
typedef struct {
    ib_bridge_event_kind_t kind;
    const char* topic;
    const char* peer; /* its address, "192.168.1.12:47800" */
    const char* why;
    uint16_t port;
    int64_t round_trip; /* in nanoseconds */
} ib_bridge_event_t;

/** Receives each event. It may not call the bridge. */
typedef void (*ib_bridge_on_event_t)(const ib_bridge_event_t* event, void* user_data);

/** Where the events go. */
typedef struct {
    ib_bridge_on_event_t on_event; /* NULL: nowhere */
    void* user_data;
} ib_bridge_reporter_t;

/* ---- Functions ---- */

/** Give an event about a peer, a topic, or both; NULL for what it has not. */
void ib_bridge_report(const ib_bridge_reporter_t* reporter, ib_bridge_event_kind_t kind, const char* topic, const char* peer, const char* why);

#endif /* IB_BRIDGE_EVENT_H */
