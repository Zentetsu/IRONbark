/*
 * values.c — the values of all the fields of a topic as one block of bytes.
 *
 * Spec: docs/spec/4 - Remote Protocol.md, §8. The block is described in values.h.
 */
#include "values/values.h"

#include <stdlib.h>
#include <string.h>

#include "definition/definition.h"
#include "error/error.h"
#include "vendor/cjson/cJSON.h"

/** What precedes each value in a block: its state and its size. */
#define VALUE_HEADER_SIZE (1 + sizeof(uint32_t))

typedef struct {
    char* name;
    sm_kind_t kind;
    sm_numpy_desc_t numpy; /* for a numpy field */
    sm_list_desc_t list;   /* for a list or tuple with declared elements */
    size_t element_size;   /* of one element of such a list */
    size_t room;           /* the most bytes the value takes in a block */
    uint8_t* value;        /* where the field is read: room bytes, and one more for the zero of a string */

    /* The baseline: what the other side is known to hold. */
    bool is_known; /* false: none */
    size_t known_size;
    uint8_t* known; /* as wide as value: the two change places when the field was read */

    /* During a write: where the value is in the block; NULL when the block has none for this field. */
    const uint8_t* incoming;
    size_t incoming_size;
} field_t;

struct ib_bridge_values {
    field_t* fields;
    size_t count;

    sm_slot_t* slots;
    sm_item_t* items;

    uint8_t* block; /* the block that ib_bridge_values_read and ib_bridge_values_changes give */
    size_t block_room;
};

/* ---- Helpers ---- */

/* The size of one element of a numpy array. */
static size_t item_size(const sm_numpy_desc_t* desc) {
    switch (desc->dtype) {
        case SM_DTYPE_UINT8:
        case SM_DTYPE_INT8:
            return 1;
        case SM_DTYPE_UINT16:
        case SM_DTYPE_INT16:
            return 2;
        case SM_DTYPE_UINT32:
        case SM_DTYPE_INT32:
        case SM_DTYPE_FLOAT32:
            return 4;
        case SM_DTYPE_UINT64:
        case SM_DTYPE_INT64:
        case SM_DTYPE_FLOAT64:
        case SM_DTYPE_COMPLEX64:
            return 8;
        case SM_DTYPE_COMPLEX128:
            return 16;
        case SM_DTYPE_UNICODE:
            return (size_t)desc->dtype_param * 4; /* numpy keeps 4 bytes per character */
        case SM_DTYPE_BYTES:
            return desc->dtype_param;
        default:
            return 0;
    }
}

/* The bytes reserved for a field of variable size: the "max_size" of its definition. */
static size_t max_size_of(const cJSON* definition, size_t index) {
    const cJSON* field = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(definition, "fields"), (int)index);
    const cJSON* max_size = cJSON_GetObjectItemCaseSensitive(field, "max_size");

    return cJSON_IsNumber(max_size) && max_size->valuedouble > 0 ? (size_t)max_size->valuedouble : 0;
}

/* Fill what is known of one field. */
static ib_err_t plan_field(sm_t* sm, const cJSON* definition, size_t index, field_t* field) {
    const char* name = NULL;
    sm_type_tag_t type = 0;
    uint32_t capacity = 0;

    sm_err_t code = sm_field_name(sm, (uint16_t)index, &name);
    if (code == SM_ERR_OK) code = sm_field_kind(sm, name, &field->kind, &type);
    if (code != SM_ERR_OK) return ib_error_refuse(ib_error_from_sm(code), "The fields of a topic can't be read");

    field->name = malloc(strlen(name) + 1);
    if (!field->name) return ib_error_refuse(IB_ERR_NO_MEMORY, "The fields of a topic: not enough memory");
    strcpy(field->name, name);

    switch (field->kind) {
        case SM_KIND_INT:
        case SM_KIND_UINT:
        case SM_KIND_FLOAT:
            field->room = 8;
            break;
        case SM_KIND_BOOL:
            field->room = 1;
            break;
        case SM_KIND_NUMPY:
            code = sm_numpy_desc(sm, name, &field->numpy);
            field->room = item_size(&field->numpy);
            for (uint8_t i = 0; i < field->numpy.ndim; i++) field->room *= (size_t)field->numpy.shape[i];
            break;
        case SM_KIND_LIST:
            code = sm_list_desc(sm, name, &field->list, &capacity);
            field->element_size = field->list.width >= 8 ? field->list.width / 8u : 1;
            field->room = field->element_size * capacity;
            break;
        default: /* a string, a dict, a list or tuple without declared elements */
            field->room = max_size_of(definition, index);
            break;
    }
    if (code != SM_ERR_OK) return ib_error_refuse(ib_error_from_sm(code), "The field '%s' can't be described", name);
    if (field->room == 0) return ib_error_refuse(IB_ERR_SHAREDMEMORY, "The field '%s' has no size", name);

    field->value = malloc(field->room + 1);
    field->known = malloc(field->room + 1);
    if (!field->value || !field->known) return ib_error_refuse(IB_ERR_NO_MEMORY, "The field '%s': not enough memory", name);

    return IB_OK;
}

