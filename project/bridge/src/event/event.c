/*
 * event.c — what a bridge tells the program that runs it.
 *
 * Spec: docs/spec/4 - Remote Protocol.md, §8.
 */
#include "event/event.h"

#include <stddef.h>

void ib_bridge_report(const ib_bridge_reporter_t* reporter, ib_bridge_event_kind_t kind, const char* topic, const char* peer, const char* why) {
    if (!reporter->on_event) return;

    ib_bridge_event_t event = {.kind = kind, .topic = topic, .peer = peer, .why = why};
    reporter->on_event(&event, reporter->user_data);
}
