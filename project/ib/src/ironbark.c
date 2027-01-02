/*
 * ironbark.c — the public functions: each one a few lines that call the modules.
 *
 * Spec: docs/spec/6 - C API.md.
 */
#include "ironbark/ironbark.h"

#include "node/node.h"
#include "topic/topic.h"

/* ---- Helpers ---- */

/*
 * For a call that SharedMemory answers from the handle alone, without a look at its host (the description of a field),
 * or that sets its results before that look (a group of slots): look at the host first, so that a guest whose host is
 * gone, or came back with other fields, is not answered from the past (spec 3 §2).
 */
#define IB_HOST_THEN(call) (sm_ping(sm) != SM_ERR_OK ? sm_ping(sm) : (call))

/* sm_process_numpy, with its handle kept meanwhile: the function it calls may use the topic, and a call that finds the
 * host gone must not close the handle under the view being processed. */
static sm_err_t process_kept(ib_topic_t* topic, sm_t* sm, const char* field, const sm_numpy_desc_t* desc, sm_process_t process, void* context, void* buffer, size_t size, bool* is_none) {
    ib_topic_borrowed(topic);
    sm_err_t code = sm_process_numpy(sm, field, desc, process, context, buffer, size, is_none);
    ib_topic_released(topic);
    return code;
}

/* ---- Node ---- */

ib_err_t ib_node_load(const char* path, ib_node_t** node) { return ib_node_new_from_file(path, node); }

ib_err_t ib_node_create(const char* name, ib_node_t** node) { return ib_node_new(name, node); }

ib_err_t ib_node_close(ib_node_t* node) {
    ib_node_end(node);
    return IB_OK;
}

/* ---- Topics of a node ---- */

ib_err_t ib_node_host(ib_node_t* node, const char* name, const char* definition_path) { return ib_node_add_host(node, name, definition_path); }

ib_err_t ib_node_guest(ib_node_t* node, const char* name) { return ib_node_add_guest(node, name); }

ib_err_t ib_node_topic(ib_node_t* node, const char* name, ib_topic_t** topic) { return ib_node_find(node, name, topic); }

/* ---- Reading and writing a field ---- */

/* A number is read apart and copied on success only: SharedMemory sets its results before it knows whether the read
 * succeeds, and a failed read leaves the value of the program untouched (D-23). */

ib_err_t ib_read_int(ib_topic_t* topic, const char* field, int64_t* value, bool* is_none) {
    if (!topic || !field || !value || !is_none) return IB_ERR_INVALID_ARGUMENT;

    int64_t read_value = 0;
    bool read_none = false;
    ib_err_t err = IB_OK;

    IB_TOPIC_CALL(topic, err, sm_read_int(sm, field, &read_value, &read_none));
    if (err != IB_OK) return err;

    *value = read_value;
    *is_none = read_none;
    return IB_OK;
}

ib_err_t ib_write_int(ib_topic_t* topic, const char* field, int64_t value) {
    if (!topic || !field) return IB_ERR_INVALID_ARGUMENT;

    ib_err_t err = IB_OK;
    IB_TOPIC_CALL(topic, err, sm_write_int(sm, field, value));
    return err;
}

ib_err_t ib_read_uint(ib_topic_t* topic, const char* field, uint64_t* value, bool* is_none) {
    if (!topic || !field || !value || !is_none) return IB_ERR_INVALID_ARGUMENT;

    uint64_t read_value = 0;
    bool read_none = false;
    ib_err_t err = IB_OK;

    IB_TOPIC_CALL(topic, err, sm_read_uint(sm, field, &read_value, &read_none));
    if (err != IB_OK) return err;

    *value = read_value;
    *is_none = read_none;
    return IB_OK;
}

ib_err_t ib_write_uint(ib_topic_t* topic, const char* field, uint64_t value) {
    if (!topic || !field) return IB_ERR_INVALID_ARGUMENT;

    ib_err_t err = IB_OK;
    IB_TOPIC_CALL(topic, err, sm_write_uint(sm, field, value));
    return err;
}

ib_err_t ib_read_bool(ib_topic_t* topic, const char* field, bool* value, bool* is_none) {
    if (!topic || !field || !value || !is_none) return IB_ERR_INVALID_ARGUMENT;

    bool read_value = false;
    bool read_none = false;
    ib_err_t err = IB_OK;

    IB_TOPIC_CALL(topic, err, sm_read_bool(sm, field, &read_value, &read_none));
    if (err != IB_OK) return err;

    *value = read_value;
    *is_none = read_none;
    return IB_OK;
}

ib_err_t ib_write_bool(ib_topic_t* topic, const char* field, bool value) {
    if (!topic || !field) return IB_ERR_INVALID_ARGUMENT;

    ib_err_t err = IB_OK;
    IB_TOPIC_CALL(topic, err, sm_write_bool(sm, field, value));
    return err;
}

