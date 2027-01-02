/*
 * node.h — internal: a node and the list of its topics; creates and closes them, all or nothing.
 *
 * Spec: docs/spec/6 - C API.md, §3 and §4.
 * Internal: not installed.
 */
#ifndef IB_SRC_NODE_H
#define IB_SRC_NODE_H

#include "ironbark/ironbark.h"

/**
 * Create a node with no topic: what ib_node_create does.
 */
ib_err_t ib_node_new(const char* name, ib_node_t** node);

/**
 * Create a node from its JSON file, all or nothing: what ib_node_load does.
 */
ib_err_t ib_node_new_from_file(const char* path, ib_node_t** node);

/**
 * Close every topic of a node, the last added first, then the node.
 * @param node The node; NULL is accepted.
 */
void ib_node_end(ib_node_t* node);

/**
 * Create a hosted topic from the file of its definition, and add it to the node: what ib_node_host does.
 */
ib_err_t ib_node_add_host(ib_node_t* node, const char* name, const char* definition_path);

/**
 * Open a topic as a guest, and add it to the node: what ib_node_guest does.
 */
ib_err_t ib_node_add_guest(ib_node_t* node, const char* name);

/**
 * Give a topic of the node by its name: what ib_node_topic does.
 */
ib_err_t ib_node_find(ib_node_t* node, const char* name, ib_topic_t** topic);

#endif /* IB_SRC_NODE_H */
