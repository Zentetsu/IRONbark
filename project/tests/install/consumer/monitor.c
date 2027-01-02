/*
 * File: monitor.c
 * A program of another project, built from the installed files only (INS-02): it hosts a topic and is its guest.
 * Arguments: the name of the topic, the file of its definition.
 */

#include <inttypes.h>
#include <ironbark/ironbark.h>
#include <stdio.h>

int main(int argc, char* argv[]) {
    ib_node_t* host = NULL;
    ib_node_t* guest = NULL;
    ib_topic_t* topic = NULL;
    int64_t level = 0;
    bool is_none = true;

    if (argc != 3) return 2;

    bool is_good = ib_node_create("monitor", &host) == IB_OK && ib_node_host(host, argv[1], argv[2]) == IB_OK;
    is_good = is_good && ib_node_create("display", &guest) == IB_OK && ib_node_guest(guest, argv[1]) == IB_OK && ib_node_topic(guest, argv[1], &topic) == IB_OK;
    is_good = is_good && ib_read_int(topic, "level", &level, &is_none) == IB_OK && !is_none;
    if (!is_good) fprintf(stderr, "%s\n", ib_last_error_message());
    if (is_good) printf("level: %" PRId64 "\n", level);

    ib_node_close(guest);
    ib_node_close(host);
    return is_good ? 0 : 1;
}