/* Where a field is read, by sm_read_group. */
static sm_slot_t slot_of(const field_t* field) {
    switch (field->kind) {
        case SM_KIND_INT:
            return sm_slot_int(field->name, (int64_t*)(void*)field->value);
        case SM_KIND_UINT:
            return sm_slot_uint(field->name, (uint64_t*)(void*)field->value);
        case SM_KIND_FLOAT:
            return sm_slot_float(field->name, (double*)(void*)field->value);
        case SM_KIND_BOOL:
            return sm_slot_bool(field->name, (bool*)field->value);
        case SM_KIND_NUMPY:
            return sm_slot_numpy(field->name, &field->numpy, field->value, field->room);
        case SM_KIND_LIST:
            return sm_slot_list(field->name, &field->list, field->value, (uint32_t)(field->room / field->element_size));
        case SM_KIND_STRING:
            return sm_slot_string(field->name, (char*)field->value, field->room + 1);
        case SM_KIND_DICT:
            return sm_slot_dict(field->name, field->value, field->room);
        case SM_KIND_MIXED_LIST:
            return sm_slot_mixed_list(field->name, field->value, field->room);
        default:
            return sm_slot_mixed_tuple(field->name, field->value, field->room);
    }
}

/* The size of the value a slot has read. */
static size_t size_read(const field_t* field, const sm_slot_t* slot) {
    switch (field->kind) {
        case SM_KIND_INT:
        case SM_KIND_UINT:
        case SM_KIND_FLOAT:
        case SM_KIND_BOOL:
        case SM_KIND_NUMPY:
            return field->room;
        case SM_KIND_LIST:
            return slot->used * field->element_size;
        default:
            return slot->used;
    }
}

/* Tell whether every byte is a bool: another byte would be undefined for a program that reads it as one. */
static bool are_bools(const uint8_t* bytes, size_t size) {
    for (size_t i = 0; i < size; i++) {
        if (bytes[i] > 1) return false;
    }
    return true;
}

/* Tell whether a size is one a value of this field may have. */
static bool size_fits(const field_t* field, size_t size) {
    switch (field->kind) {
        case SM_KIND_INT:
        case SM_KIND_UINT:
        case SM_KIND_FLOAT:
        case SM_KIND_BOOL:
        case SM_KIND_NUMPY:
            return size == field->room;
        case SM_KIND_LIST:
            return size <= field->room && size % field->element_size == 0;
        default:
            return size <= field->room;
    }
}

/* What is written in a field, by sm_write_group, from the bytes of a block. */
static sm_item_t item_of(const field_t* field, const uint8_t* bytes, size_t size) {
    int64_t i = 0;
    uint64_t u = 0;
    double f = 0;

    switch (field->kind) {
        case SM_KIND_INT:
            memcpy(&i, bytes, sizeof(i));
            return sm_item_int(field->name, i);
        case SM_KIND_UINT:
            memcpy(&u, bytes, sizeof(u));
            return sm_item_uint(field->name, u);
        case SM_KIND_FLOAT:
            memcpy(&f, bytes, sizeof(f));
            return sm_item_float(field->name, f);
        case SM_KIND_BOOL:
            return sm_item_bool(field->name, bytes[0] != 0);
        case SM_KIND_NUMPY:
            return sm_item_numpy(field->name, &field->numpy, bytes, size);
        case SM_KIND_LIST:
            return sm_item_list(field->name, &field->list, bytes, (uint32_t)(size / field->element_size));
        case SM_KIND_STRING:
            return sm_item_string(field->name, (const char*)bytes, size);
        case SM_KIND_DICT:
            return sm_item_dict(field->name, bytes, size);
        case SM_KIND_MIXED_LIST:
            return sm_item_mixed_list(field->name, bytes, size);
        default:
            return sm_item_mixed_tuple(field->name, bytes, size);
    }
}