ib_err_t ib_read_float(ib_topic_t* topic, const char* field, double* value, bool* is_none) {
    if (!topic || !field || !value || !is_none) return IB_ERR_INVALID_ARGUMENT;

    double read_value = 0;
    bool read_none = false;
    ib_err_t err = IB_OK;

    IB_TOPIC_CALL(topic, err, sm_read_float(sm, field, &read_value, &read_none));
    if (err != IB_OK) return err;

    *value = read_value;
    *is_none = read_none;
    return IB_OK;
}

ib_err_t ib_write_float(ib_topic_t* topic, const char* field, double value) {
    if (!topic || !field) return IB_ERR_INVALID_ARGUMENT;

    ib_err_t err = IB_OK;
    IB_TOPIC_CALL(topic, err, sm_write_float(sm, field, value));
    return err;
}

/* ---- Buffers: the small results are read apart and copied on success; the buffer is not (D-31) ---- */

ib_err_t ib_read_string(ib_topic_t* topic, const char* field, char* buffer, size_t size, size_t* length, bool* is_none) {
    if (!topic || !field || (!buffer && size > 0) || !length || !is_none) return IB_ERR_INVALID_ARGUMENT;

    size_t read_length = 0;
    bool read_none = false;
    ib_err_t err = IB_OK;

    IB_TOPIC_CALL(topic, err, sm_read_string(sm, field, buffer, size, &read_length, &read_none));

    /* A buffer too small: the length says how much is needed, as in SharedMemory (D-31). */
    if (err == IB_ERR_SHAREDMEMORY && ib_last_sm_error() == SM_ERR_SIZE_OVERFLOW) *length = read_length;
    if (err != IB_OK) return err;

    *length = read_length;
    *is_none = read_none;
    return IB_OK;
}

ib_err_t ib_write_string(ib_topic_t* topic, const char* field, const char* text, size_t length) {
    if (!topic || !field || (!text && length > 0)) return IB_ERR_INVALID_ARGUMENT;

    ib_err_t err = IB_OK;
    IB_TOPIC_CALL(topic, err, sm_write_string(sm, field, text, length));
    return err;
}

ib_err_t ib_read_numpy(ib_topic_t* topic, const char* field, const sm_numpy_desc_t* desc, void* data, size_t size, bool* is_none) {
    if (!topic || !field || !desc || (!data && size > 0) || !is_none) return IB_ERR_INVALID_ARGUMENT;

    bool read_none = false;
    ib_err_t err = IB_OK;

    IB_TOPIC_CALL(topic, err, sm_read_numpy(sm, field, desc, data, size, &read_none));
    if (err != IB_OK) return err;

    *is_none = read_none;
    return IB_OK;
}

ib_err_t ib_write_numpy(ib_topic_t* topic, const char* field, const sm_numpy_desc_t* desc, const void* data, size_t size) {
    if (!topic || !field || !desc || (!data && size > 0)) return IB_ERR_INVALID_ARGUMENT;

    ib_err_t err = IB_OK;
    IB_TOPIC_CALL(topic, err, sm_write_numpy(sm, field, desc, data, size));
    return err;
}

ib_err_t ib_read_list(ib_topic_t* topic, const char* field, const sm_list_desc_t* desc, void* values, uint32_t max_count, uint32_t* count, bool* is_none) {
    if (!topic || !field || !desc || (!values && max_count > 0) || !count || !is_none) return IB_ERR_INVALID_ARGUMENT;

    uint32_t read_count = 0;
    bool read_none = false;
    ib_err_t err = IB_OK;

    IB_TOPIC_CALL(topic, err, sm_read_list(sm, field, desc, values, max_count, &read_count, &read_none));
    if (err != IB_OK) return err;

    *count = read_count;
    *is_none = read_none;
    return IB_OK;
}

ib_err_t ib_write_list(ib_topic_t* topic, const char* field, const sm_list_desc_t* desc, const void* values, uint32_t count) {
    if (!topic || !field || !desc || (!values && count > 0)) return IB_ERR_INVALID_ARGUMENT;

    ib_err_t err = IB_OK;
    IB_TOPIC_CALL(topic, err, sm_write_list(sm, field, desc, values, count));
    return err;
}

ib_err_t ib_update_list(ib_topic_t* topic, const char* field, const sm_list_desc_t* desc, uint32_t first, const void* values, uint32_t count) {
    if (!topic || !field || !desc || (!values && count > 0)) return IB_ERR_INVALID_ARGUMENT;

    ib_err_t err = IB_OK;
    IB_TOPIC_CALL(topic, err, sm_update_list(sm, field, desc, first, values, count));
    return err;
}

