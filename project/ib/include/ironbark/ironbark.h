/*
 * ironbark.h — public API: nodes, topics, field reads and writes.
 *
 * Spec: docs/spec/6 - C API.md.
 * Public: installed with the library. So is error.h, which it includes. It includes the header of SharedMemory, for
 * the types of the fields.
 *
 * Threads (D-11): a node, and the topics taken from it, are used by one thread, the one that created the node.
 * IRONBark starts no thread.
 */
#ifndef IRONBARK_H
#define IRONBARK_H

#include <sharedmemory/sharedmemory.h>

#include "error.h"

/** Marks a function that the shared library exports: the others stay private to it. */
#define IB_API __attribute__((visibility("default")))

/** A node: made by ib_node_load and ib_node_create, ended by ib_node_close. Opaque. */
typedef struct ib_node ib_node_t;

/** A topic of a node, hosted or guest: given by ib_node_topic. It belongs to its node and ends with it. Opaque. */
typedef struct ib_topic ib_topic_t;

#ifdef __cplusplus
extern "C" {
#endif

/* ---- Node ---- */

/**
 * Create a node from its JSON file (spec 2): every topic the file lists under "host" is created, every topic it lists
 * under "guest" is opened. All or nothing: when one topic can't be created, those already created are closed again and
 * no node is given.
 * @param path The path of the node file.
 * @param node The node; to end with ib_node_close. Left untouched when the function fails.
 * @return IB_ERR_INVALID_FILE and IB_ERR_NAME_MISMATCH for a file that spec 2 refuses; IB_ERR_ALREADY_HOSTED when a
 *         running node hosts one of the topics; IB_ERR_SHAREDMEMORY for a definition that SharedMemory refuses;
 *         IB_ERR_NO_MEMORY; IB_ERR_INVALID_ARGUMENT. ib_last_error_message says why.
 */
IB_API ib_err_t ib_node_load(const char* path, ib_node_t** node);

/**
 * Create a node with no topic: topics are added with ib_node_host and ib_node_guest.
 * @param name The name of the node: `[a-zA-Z][a-zA-Z0-9_]*`, 1 to 25 characters.
 * @param node The node; to end with ib_node_close. Left untouched when the function fails.
 * @return IB_ERR_INVALID_NAME; IB_ERR_NO_MEMORY; IB_ERR_INVALID_ARGUMENT.
 */
IB_API ib_err_t ib_node_create(const char* name, ib_node_t** node);

/**
 * Close every topic of a node, then the node. The topics it hosts stop: their guests see that the host is not there.
 * The topics given by ib_node_topic are ended with it.
 * @param node The node. NULL: nothing is done.
 * @return IB_OK.
 */
IB_API ib_err_t ib_node_close(ib_node_t* node);

/* ---- Topics of a node ---- */

/**
 * Create a topic and host it, from the file of its definition. A path only, as sm_create; a definition written inline
 * is given in the node file.
 * @param node The node.
 * @param name The name of the topic: the pattern of the name of a node. The definition must have this name.
 * @param definition_path The path of the file of the definition: a SharedMemory schema, with its name.
 * @return IB_ERR_TOPIC_EXISTS when the node has a topic of this name already, hosted or guest; IB_ERR_INVALID_NAME;
 *         IB_ERR_INVALID_FILE; IB_ERR_NAME_MISMATCH; IB_ERR_ALREADY_HOSTED when a running node hosts the topic;
 *         IB_ERR_SHAREDMEMORY for a definition that SharedMemory refuses; IB_ERR_NO_MEMORY; IB_ERR_INVALID_ARGUMENT.
 *         The node is left as it was. ib_last_error_message says why.
 */
IB_API ib_err_t ib_node_host(ib_node_t* node, const char* name, const char* definition_path);

/**
 * Open a topic as a guest. It succeeds whether the host is there or not (spec 3).
 * @param node The node.
 * @param name The name of the topic.
 * @return IB_ERR_TOPIC_EXISTS when the node has a topic of this name already, hosted or guest; IB_ERR_INVALID_NAME;
 *         IB_ERR_NO_MEMORY; IB_ERR_INVALID_ARGUMENT. The node is left as it was.
 */
IB_API ib_err_t ib_node_guest(ib_node_t* node, const char* name);

/**
 * Give a topic of a node, to read and write its fields.
 * @param node The node.
 * @param name The name of the topic.
 * @param topic The topic: good until ib_node_close. Left untouched when the function fails.
 * @return IB_ERR_UNKNOWN_TOPIC when the node neither hosts the topic nor is a guest of it; IB_ERR_INVALID_ARGUMENT.
 */
IB_API ib_err_t ib_node_topic(ib_node_t* node, const char* name, ib_topic_t** topic);

/* ---- State of a topic ---- */

/**
 * Tell whether the host of a topic is there (spec 3). One look, no waiting. An absent host is not an error here. A
 * guest topic whose host has come back is connected to it again by this call.
 * @param topic The topic.
 * @param available true when the host is there; always true for a topic the node hosts.
 * @return IB_OK; IB_ERR_INVALID_ARGUMENT without a topic or without a place for the answer.
 */
IB_API ib_err_t ib_topic_available(ib_topic_t* topic, bool* available);

/*
 * Two times measured by the bridge (spec 4 §9). IRONBark reports these numbers and never acts on them: the program decides
 * what is too old. One read of a shared memory of this machine, no network, no waiting. Whatever the state of the host,
 * they are no error: without a number, the answer is 0.
 */

/**
 * Give how long ago the bridge of this machine last heard from the machine of the host of a topic: how old the values of
 * a guest may be, without the time they travelled.
 * @param topic The topic.
 * @param seconds The time in seconds. 0 for a topic that is on this machine, without a bridge, and when the topic is not
 *                copied now: to read with ib_topic_available, which tells whether the host is there.
 * @return IB_OK; IB_ERR_INVALID_ARGUMENT without a topic or without a place for the answer.
 */
IB_API ib_err_t ib_topic_age(ib_topic_t* topic, double* seconds);

/**
 * Give the longest time the values of a topic take between the machine of its host and another one: the time a value may
 * wait before the bridge reads it, and half the last round trip measured between the two bridges. For a host: to its
 * slowest remote guest. For a guest of a topic of another machine: from its host; a value just read left the host at
 * most the age and the delay ago.
 * @param topic The topic.
 * @param seconds The time in seconds. 0 when the topic is on one machine only, before the first measure, and without a
 *                bridge.
 * @return IB_OK; IB_ERR_INVALID_ARGUMENT without a topic or without a place for the answer.
 */
IB_API ib_err_t ib_topic_delay(ib_topic_t* topic, double* seconds);

/* ---- Reading and writing a field ---- */

/*
 * One function per type, one for one with SharedMemory: ib_ in place of sm_, the topic in place of the handle, the
 * other arguments the same. Both a host and a guest read and write (D-02). No call waits: on a topic whose host is not
 * there, each one gives IB_ERR_HOST_ABSENT at once (spec 3).
 * Errors of all of them: IB_ERR_HOST_ABSENT, IB_ERR_UNKNOWN_FIELD, IB_ERR_INVALID_ARGUMENT for a missing argument
 * (a buffer or a list of values may be missing only when its size or its count is 0),
 * IB_ERR_SHAREDMEMORY for every other refusal of SharedMemory (ib_last_sm_error gives its code).
 */

/* The topic and the field are the first two arguments of every function; each returns the error code. */

/**
 * Read an int field.
 * @param value The value; left untouched when the function fails (D-23).
 * @param is_none true when the field holds none; left untouched when the function fails.
 */
IB_API ib_err_t ib_read_int(ib_topic_t* topic, const char* field, int64_t* value, bool* is_none);

/** Write an int field. Nothing is written when the function fails. */
IB_API ib_err_t ib_write_int(ib_topic_t* topic, const char* field, int64_t value);

/**
 * Read an unsigned int field.
 * @param value The value; left untouched when the function fails (D-23).
 * @param is_none true when the field holds none; left untouched when the function fails.
 */
IB_API ib_err_t ib_read_uint(ib_topic_t* topic, const char* field, uint64_t* value, bool* is_none);

/** Write an unsigned int field. Nothing is written when the function fails. */
IB_API ib_err_t ib_write_uint(ib_topic_t* topic, const char* field, uint64_t value);

/**
 * Read a bool field.
 * @param value The value; left untouched when the function fails (D-23).
 * @param is_none true when the field holds none; left untouched when the function fails.
 */
IB_API ib_err_t ib_read_bool(ib_topic_t* topic, const char* field, bool* value, bool* is_none);

/** Write a bool field. Nothing is written when the function fails. */
IB_API ib_err_t ib_write_bool(ib_topic_t* topic, const char* field, bool value);

/**
 * Read a float field.
 * @param value The value; left untouched when the function fails (D-23).
 * @param is_none true when the field holds none; left untouched when the function fails.
 */
IB_API ib_err_t ib_read_float(ib_topic_t* topic, const char* field, double* value, bool* is_none);

/** Write a float field. Nothing is written when the function fails. */
IB_API ib_err_t ib_write_float(ib_topic_t* topic, const char* field, double value);

/*
 * Buffers (D-31): when a read fails, the length, the count and is_none are left untouched, and the content of the
 * buffer is not to be used. One exception, as in SharedMemory: for a buffer too small (IB_ERR_SHAREDMEMORY with
 * SM_ERR_SIZE_OVERFLOW behind it), the length of a string, or the size used of a dict or of a list or tuple without
 * elements, says how much is needed: read again with a buffer of that size (one byte more for a string). A buffer may be
 * NULL when its size is 0. A read on a topic whose host is not there touches nothing at all.
 */

/** Read a string field: as sm_read_string. */
IB_API ib_err_t ib_read_string(ib_topic_t* topic, const char* field, char* buffer, size_t size, size_t* length, bool* is_none);

/** Write a string field: as sm_write_string. */
IB_API ib_err_t ib_write_string(ib_topic_t* topic, const char* field, const char* text, size_t length);

/** Read a numpy field, with a copy: as sm_read_numpy. */
IB_API ib_err_t ib_read_numpy(ib_topic_t* topic, const char* field, const sm_numpy_desc_t* desc, void* data, size_t size, bool* is_none);

/** Write a numpy field: as sm_write_numpy. */
IB_API ib_err_t ib_write_numpy(ib_topic_t* topic, const char* field, const sm_numpy_desc_t* desc, const void* data, size_t size);

/** Read a list or tuple field with declared elements: as sm_read_list. */
IB_API ib_err_t ib_read_list(ib_topic_t* topic, const char* field, const sm_list_desc_t* desc, void* values, uint32_t max_count, uint32_t* count, bool* is_none);

/** Write a list or tuple field with declared elements: as sm_write_list. */
IB_API ib_err_t ib_write_list(ib_topic_t* topic, const char* field, const sm_list_desc_t* desc, const void* values, uint32_t count);

/** Change a part of a list field with declared elements: as sm_update_list. */
IB_API ib_err_t ib_update_list(ib_topic_t* topic, const char* field, const sm_list_desc_t* desc, uint32_t first, const void* values, uint32_t count);

/** Read a dict field, encoded: as sm_read_dict. */
IB_API ib_err_t ib_read_dict(ib_topic_t* topic, const char* field, uint8_t* buffer, size_t size, size_t* used, bool* is_none);

/** Write a dict field, encoded: as sm_write_dict. */
IB_API ib_err_t ib_write_dict(ib_topic_t* topic, const char* field, const uint8_t* bytes, size_t size);

/** Read a list without elements field, encoded: as sm_read_mixed_list. */
IB_API ib_err_t ib_read_mixed_list(ib_topic_t* topic, const char* field, uint8_t* buffer, size_t size, size_t* used, bool* is_none);

/** Write a list without elements field, encoded: as sm_write_mixed_list. */
IB_API ib_err_t ib_write_mixed_list(ib_topic_t* topic, const char* field, const uint8_t* bytes, size_t size);

/** Read a tuple without elements field, encoded: as sm_read_mixed_tuple. */
IB_API ib_err_t ib_read_mixed_tuple(ib_topic_t* topic, const char* field, uint8_t* buffer, size_t size, size_t* used, bool* is_none);

/** Write a tuple without elements field, encoded: as sm_write_mixed_tuple. */
IB_API ib_err_t ib_write_mixed_tuple(ib_topic_t* topic, const char* field, const uint8_t* bytes, size_t size);

/** Change the keys given of a dict field: as sm_update_dict. */
IB_API ib_err_t ib_update_dict(ib_topic_t* topic, const char* field, const uint8_t* bytes, size_t size);

/* ---- A numpy field without a copy ---- */

/**
 * Borrow a numpy array: a read-only view of the shared memory itself, as sm_borrow_numpy. While a view is borrowed,
 * the topic stays on the shared memory it was borrowed from, even if its host is gone: a guest finds a new host only
 * after ib_release.
 * @param borrow The view; its data is NULL for none, and there is then nothing to release. Left untouched when the
 *               function fails.
 */
IB_API ib_err_t ib_borrow_numpy(ib_topic_t* topic, const char* field, const sm_numpy_desc_t* desc, sm_borrow_t* borrow, bool* is_none);

/**
 * Release a borrow: says whether a write overlapped it, as sm_release.
 * @return IB_OK if the view was good all along, even if the host went away meanwhile; IB_ERR_SHAREDMEMORY with
 *         SM_ERR_TORN_READ behind it (ib_last_sm_error) if a write overlapped it: throw away what was computed from the
 *         view.
 */
IB_API ib_err_t ib_release(ib_topic_t* topic, const sm_borrow_t* borrow);

/** Give a numpy array to a function, without a copy whenever possible: as sm_process_numpy. */
IB_API ib_err_t ib_process_numpy(ib_topic_t* topic, const char* field, const sm_numpy_desc_t* desc, sm_process_t process, void* context, void* buffer, size_t size, bool* is_none);

/* ---- Several fields together ---- */

/** Write several fields together: as sm_write_group. items[i].err holds the code of SharedMemory for item i. */
IB_API ib_err_t ib_write_group(ib_topic_t* topic, sm_item_t* items, size_t count);

/** Write every field of the topic together: as sm_write_all. */
IB_API ib_err_t ib_write_all(ib_topic_t* topic, sm_item_t* items, size_t count);

/**
 * Read several fields together: as sm_read_group. slots[i].err holds the code of SharedMemory for slot i. When the
 * function fails, the results of the slots are not to be used.
 */
IB_API ib_err_t ib_read_group(ib_topic_t* topic, sm_slot_t* slots, size_t count);

/* ---- The fields of a topic ---- */

/**
 * Give the name of a field by its position, to list the fields: as sm_field_name.
 * @param name The name: good until the next call on this topic. Left untouched when the function fails.
 * @return IB_ERR_UNKNOWN_FIELD past the last field; IB_ERR_HOST_ABSENT: the fields of a guest topic are known only
 *         while its host is there.
 */
IB_API ib_err_t ib_field_name(ib_topic_t* topic, uint16_t index, const char** name);

/** Tell which functions read and write a field: as sm_field_kind. */
IB_API ib_err_t ib_field_kind(ib_topic_t* topic, const char* field, sm_kind_t* kind, sm_type_tag_t* type);

/** Give the description of a numpy field: as sm_numpy_desc. */
IB_API ib_err_t ib_numpy_desc(ib_topic_t* topic, const char* field, sm_numpy_desc_t* out);

/** Give the description of a list or tuple field with declared elements: as sm_list_desc. */
IB_API ib_err_t ib_list_desc(ib_topic_t* topic, const char* field, sm_list_desc_t* out, uint32_t* capacity);

/* ---- Errors ---- */

/**
 * Tell why the last ib_node_load, ib_node_create, ib_node_host or ib_node_guest of this thread was refused. Reads and
 * writes neither set nor clear this message.
 * @return The message; empty if that call succeeded or left none. Valid until the next of these calls in this thread.
 */
IB_API const char* ib_last_error_message(void);

/**
 * Give the code of SharedMemory behind the last IB_ERR_SHAREDMEMORY that a function of IRONBark gave in this thread
 * (D-24). It needs neither a node nor a topic.
 * @return The code of SharedMemory; SM_ERR_OK if no function gave IB_ERR_SHAREDMEMORY in this thread. It has a meaning
 *         only just after a call that gave IB_ERR_SHAREDMEMORY.
 */
IB_API sm_err_t ib_last_sm_error(void);

#ifdef __cplusplus
}
#endif

#endif /* IRONBARK_H */