/* Read every field where its slot says, all from the same moment. */
static ib_err_t read_fields(ib_bridge_values_t* values, sm_t* sm) {
    for (size_t i = 0; i < values->count; i++) values->slots[i] = slot_of(&values->fields[i]);

    sm_err_t code = sm_read_group(sm, values->slots, values->count);
    if (code != SM_ERR_OK) return ib_error_refuse(ib_error_from_sm(code), "The values of a topic can't be read");

    return IB_OK;
}

/* Start the block with the number of fields; gives where the first field goes. */
static uint8_t* begin_block(ib_bridge_values_t* values) {
    uint32_t count = (uint32_t)values->count;

    memcpy(values->block, &count, sizeof(count));
    return values->block + sizeof(count);
}

/* Put one field in the block: its state, its size, and the value it was read with; gives where the next one goes. */
static uint8_t* put_field(uint8_t* at, const field_t* field, bool has_value, size_t size) {
    uint32_t value_size = (uint32_t)size;

    *at++ = has_value ? 1 : 0;
    memcpy(at, &value_size, sizeof(value_size));
    at += sizeof(value_size);
    memcpy(at, field->value, value_size);
    return at + value_size;
}

/* ---- Internal API ---- */

ib_err_t ib_bridge_values_plan(sm_t* sm, ib_bridge_values_t** values) {
    char* text = NULL;
    size_t length = 0;
    const char* name = NULL;

    ib_err_t err = ib_bridge_definition_of(sm, &text, &length);
    if (err != IB_OK) return err;

    cJSON* definition = cJSON_ParseWithLength(text, length);
    free(text);

    ib_bridge_values_t* result = calloc(1, sizeof(*result));
    if (!definition || !result) {
        cJSON_Delete(definition);
        free(result);
        return ib_error_refuse(IB_ERR_NO_MEMORY, "The fields of a topic: not enough memory");
    }

    /* The fields are counted by asking for them until there is none left. */
    size_t count = 0;
    while (count < UINT16_MAX && sm_field_name(sm, (uint16_t)count, &name) == SM_ERR_OK) count++;

    result->fields = calloc(count ? count : 1, sizeof(*result->fields));
    result->slots = calloc(count ? count : 1, sizeof(*result->slots));
    result->items = calloc(count ? count : 1, sizeof(*result->items));
    if (!result->fields || !result->slots || !result->items) err = ib_error_refuse(IB_ERR_NO_MEMORY, "The fields of a topic: not enough memory");

    result->block_room = sizeof(uint32_t);
    for (size_t i = 0; err == IB_OK && i < count; i++) {
        err = plan_field(sm, definition, i, &result->fields[i]);
        result->count = i + 1; /* also when it failed: what it allocated is freed */
        result->block_room += VALUE_HEADER_SIZE + result->fields[i].room;
    }
    cJSON_Delete(definition);

    if (err == IB_OK) {
        result->block = malloc(result->block_room);
        if (!result->block) err = ib_error_refuse(IB_ERR_NO_MEMORY, "The fields of a topic: not enough memory");
    }
    if (err != IB_OK) {
        ib_bridge_values_free(result);
        return err;
    }

    *values = result;
    return IB_OK;
}

void ib_bridge_values_free(ib_bridge_values_t* values) {
    if (!values) return;

    for (size_t i = 0; values->fields && i < values->count; i++) {
        free(values->fields[i].name);
        free(values->fields[i].value);
        free(values->fields[i].known);
    }
    free(values->fields);
    free(values->slots);
    free(values->items);
    free(values->block);
    free(values);
}

ib_err_t ib_bridge_values_read(ib_bridge_values_t* values, sm_t* sm, const uint8_t** bytes, size_t* size) {
    ib_err_t err = read_fields(values, sm);
    if (err != IB_OK) return err;

    uint8_t* at = begin_block(values);
    for (size_t i = 0; i < values->count; i++) {
        const field_t* field = &values->fields[i];
        bool is_none = values->slots[i].is_none;

        at = put_field(at, field, !is_none, is_none ? 0 : size_read(field, &values->slots[i]));
    }

    *bytes = values->block;
    *size = (size_t)(at - values->block);
    return IB_OK;
}