ib_err_t ib_read_dict(ib_topic_t* topic, const char* field, uint8_t* buffer, size_t size, size_t* used, bool* is_none) {
    if (!topic || !field || (!buffer && size > 0) || !used || !is_none) return IB_ERR_INVALID_ARGUMENT;

    size_t read_used = 0;
    bool read_none = false;
    ib_err_t err = IB_OK;

    IB_TOPIC_CALL(topic, err, sm_read_dict(sm, field, buffer, size, &read_used, &read_none));

    /* A buffer too small: the size used says how much is needed, as in SharedMemory (D-31). */
    if (err == IB_ERR_SHAREDMEMORY && ib_last_sm_error() == SM_ERR_SIZE_OVERFLOW) *used = read_used;
    if (err != IB_OK) return err;

    *used = read_used;
    *is_none = read_none;
    return IB_OK;
}

ib_err_t ib_write_dict(ib_topic_t* topic, const char* field, const uint8_t* bytes, size_t size) {
    if (!topic || !field || !bytes) return IB_ERR_INVALID_ARGUMENT;

    ib_err_t err = IB_OK;
    IB_TOPIC_CALL(topic, err, sm_write_dict(sm, field, bytes, size));
    return err;
}

ib_err_t ib_read_mixed_list(ib_topic_t* topic, const char* field, uint8_t* buffer, size_t size, size_t* used, bool* is_none) {
    if (!topic || !field || (!buffer && size > 0) || !used || !is_none) return IB_ERR_INVALID_ARGUMENT;

    size_t read_used = 0;
    bool read_none = false;
    ib_err_t err = IB_OK;

    IB_TOPIC_CALL(topic, err, sm_read_mixed_list(sm, field, buffer, size, &read_used, &read_none));

    /* A buffer too small: the size used says how much is needed, as in SharedMemory (D-31). */
    if (err == IB_ERR_SHAREDMEMORY && ib_last_sm_error() == SM_ERR_SIZE_OVERFLOW) *used = read_used;
    if (err != IB_OK) return err;

    *used = read_used;
    *is_none = read_none;
    return IB_OK;
}

ib_err_t ib_write_mixed_list(ib_topic_t* topic, const char* field, const uint8_t* bytes, size_t size) {
    if (!topic || !field || !bytes) return IB_ERR_INVALID_ARGUMENT;

    ib_err_t err = IB_OK;
    IB_TOPIC_CALL(topic, err, sm_write_mixed_list(sm, field, bytes, size));
    return err;
}

ib_err_t ib_read_mixed_tuple(ib_topic_t* topic, const char* field, uint8_t* buffer, size_t size, size_t* used, bool* is_none) {
    if (!topic || !field || (!buffer && size > 0) || !used || !is_none) return IB_ERR_INVALID_ARGUMENT;

    size_t read_used = 0;
    bool read_none = false;
    ib_err_t err = IB_OK;

    IB_TOPIC_CALL(topic, err, sm_read_mixed_tuple(sm, field, buffer, size, &read_used, &read_none));

    /* A buffer too small: the size used says how much is needed, as in SharedMemory (D-31). */
    if (err == IB_ERR_SHAREDMEMORY && ib_last_sm_error() == SM_ERR_SIZE_OVERFLOW) *used = read_used;
    if (err != IB_OK) return err;

    *used = read_used;
    *is_none = read_none;
    return IB_OK;
}

ib_err_t ib_write_mixed_tuple(ib_topic_t* topic, const char* field, const uint8_t* bytes, size_t size) {
    if (!topic || !field || !bytes) return IB_ERR_INVALID_ARGUMENT;

    ib_err_t err = IB_OK;
    IB_TOPIC_CALL(topic, err, sm_write_mixed_tuple(sm, field, bytes, size));
    return err;
}

ib_err_t ib_update_dict(ib_topic_t* topic, const char* field, const uint8_t* bytes, size_t size) {
    if (!topic || !field || !bytes) return IB_ERR_INVALID_ARGUMENT;

    ib_err_t err = IB_OK;
    IB_TOPIC_CALL(topic, err, sm_update_dict(sm, field, bytes, size));
    return err;
}

/* ---- A numpy field without a copy ---- */

ib_err_t ib_borrow_numpy(ib_topic_t* topic, const char* field, const sm_numpy_desc_t* desc, sm_borrow_t* borrow, bool* is_none) {
    if (!topic || !field || !desc || !borrow || !is_none) return IB_ERR_INVALID_ARGUMENT;

    sm_borrow_t read_borrow = {0};
    bool read_none = false;
    ib_err_t err = IB_OK;

    IB_TOPIC_CALL(topic, err, sm_borrow_numpy(sm, field, desc, &read_borrow, &read_none));
    if (err != IB_OK) return err;

    /* A view was given: the topic keeps its handle until ib_release. */
    if (read_borrow.data) ib_topic_borrowed(topic);

    *borrow = read_borrow;
    *is_none = read_none;
    return IB_OK;
}

