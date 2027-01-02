/*
 * exports.c — the side of the host: the topics that other bridges want from this machine, and what is sent of them.
 *
 * Spec: docs/spec/4 - Remote Protocol.md, §5 to §8.
 */
#include "exports/exports.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "error/error.h"
#include "source/source.h"

/** One topic for one peer. Two peers that want the same topic have a source each: each holds values of its own. */
typedef struct {
    char name[IB_NAME_MAX_LENGTH + 1];
    ib_bridge_connection_t* peer;
    ib_bridge_source_t* source; /* NULL while no host is there */
    bool is_refused;            /* its messages would be too long: nothing more is tried */
} export_t;

struct ib_bridge_exports {
    const ib_bridge_reporter_t* reporter;
    const ib_bridge_imports_t* imports;

    export_t* list;
    size_t count;
    size_t room;
};

/* ---- Helpers ---- */

static export_t* find(ib_bridge_exports_t* exports, const ib_bridge_connection_t* peer, const char* name) {
    for (size_t i = 0; i < exports->count; i++) {
        if (exports->list[i].peer == peer && strcmp(exports->list[i].name, name) == 0) return &exports->list[i];
    }
    return NULL;
}

static void close_source(ib_bridge_exports_t* exports, export_t* export) {
    if (!export->source) return;

    ib_bridge_source_close(export->source);
    export->source = NULL;
    ib_bridge_report(exports->reporter, IB_BRIDGE_EVENT_EXPORT_STOPPED, export->name, export->peer->address, NULL);
}

static void remove_export(ib_bridge_exports_t* exports, export_t* export) {
    close_source(exports, export);
    *export = exports->list[--exports->count];
}

/* The topic is larger than a message: the peer is told that there is nothing to copy. */
static void refuse(ib_bridge_exports_t* exports, export_t* export) {
    ib_bridge_report(exports->reporter, IB_BRIDGE_EVENT_TOPIC_REFUSED, export->name, export->peer->address, "larger than a message may be");
    ib_bridge_connection_send(export->peer, IB_BRIDGE_GONE, export->name, NULL, 0);
    close_source(exports, export);
    export->is_refused = true;
}

/* Look for the host, once. */
static void open_source(ib_bridge_exports_t* exports, export_t* export) {
    size_t length = 0;

    /* A copy is no topic of this machine: two bridges that each copy from the other would never see the host stop. */
    if (ib_bridge_imports_has_copy(exports->imports, export->name)) return;

    /* Any failure is tried again at the next round: the host may be half started. */
    if (ib_bridge_source_open(export->name, &export->source) != IB_OK) return;

    const char* definition = ib_bridge_source_definition(export->source, &length);
    ib_bridge_report(exports->reporter, IB_BRIDGE_EVENT_EXPORT_STARTED, export->name, export->peer->address, NULL);
    if (!ib_bridge_connection_send(export->peer, IB_BRIDGE_DEFINITION, export->name, definition, length)) refuse(exports, export);
}

static void send_changes(ib_bridge_exports_t* exports, export_t* export) {
    const uint8_t* bytes = NULL;
    size_t size = 0;
    bool any = false;

    ib_err_t err = ib_bridge_source_changes(export->source, &bytes, &size, &any);

    if (err == IB_ERR_HOST_ABSENT) {
        ib_bridge_connection_send(export->peer, IB_BRIDGE_GONE, export->name, NULL, 0);
        close_source(exports, export);
    } else if (err == IB_OK && any) {
        if (!ib_bridge_connection_send(export->peer, IB_BRIDGE_VALUES, export->name, bytes, size)) refuse(exports, export);
    }
    /* Any other failure is of this reading only: the changes are still there at the next round. */
}

/* ---- Internal API ---- */

ib_bridge_exports_t* ib_bridge_exports_new(const ib_bridge_reporter_t* reporter, const ib_bridge_imports_t* imports) {
    ib_bridge_exports_t* result = calloc(1, sizeof(*result));
    if (!result) return NULL;

    result->reporter = reporter;
    result->imports = imports;
    return result;
}

void ib_bridge_exports_free(ib_bridge_exports_t* exports) {
    if (!exports) return;

    for (size_t i = 0; i < exports->count; i++) ib_bridge_source_close(exports->list[i].source);
    free(exports->list);
    free(exports);
}

ib_err_t ib_bridge_exports_want(ib_bridge_exports_t* exports, ib_bridge_connection_t* peer, const char* name) {
    size_t of_peer = 0;

    if (find(exports, peer, name)) return IB_OK;

    for (size_t i = 0; i < exports->count; i++) of_peer += exports->list[i].peer == peer;
    if (of_peer >= IB_BRIDGE_EXPORTS_PER_PEER_MAX) return ib_error_refuse(IB_ERR_INVALID_ARGUMENT, "more than %d topics wanted", IB_BRIDGE_EXPORTS_PER_PEER_MAX);

    if (exports->count == exports->room) {
        size_t wider = exports->room ? exports->room * 2 : 8;
        export_t* moved = realloc(exports->list, wider * sizeof(*moved));
        if (!moved) {
            ib_bridge_connection_fail(peer, "not enough memory"); /* it asks again when it is back */
            return IB_OK;
        }
        exports->list = moved;
        exports->room = wider;
    }

    export_t* export = &exports->list[exports->count++];
    *export = (export_t){.peer = peer};
    snprintf(export->name, sizeof(export->name), "%s", name);
    return IB_OK;
}

void ib_bridge_exports_drop(ib_bridge_exports_t* exports, ib_bridge_connection_t* peer, const char* name) {
    export_t* export = find(exports, peer, name);

    if (export) remove_export(exports, export);
}

ib_err_t ib_bridge_exports_values(ib_bridge_exports_t* exports, ib_bridge_connection_t* peer, const ib_bridge_message_t* message) {
    export_t* export = find(exports, peer, message->name);

    if (!export) return ib_error_refuse(IB_ERR_INVALID_ARGUMENT, "values of '%s', which neither side asked for", message->name);
    if (!export->source) return IB_OK; /* sent before the GONE arrived */

    /* Refused values are not an error of the peer: they may be of the definition before this one. Its copy holds what the
     * topic does not: every value is sent again. */
    ib_err_t err = ib_bridge_source_write(export->source, message->body, message->body_size);
    if (err != IB_OK && err != IB_ERR_HOST_ABSENT) ib_bridge_source_forget(export->source);

    return IB_OK;
}

void ib_bridge_exports_remove_peer(ib_bridge_exports_t* exports, ib_bridge_connection_t* peer) {
    for (size_t i = exports->count; i > 0; i--) {
        if (exports->list[i - 1].peer == peer) remove_export(exports, &exports->list[i - 1]);
    }
}

void ib_bridge_exports_round(ib_bridge_exports_t* exports) {
    for (size_t i = 0; i < exports->count; i++) {
        export_t* export = &exports->list[i];

        if (export->is_refused || ib_bridge_connection_is_busy(export->peer)) continue;

        if (!export->source) open_source(exports, export);
        if (export->source) send_changes(exports, export);
    }
}

bool ib_bridge_exports_is_empty(const ib_bridge_exports_t* exports) { return exports->count == 0; }

void ib_bridge_exports_measure(const ib_bridge_exports_t* exports, ib_bridge_measures_t* measures, int64_t wait) {
    for (size_t i = 0; i < exports->count; i++) {
        const export_t* export = &exports->list[i];

        if (export->source && export->peer->round_trip > 0) ib_bridge_measures_delay(measures, export->name, wait + export->peer->round_trip / 2);
    }
}