ib_err_t ib_bridge_values_changes(ib_bridge_values_t* values, sm_t* sm, const uint8_t** bytes, size_t* size, bool* any) {
    ib_err_t err = read_fields(values, sm);
    if (err != IB_OK) return err;

    *any = false;
    uint8_t* at = begin_block(values);
    for (size_t i = 0; i < values->count; i++) {
        field_t* field = &values->fields[i];
        bool has_value = !values->slots[i].is_none;
        size_t value_size = has_value ? size_read(field, &values->slots[i]) : 0;
        bool same = has_value == field->is_known && value_size == field->known_size && memcmp(field->value, field->known, value_size) == 0;
        bool sent = has_value && !same;

        at = put_field(at, field, sent, sent ? value_size : 0);
        if (sent) *any = true;

        uint8_t* read = field->value;
        field->value = field->known;
        field->known = read;
        field->is_known = has_value;
        field->known_size = value_size;
    }

    *bytes = values->block;
    *size = (size_t)(at - values->block);
    return IB_OK;
}

void ib_bridge_values_forget(ib_bridge_values_t* values) {
    for (size_t i = 0; i < values->count; i++) {
        values->fields[i].is_known = false;
        values->fields[i].known_size = 0;
    }
}

/*
 * Write a block. `is_known`: what the baseline holds afterwards for the fields written. true: these values, the other
 * side has them. false: nothing, so that the next changes carry what the shared memory holds for them then.
 */
static ib_err_t write_block(ib_bridge_values_t* values, sm_t* sm, const uint8_t* bytes, size_t size, bool is_known) {
    const uint8_t* at = bytes;
    const uint8_t* end = bytes + size;
    uint32_t count = 0;
    size_t item_count = 0;

    /* The whole block is checked before anything is written. */
    if (size < sizeof(count)) return ib_error_refuse(IB_ERR_INVALID_ARGUMENT, "A block of values is cut short");
    memcpy(&count, at, sizeof(count));
    at += sizeof(count);
    if (count != values->count) return ib_error_refuse(IB_ERR_INVALID_ARGUMENT, "A block of values has %u fields, the topic has %zu", count, values->count);

    for (size_t i = 0; i < values->count; i++) {
        field_t* field = &values->fields[i];
        uint32_t value_size = 0;

        field->incoming = NULL;

        if ((size_t)(end - at) < VALUE_HEADER_SIZE) return ib_error_refuse(IB_ERR_INVALID_ARGUMENT, "A block of values is cut short at the field '%s'", field->name);
        uint8_t state = *at++;
        memcpy(&value_size, at, sizeof(value_size));
        at += sizeof(value_size);

        if (state > 1 || (state == 0 && value_size != 0)) return ib_error_refuse(IB_ERR_INVALID_ARGUMENT, "A block of values has a wrong state for the field '%s'", field->name);
        if (state == 0) continue;

        if ((size_t)(end - at) < value_size) return ib_error_refuse(IB_ERR_INVALID_ARGUMENT, "A block of values is cut short in the field '%s'", field->name);
        if (!size_fits(field, value_size)) return ib_error_refuse(IB_ERR_INVALID_ARGUMENT, "A block of values has %u bytes for the field '%s'", value_size, field->name);

        if ((field->kind == SM_KIND_BOOL || (field->kind == SM_KIND_LIST && field->list.type == SM_TYPE_BOOL)) && !are_bools(at, value_size))
            return ib_error_refuse(IB_ERR_INVALID_ARGUMENT, "A block of values has a wrong bool for the field '%s'", field->name);

        values->items[item_count++] = item_of(field, at, value_size);
        field->incoming = at;
        field->incoming_size = value_size;
        at += value_size;
    }
    if (at != end) return ib_error_refuse(IB_ERR_INVALID_ARGUMENT, "A block of values has %zu bytes too many", (size_t)(end - at));

    if (item_count == 0) return IB_OK;

    sm_err_t code = sm_write_group(sm, values->items, item_count);
    if (code != SM_ERR_OK) return ib_error_refuse(ib_error_from_sm(code), "The values of a topic can't be written");

    for (size_t i = 0; i < values->count; i++) {
        field_t* field = &values->fields[i];
        if (!field->incoming) continue;

        if (is_known) memcpy(field->known, field->incoming, field->incoming_size);
        field->is_known = is_known;
        field->known_size = is_known ? field->incoming_size : 0;
    }

    return IB_OK;
}

ib_err_t ib_bridge_values_write(ib_bridge_values_t* values, sm_t* sm, const uint8_t* bytes, size_t size) { return write_block(values, sm, bytes, size, true); }

ib_err_t ib_bridge_values_write_to_confirm(ib_bridge_values_t* values, sm_t* sm, const uint8_t* bytes, size_t size) { return write_block(values, sm, bytes, size, false); }