ib_err_t ib_release(ib_topic_t* topic, const sm_borrow_t* borrow) {
    if (!topic || !borrow) return IB_ERR_INVALID_ARGUMENT;
    if (!borrow->data) return IB_OK; /* nothing was borrowed: nothing to release */

    /* On the handle the view was borrowed from, which the topic kept: never on another one. */
    sm_t* sm = NULL;
    sm_err_t code = ib_topic_use(topic, &sm);
    if (code == SM_ERR_OK) code = sm_release(sm, borrow);

    ib_topic_released(topic);
    return ib_error_from_sm(code);
}

ib_err_t ib_process_numpy(ib_topic_t* topic, const char* field, const sm_numpy_desc_t* desc, sm_process_t process, void* context, void* buffer, size_t size, bool* is_none) {
    if (!topic || !field || !desc || !process || (!buffer && size > 0) || !is_none) return IB_ERR_INVALID_ARGUMENT;

    bool read_none = false;
    ib_err_t err = IB_OK;

    IB_TOPIC_CALL(topic, err, process_kept(topic, sm, field, desc, process, context, buffer, size, &read_none));
    if (err != IB_OK) return err;

    *is_none = read_none;
    return IB_OK;
}

/* ---- Several fields together ---- */

ib_err_t ib_write_group(ib_topic_t* topic, sm_item_t* items, size_t count) {
    if (!topic || !items) return IB_ERR_INVALID_ARGUMENT;

    ib_err_t err = IB_OK;
    IB_TOPIC_CALL(topic, err, sm_write_group(sm, items, count));
    return err;
}

ib_err_t ib_write_all(ib_topic_t* topic, sm_item_t* items, size_t count) {
    if (!topic || !items) return IB_ERR_INVALID_ARGUMENT;

    ib_err_t err = IB_OK;
    IB_TOPIC_CALL(topic, err, sm_write_all(sm, items, count));
    return err;
}

ib_err_t ib_read_group(ib_topic_t* topic, sm_slot_t* slots, size_t count) {
    if (!topic || !slots) return IB_ERR_INVALID_ARGUMENT;

    ib_err_t err = IB_OK;
    IB_TOPIC_CALL(topic, err, IB_HOST_THEN(sm_read_group(sm, slots, count)));
    return err;
}

/* ---- The fields of a topic ---- */

ib_err_t ib_field_name(ib_topic_t* topic, uint16_t index, const char** name) {
    if (!topic || !name) return IB_ERR_INVALID_ARGUMENT;

    const char* read_name = NULL;
    ib_err_t err = IB_OK;

    IB_TOPIC_CALL(topic, err, IB_HOST_THEN(sm_field_name(sm, index, &read_name)));
    if (err != IB_OK) return err;

    *name = read_name;
    return IB_OK;
}

ib_err_t ib_field_kind(ib_topic_t* topic, const char* field, sm_kind_t* kind, sm_type_tag_t* type) {
    if (!topic || !field || !kind) return IB_ERR_INVALID_ARGUMENT;

    sm_kind_t read_kind = 0;
    sm_type_tag_t read_type = 0;
    ib_err_t err = IB_OK;

    IB_TOPIC_CALL(topic, err, IB_HOST_THEN(sm_field_kind(sm, field, &read_kind, &read_type)));
    if (err != IB_OK) return err;

    *kind = read_kind;
    if (type) *type = read_type; /* may be left out, as in SharedMemory */
    return IB_OK;
}

ib_err_t ib_numpy_desc(ib_topic_t* topic, const char* field, sm_numpy_desc_t* out) {
    if (!topic || !field || !out) return IB_ERR_INVALID_ARGUMENT;

    sm_numpy_desc_t read_desc = {0};
    ib_err_t err = IB_OK;

    IB_TOPIC_CALL(topic, err, IB_HOST_THEN(sm_numpy_desc(sm, field, &read_desc)));
    if (err != IB_OK) return err;

    *out = read_desc;
    return IB_OK;
}

ib_err_t ib_list_desc(ib_topic_t* topic, const char* field, sm_list_desc_t* out, uint32_t* capacity) {
    if (!topic || !field || !out || !capacity) return IB_ERR_INVALID_ARGUMENT;

    sm_list_desc_t read_desc = {0};
    uint32_t read_capacity = 0;
    ib_err_t err = IB_OK;

    IB_TOPIC_CALL(topic, err, IB_HOST_THEN(sm_list_desc(sm, field, &read_desc, &read_capacity)));
    if (err != IB_OK) return err;

    *out = read_desc;
    *capacity = read_capacity;
    return IB_OK;
}
