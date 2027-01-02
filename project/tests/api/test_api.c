/*
 * test_api.c — the public functions that read, write and describe the fields of a topic, for every type.
 *
 * Spec: docs/spec/6 - C API.md, §7; docs/spec/3 - Connection Policy.md; docs/spec/5 - Error Definition.md; D-31.
 * Plan: docs/TEST_PLAN.md §5, API-01 to API-35.
 * One Unity test program per module; its exit code is the number of failed tests.
 *
 * Only the public header is used. The host and the guest are in two nodes of this process. Each test has a topic name
 * of its own, with the number of the process in it. No test starts the cleanup utility of SharedMemory.
 */

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "ironbark/ironbark.h"
#include "unity.h"

#define COUNT_OF(array) (sizeof(array) / sizeof((array)[0]))

/* One field of each type, each with a default (a numpy array starts as zeros). */
#define ALL_FIELDS                                                                                                                            \
    "{ \"name\": \"u\", \"type\": \"int\", \"width\": 16, \"signed\": false, \"default\": 5 },"                                               \
    "{ \"name\": \"on\", \"type\": \"bool\", \"default\": true },"                                                                            \
    "{ \"name\": \"x\", \"type\": \"float\", \"width\": 32, \"default\": 1.5 },"                                                              \
    "{ \"name\": \"label\", \"type\": \"string\", \"max_size\": 16, \"default\": \"idle\" },"                                                 \
    "{ \"name\": \"img\", \"type\": \"numpy\", \"shape\": [2, 3], \"dtype\": \"uint8\" },"                                                    \
    "{ \"name\": \"list\", \"type\": \"list\", \"elements\": { \"type\": \"int\", \"width\": 16 }, \"max_length\": 4, \"default\": [1, 2] }," \
    "{ \"name\": \"pair\", \"type\": \"tuple\", \"elements\": { \"type\": \"float\" }, \"length\": 2, \"default\": [0.5, 0.25] },"            \
    "{ \"name\": \"dict\", \"type\": \"dict\", \"max_size\": 64, \"default\": { \"a\": 1 } },"                                                \
    "{ \"name\": \"mlist\", \"type\": \"list\", \"max_size\": 64, \"default\": [1, \"a\"] },"                                                 \
    "{ \"name\": \"mtuple\", \"type\": \"tuple\", \"max_size\": 64, \"default\": [true] }"

/* The same without defaults: every field but the numpy array holds none until it is written. */
#define NONE_FIELDS                                                                                                      \
    "{ \"name\": \"u\", \"type\": \"int\", \"width\": 16, \"signed\": false },"                                          \
    "{ \"name\": \"on\", \"type\": \"bool\" },"                                                                          \
    "{ \"name\": \"x\", \"type\": \"float\", \"width\": 32 },"                                                           \
    "{ \"name\": \"label\", \"type\": \"string\", \"max_size\": 16 },"                                                   \
    "{ \"name\": \"img\", \"type\": \"numpy\", \"shape\": [2, 3], \"dtype\": \"uint8\" },"                               \
    "{ \"name\": \"list\", \"type\": \"list\", \"elements\": { \"type\": \"int\", \"width\": 16 }, \"max_length\": 4 }," \
    "{ \"name\": \"pair\", \"type\": \"tuple\", \"elements\": { \"type\": \"float\" }, \"length\": 2 },"                 \
    "{ \"name\": \"dict\", \"type\": \"dict\", \"max_size\": 64 },"                                                      \
    "{ \"name\": \"mlist\", \"type\": \"list\", \"max_size\": 64 },"                                                     \
    "{ \"name\": \"mtuple\", \"type\": \"tuple\", \"max_size\": 64 }"

/* What a host may come back with: another first field, and three fields that keep their name with another type or shape. */
#define OTHER_FIELDS                                                                      \
    "{ \"name\": \"count\", \"type\": \"int\", \"default\": 3 },"                         \
    "{ \"name\": \"label\", \"type\": \"bool\", \"default\": true },"                     \
    "{ \"name\": \"img\", \"type\": \"numpy\", \"shape\": [4], \"dtype\": \"float32\" }," \
    "{ \"name\": \"list\", \"type\": \"list\", \"elements\": { \"type\": \"float\", \"width\": 64 }, \"max_length\": 8 }"

static const sm_numpy_desc_t IMG = {.dtype = SM_DTYPE_UINT8, .ndim = 2, .shape = {2, 3}};
static const sm_list_desc_t LIST = {.type = SM_TYPE_INT, .width = 16, .is_signed = true};
static const sm_list_desc_t PAIR = {.type = SM_TYPE_FLOAT, .width = 64, .is_signed = false};

static const uint8_t PIXELS[6] = {1, 2, 3, 4, 5, 6};
static const uint8_t OTHER_PIXELS[6] = {60, 50, 40, 30, 20, 10};

static char folder[PATH_MAX];
static char definition_path[PATH_MAX + 16];
static char topic_name[32];
static int test_number = 0;

static ib_node_t* host_node = NULL;
static ib_node_t* guest_node = NULL;
static ib_topic_t* host = NULL;
static ib_topic_t* guest = NULL;

/* ---- Helpers ---- */

static void no_warning(sm_err_t code, const char* message, void* user_data) {
    (void)code;
    (void)message;
    (void)user_data;
}

void setUp(void) {
    char made[] = "/tmp/ib_test_api_XXXXXX";

    setenv("SM_CLEANUP_PATH", "", 1);
    sm_set_warning_handler(no_warning, NULL);

    TEST_ASSERT_NOT_NULL(mkdtemp(made));
    TEST_ASSERT_NOT_NULL(realpath(made, folder));

    snprintf(definition_path, sizeof(definition_path), "%s/topic.json", folder);
    snprintf(topic_name, sizeof(topic_name), "iba%d_%d", (int)getpid() % 100000, ++test_number);
    host_node = NULL;
    guest_node = NULL;
    host = NULL;
    guest = NULL;
}

void tearDown(void) {
    char command[PATH_MAX + 32];

    ib_node_close(guest_node);
    ib_node_close(host_node);

    snprintf(command, sizeof(command), "rm -rf '%s'", folder);
    TEST_ASSERT_EQUAL_INT(0, system(command));
}

static void write_definition(const char* fields) {
    FILE* file = fopen(definition_path, "w");
    TEST_ASSERT_NOT_NULL_MESSAGE(file, definition_path);
    fprintf(file, "{ \"version\": 2, \"name\": \"%s\", \"fields\": [%s] }", topic_name, fields);
    fclose(file);
}

static void start_host(const char* fields) {
    write_definition(fields);
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_create("host", &host_node));
    TEST_ASSERT_EQUAL_HEX_MESSAGE(IB_OK, ib_node_host(host_node, topic_name, definition_path), ib_last_error_message());
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_topic(host_node, topic_name, &host));
}

static void stop_host(void) {
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_close(host_node));
    host_node = NULL;
    host = NULL;
}

static void start_guest(void) {
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_create("guest", &guest_node));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_guest(guest_node, topic_name));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_topic(guest_node, topic_name, &guest));
}

static void start_both(const char* fields) {
    start_host(fields);
    start_guest();
}

static bool is_available(ib_topic_t* topic) {
    bool available = false;

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_topic_available(topic, &available));
    return available;
}

/* Check that a call was refused by SharedMemory, with this code behind. */
static void expect_sm(sm_err_t expected, ib_err_t err, const char* why) {
    TEST_ASSERT_EQUAL_HEX_MESSAGE(IB_ERR_SHAREDMEMORY, err, why);
    TEST_ASSERT_EQUAL_HEX_MESSAGE(expected, ib_last_sm_error(), why);
}

/* Encode a dict with one pair, a text key and an int; gives its size. */
static size_t encode_dict(uint8_t* bytes, size_t size, const char* key, int64_t value) {
    sm_writer_t writer;
    size_t used = 0;

    sm_writer_begin(&writer, bytes, size, SM_TYPE_DICT, 1);
    sm_put_string(&writer, key, strlen(key));
    sm_put_int(&writer, SM_DTYPE_INT64, value);
    TEST_ASSERT_EQUAL_HEX(SM_ERR_OK, sm_writer_end(&writer, &used));
    return used;
}

/* Encode a list or a tuple of three elements of different types: an int, none, a text. */
static size_t encode_mixed(uint8_t* bytes, size_t size, sm_type_tag_t type, int64_t value) {
    sm_writer_t writer;
    size_t used = 0;

    sm_writer_begin(&writer, bytes, size, type, 3);
    sm_put_int(&writer, SM_DTYPE_INT64, value);
    sm_put_none(&writer);
    sm_put_string(&writer, "end", 3);
    TEST_ASSERT_EQUAL_HEX(SM_ERR_OK, sm_writer_end(&writer, &used));
    return used;
}

/* Read the int that a text key has in a field "dict"; the number of pairs is given too. */
static int64_t dict_value(ib_topic_t* topic, const char* key, uint32_t* pairs) {
    uint8_t bytes[64];
    size_t used = 0;
    bool is_none = true;
    sm_cursor_t cursor;
    sm_element_t element;
    bool done = false;
    int64_t found = INT64_MIN;

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_dict(topic, "dict", bytes, sizeof(bytes), &used, &is_none));
    TEST_ASSERT_FALSE(is_none);
    TEST_ASSERT_EQUAL_HEX(SM_ERR_OK, sm_cursor_begin(&cursor, bytes, used, SM_TYPE_DICT, pairs));

    for (uint32_t i = 0; i < *pairs; i++) {
        TEST_ASSERT_EQUAL_HEX(SM_ERR_OK, sm_cursor_next(&cursor, &element, &done));
        bool wanted = element.size == strlen(key) && memcmp(element.bytes, key, element.size) == 0;
        TEST_ASSERT_EQUAL_HEX(SM_ERR_OK, sm_cursor_next(&cursor, &element, &done));
        if (wanted) found = element.value.i;
    }
    return found;
}

static void expect_label(ib_topic_t* topic, const char* expected) {
    char text[16] = "?";
    size_t length = 99;
    bool is_none = true;

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_string(topic, "label", text, sizeof(text), &length, &is_none));
    TEST_ASSERT_FALSE(is_none);
    TEST_ASSERT_EQUAL_STRING(expected, text);
    TEST_ASSERT_EQUAL_size_t(strlen(expected), length);
}

static void expect_pixels(ib_topic_t* topic, const uint8_t* expected) {
    uint8_t pixels[6] = {0};
    bool is_none = true;

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_numpy(topic, "img", &IMG, pixels, sizeof(pixels), &is_none));
    TEST_ASSERT_FALSE(is_none);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected, pixels, 6);
}

static void expect_list(ib_topic_t* topic, const int16_t* expected, uint32_t expected_count) {
    int16_t values[4] = {0};
    uint32_t count = 99;
    bool is_none = true;

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_list(topic, "list", &LIST, values, 4, &count, &is_none));
    TEST_ASSERT_FALSE(is_none);
    TEST_ASSERT_EQUAL_UINT32(expected_count, count);
    if (count > 0) TEST_ASSERT_EQUAL_INT16_ARRAY(expected, values, count);
}

/* The function given to ib_process_numpy: it keeps what it saw. `writer`, if any, is written during the first call. */
typedef struct {
    int calls;
    uint8_t seen[6];
    ib_topic_t* writer;
} process_t;

static void keep_pixels(const void* data, size_t size, void* context) {
    process_t* process = context;

    process->calls++;
    if (size == sizeof(process->seen)) memcpy(process->seen, data, size);
    if (process->calls == 1 && process->writer) ib_write_numpy(process->writer, "img", &IMG, OTHER_PIXELS, 6);
}

/* ---- Every call, as a table: used where all of them must answer the same ---- */

static ib_err_t read_uint(ib_topic_t* topic) {
    uint64_t value;
    bool is_none;
    return ib_read_uint(topic, "u", &value, &is_none);
}

static ib_err_t read_bool(ib_topic_t* topic) {
    bool value;
    bool is_none;
    return ib_read_bool(topic, "on", &value, &is_none);
}

static ib_err_t read_float(ib_topic_t* topic) {
    double value;
    bool is_none;
    return ib_read_float(topic, "x", &value, &is_none);
}

static ib_err_t read_string(ib_topic_t* topic) {
    char text[16];
    size_t length;
    bool is_none;
    return ib_read_string(topic, "label", text, sizeof(text), &length, &is_none);
}

static ib_err_t read_numpy(ib_topic_t* topic) {
    uint8_t pixels[6];
    bool is_none;
    return ib_read_numpy(topic, "img", &IMG, pixels, sizeof(pixels), &is_none);
}

static ib_err_t read_list(ib_topic_t* topic) {
    int16_t values[4];
    uint32_t count;
    bool is_none;
    return ib_read_list(topic, "list", &LIST, values, 4, &count, &is_none);
}

static ib_err_t read_dict(ib_topic_t* topic) {
    uint8_t bytes[64];
    size_t used;
    bool is_none;
    return ib_read_dict(topic, "dict", bytes, sizeof(bytes), &used, &is_none);
}

static ib_err_t read_mixed_list(ib_topic_t* topic) {
    uint8_t bytes[64];
    size_t used;
    bool is_none;
    return ib_read_mixed_list(topic, "mlist", bytes, sizeof(bytes), &used, &is_none);
}

static ib_err_t read_mixed_tuple(ib_topic_t* topic) {
    uint8_t bytes[64];
    size_t used;
    bool is_none;
    return ib_read_mixed_tuple(topic, "mtuple", bytes, sizeof(bytes), &used, &is_none);
}

static ib_err_t borrow_numpy(ib_topic_t* topic) {
    sm_borrow_t borrow;
    bool is_none;
    ib_err_t err = ib_borrow_numpy(topic, "img", &IMG, &borrow, &is_none);
    return err == IB_OK ? ib_release(topic, &borrow) : err;
}

static ib_err_t process_numpy(ib_topic_t* topic) {
    process_t process = {0};
    uint8_t copy[6];
    bool is_none;
    return ib_process_numpy(topic, "img", &IMG, keep_pixels, &process, copy, sizeof(copy), &is_none);
}

static ib_err_t read_group(ib_topic_t* topic) {
    uint64_t value;
    char text[16];
    sm_slot_t slots[] = {sm_slot_uint("u", &value), sm_slot_string("label", text, sizeof(text))};
    return ib_read_group(topic, slots, 2);
}

static ib_err_t write_uint(ib_topic_t* topic) { return ib_write_uint(topic, "u", 77); }

static ib_err_t write_bool(ib_topic_t* topic) { return ib_write_bool(topic, "on", false); }

static ib_err_t write_float(ib_topic_t* topic) { return ib_write_float(topic, "x", 7.5); }

static ib_err_t write_string(ib_topic_t* topic) { return ib_write_string(topic, "label", "late", 4); }

static ib_err_t write_numpy(ib_topic_t* topic) { return ib_write_numpy(topic, "img", &IMG, PIXELS, 6); }

static ib_err_t write_list(ib_topic_t* topic) {
    const int16_t values[] = {7, 7, 7};
    return ib_write_list(topic, "list", &LIST, values, 3);
}

static ib_err_t update_list(ib_topic_t* topic) {
    const int16_t value = 7;
    return ib_update_list(topic, "list", &LIST, 0, &value, 1);
}

static ib_err_t write_dict(ib_topic_t* topic) {
    uint8_t bytes[64];
    size_t size = encode_dict(bytes, sizeof(bytes), "w", 7);
    return ib_write_dict(topic, "dict", bytes, size);
}

static ib_err_t update_dict(ib_topic_t* topic) {
    uint8_t bytes[64];
    size_t size = encode_dict(bytes, sizeof(bytes), "n", 7);
    return ib_update_dict(topic, "dict", bytes, size);
}

static ib_err_t write_mixed_list(ib_topic_t* topic) {
    uint8_t bytes[64];
    size_t size = encode_mixed(bytes, sizeof(bytes), SM_TYPE_LIST, 7);
    return ib_write_mixed_list(topic, "mlist", bytes, size);
}

static ib_err_t write_mixed_tuple(ib_topic_t* topic) {
    uint8_t bytes[64];
    size_t size = encode_mixed(bytes, sizeof(bytes), SM_TYPE_TUPLE, 7);
    return ib_write_mixed_tuple(topic, "mtuple", bytes, size);
}

static ib_err_t write_group(ib_topic_t* topic) {
    sm_item_t items[] = {sm_item_uint("u", 77), sm_item_string("label", "late", 4)};
    return ib_write_group(topic, items, 2);
}

/* A value for every field of ALL_FIELDS; the encoded ones are put in `dict`, `list` and `tuple`, of 64 bytes each. */
#define ITEM_COUNT 10
static void all_items(sm_item_t items[ITEM_COUNT], uint8_t* dict, uint8_t* list, uint8_t* tuple) {
    static const int16_t VALUES[] = {7, 8, 9};
    static const double NUMBERS[] = {7.5, -7.5};

    items[0] = sm_item_uint("u", 700);
    items[1] = sm_item_bool("on", false);
    items[2] = sm_item_float("x", 7.25);
    items[3] = sm_item_string("label", "group", 5);
    items[4] = sm_item_numpy("img", &IMG, PIXELS, 6);
    items[5] = sm_item_list("list", &LIST, VALUES, 3);
    items[6] = sm_item_list("pair", &PAIR, NUMBERS, 2);
    items[7] = sm_item_dict("dict", dict, encode_dict(dict, 64, "g", 70));
    items[8] = sm_item_mixed_list("mlist", list, encode_mixed(list, 64, SM_TYPE_LIST, 71));
    items[9] = sm_item_mixed_tuple("mtuple", tuple, encode_mixed(tuple, 64, SM_TYPE_TUPLE, 72));
}

static ib_err_t write_all(ib_topic_t* topic) {
    sm_item_t items[ITEM_COUNT];
    uint8_t dict[64];
    uint8_t list[64];
    uint8_t tuple[64];

    all_items(items, dict, list, tuple);
    return ib_write_all(topic, items, ITEM_COUNT);
}

typedef struct {
    const char* name;
    ib_err_t (*call)(ib_topic_t* topic);
} call_t;

static const call_t READS[] = {
    {"ib_read_uint", read_uint},         {"ib_read_bool", read_bool},   {"ib_read_float", read_float},           {"ib_read_string", read_string},           {"ib_read_numpy", read_numpy},
    {"ib_read_list", read_list},         {"ib_read_dict", read_dict},   {"ib_read_mixed_list", read_mixed_list}, {"ib_read_mixed_tuple", read_mixed_tuple}, {"ib_borrow_numpy", borrow_numpy},
    {"ib_process_numpy", process_numpy}, {"ib_read_group", read_group},
};

static const call_t WRITES[] = {
    {"ib_write_uint", write_uint},
    {"ib_write_bool", write_bool},
    {"ib_write_float", write_float},
    {"ib_write_string", write_string},
    {"ib_write_numpy", write_numpy},
    {"ib_write_list", write_list},
    {"ib_update_list", update_list},
    {"ib_write_dict", write_dict},
    {"ib_update_dict", update_dict},
    {"ib_write_mixed_list", write_mixed_list},
    {"ib_write_mixed_tuple", write_mixed_tuple},
    {"ib_write_group", write_group},
    {"ib_write_all", write_all},
};

/* ---- One field, every type: what one side writes, the other reads ---- */

/* API-01: uint, bool and float: the defaults, then host to guest and guest to host. */
static void test_numbers(void) {
    uint64_t u = 0;
    bool on = false;
    double x = 0;
    bool is_none = true;

    start_both(ALL_FIELDS);

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_uint(guest, "u", &u, &is_none));
    TEST_ASSERT_EQUAL_UINT64(5, u);
    TEST_ASSERT_FALSE(is_none);
    is_none = true;
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_bool(guest, "on", &on, &is_none));
    TEST_ASSERT_TRUE(on);
    TEST_ASSERT_FALSE(is_none);
    is_none = true;
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_float(guest, "x", &x, &is_none));
    TEST_ASSERT_TRUE(x == 1.5);
    TEST_ASSERT_FALSE(is_none);

    ib_topic_t* sides[] = {host, guest};
    const uint64_t uints[] = {65535, 0};
    const bool bools[] = {false, true};
    const double floats[] = {-2.25, 1024.5};
    for (int i = 0; i < 2; i++) {
        ib_topic_t* writer = sides[i];
        ib_topic_t* reader = sides[1 - i];

        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_uint(writer, "u", uints[i]));
        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_bool(writer, "on", bools[i]));
        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_float(writer, "x", floats[i]));

        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_uint(reader, "u", &u, &is_none));
        TEST_ASSERT_EQUAL_UINT64(uints[i], u);
        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_bool(reader, "on", &on, &is_none));
        TEST_ASSERT_TRUE(on == bools[i]);
        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_float(reader, "x", &x, &is_none));
        TEST_ASSERT_TRUE(x == floats[i]);
    }
}

/* API-02: a string: the default, both directions, the empty text, the longest text that fits. */
static void test_a_string(void) {
    start_both(ALL_FIELDS);
    expect_label(guest, "idle");

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_string(host, "label", "moving", 6));
    expect_label(guest, "moving");
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_string(guest, "label", "", 0));
    expect_label(host, "");
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_string(guest, "label", "123456789012", 12)); /* 4 bytes of length + 12 = 16 */
    expect_label(host, "123456789012");
}

/* API-03: a numpy array with a copy: zeros at first, then both directions. */
static void test_a_numpy_array(void) {
    const uint8_t zeros[6] = {0};

    start_both(ALL_FIELDS);
    expect_pixels(guest, zeros);

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_numpy(host, "img", &IMG, PIXELS, 6));
    expect_pixels(guest, PIXELS);
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_numpy(guest, "img", &IMG, OTHER_PIXELS, 6));
    expect_pixels(host, OTHER_PIXELS);
}

/* API-04: a list with declared elements: the default, both directions, an empty list, a full one. */
static void test_a_list(void) {
    const int16_t first[] = {1, 2};
    const int16_t full[] = {-1, 300, -32768, 32767};

    start_both(ALL_FIELDS);
    expect_list(guest, first, 2);

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_list(host, "list", &LIST, full, 4));
    expect_list(guest, full, 4);
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_list(guest, "list", &LIST, full, 0));
    expect_list(host, full, 0);
}

/* API-05: a tuple with declared elements: the default, both directions; another length is refused. */
static void test_a_tuple(void) {
    const double sent[2][2] = {{3.5, -4.5}, {1e10, 0.125}};
    double values[2] = {0};
    uint32_t count = 0;
    bool is_none = true;

    start_both(ALL_FIELDS);
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_list(guest, "pair", &PAIR, values, 2, &count, &is_none));
    TEST_ASSERT_TRUE(values[0] == 0.5 && values[1] == 0.25);
    TEST_ASSERT_EQUAL_UINT32(2, count);
    TEST_ASSERT_FALSE(is_none);

    ib_topic_t* sides[] = {host, guest};
    for (int i = 0; i < 2; i++) {
        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_list(sides[i], "pair", &PAIR, sent[i], 2));
        expect_sm(SM_ERR_SHAPE_MISMATCH, ib_write_list(sides[i], "pair", &PAIR, sent[1 - i], 1), "a tuple keeps its length");
        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_list(sides[1 - i], "pair", &PAIR, values, 2, &count, &is_none));
        TEST_ASSERT_TRUE(values[0] == sent[i][0] && values[1] == sent[i][1]);
    }
}

/* API-06: ib_update_list changes the elements given and no other, from both sides; past the end it is refused. */
static void test_a_part_of_a_list(void) {
    const int16_t start[] = {10, 20, 30};
    const int16_t part[] = {21, 31};
    const int16_t after_host[] = {10, 21, 31};
    const int16_t after_guest[] = {21, 21, 31};
    const double half = 9.5;
    double values[2] = {0};
    uint32_t count = 0;
    bool is_none = true;

    start_both(ALL_FIELDS);
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_list(host, "list", &LIST, start, 3));

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_update_list(host, "list", &LIST, 1, part, 2));
    expect_list(guest, after_host, 3);
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_update_list(guest, "list", &LIST, 0, part, 1));
    expect_list(host, after_guest, 3);

    expect_sm(SM_ERR_SIZE_OVERFLOW, ib_update_list(guest, "list", &LIST, 2, part, 2), "the list has 3 elements: its length does not change");
    expect_list(host, after_guest, 3);

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_update_list(guest, "pair", &PAIR, 1, &half, 1));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_list(host, "pair", &PAIR, values, 2, &count, &is_none));
    TEST_ASSERT_TRUE(values[0] == 0.5 && values[1] == 9.5);
}

/* API-07: a dict: the default, both directions, and ib_update_dict, which keeps the other keys. */
static void test_a_dict(void) {
    uint8_t bytes[64];
    uint32_t pairs = 0;

    start_both(ALL_FIELDS);
    TEST_ASSERT_EQUAL_INT64(1, dict_value(guest, "a", &pairs));
    TEST_ASSERT_EQUAL_UINT32(1, pairs);

    ib_topic_t* sides[] = {host, guest};
    for (int i = 0; i < 2; i++) {
        ib_topic_t* writer = sides[i];
        ib_topic_t* reader = sides[1 - i];

        size_t size = encode_dict(bytes, sizeof(bytes), "gain", 10 + i);
        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_dict(writer, "dict", bytes, size));
        TEST_ASSERT_EQUAL_INT64(10 + i, dict_value(reader, "gain", &pairs));
        TEST_ASSERT_EQUAL_UINT32_MESSAGE(1, pairs, "a write replaces the whole dict");

        size = encode_dict(bytes, sizeof(bytes), "mode", 20 + i);
        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_update_dict(writer, "dict", bytes, size));
        size = encode_dict(bytes, sizeof(bytes), "gain", 30 + i);
        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_update_dict(writer, "dict", bytes, size));
        TEST_ASSERT_EQUAL_INT64(20 + i, dict_value(reader, "mode", &pairs));
        TEST_ASSERT_EQUAL_INT64(30 + i, dict_value(reader, "gain", &pairs));
        TEST_ASSERT_EQUAL_UINT32(2, pairs);
    }
}

/* API-08: a list and a tuple without elements: both directions, byte for byte; the one is not read as the other. */
static void test_mixed_values(void) {
    uint8_t sent[64];
    uint8_t received[64];
    size_t used = 0;
    bool is_none = true;

    start_both(ALL_FIELDS);

    ib_topic_t* sides[] = {host, guest};
    for (int i = 0; i < 2; i++) {
        size_t size = encode_mixed(sent, sizeof(sent), SM_TYPE_LIST, 100 + i);
        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_mixed_list(sides[i], "mlist", sent, size));
        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_mixed_list(sides[1 - i], "mlist", received, sizeof(received), &used, &is_none));
        TEST_ASSERT_FALSE(is_none);
        TEST_ASSERT_EQUAL_size_t(size, used);
        TEST_ASSERT_EQUAL_MEMORY(sent, received, size);

        size = encode_mixed(sent, sizeof(sent), SM_TYPE_TUPLE, 200 + i);
        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_mixed_tuple(sides[i], "mtuple", sent, size));
        is_none = true;
        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_mixed_tuple(sides[1 - i], "mtuple", received, sizeof(received), &used, &is_none));
        TEST_ASSERT_FALSE(is_none);
        TEST_ASSERT_EQUAL_size_t(size, used);
        TEST_ASSERT_EQUAL_MEMORY(sent, received, size);

        expect_sm(SM_ERR_TYPE_MISMATCH, ib_read_mixed_list(sides[i], "mtuple", received, sizeof(received), &used, &is_none), "a tuple is not a list");
        expect_sm(SM_ERR_TYPE_MISMATCH, ib_write_mixed_tuple(sides[i], "mlist", sent, size), "a list is not a tuple");
    }
}

/* API-09: a field never written holds none, for every type but numpy; the first write ends it. */
static void test_none(void) {
    start_both(NONE_FIELDS);

    ib_topic_t* sides[] = {host, guest};
    for (int i = 0; i < 2; i++) {
        uint64_t u;
        bool on;
        double x;
        char text[16] = "?";
        size_t used = 99;
        int16_t values[4];
        double numbers[2];
        uint32_t count = 99;
        uint8_t bytes[64];
        bool none[8] = {false};

        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_uint(sides[i], "u", &u, &none[0]));
        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_bool(sides[i], "on", &on, &none[1]));
        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_float(sides[i], "x", &x, &none[2]));
        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_string(sides[i], "label", text, sizeof(text), &used, &none[3]));
        TEST_ASSERT_EQUAL_STRING_MESSAGE("", text, "none in a string is the empty text, as sm_read_string");
        TEST_ASSERT_EQUAL_size_t(0, used);
        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_list(sides[i], "list", &LIST, values, 4, &count, &none[4]));
        TEST_ASSERT_EQUAL_UINT32(0, count);
        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_list(sides[i], "pair", &PAIR, numbers, 2, &count, &none[5]));
        used = 99;
        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_dict(sides[i], "dict", bytes, sizeof(bytes), &used, &none[6]));
        TEST_ASSERT_EQUAL_size_t(0, used);
        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_mixed_list(sides[i], "mlist", bytes, sizeof(bytes), &used, &none[7]));
        for (size_t n = 0; n < COUNT_OF(none); n++) TEST_ASSERT_TRUE_MESSAGE(none[n], "a field never written holds none");

        bool tuple_none = false;
        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_mixed_tuple(sides[i], "mtuple", bytes, sizeof(bytes), &used, &tuple_none));
        TEST_ASSERT_TRUE(tuple_none);

        bool array_none = true;
        uint8_t pixels[6];
        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_numpy(sides[i], "img", &IMG, pixels, sizeof(pixels), &array_none));
        TEST_ASSERT_FALSE_MESSAGE(array_none, "a numpy array is never none");
    }

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_string(guest, "label", "x", 1));
    expect_label(host, "x");
}

/* ---- Refusals on a connected topic ---- */

/* API-10: an unknown field is IB_ERR_UNKNOWN_FIELD for every function, on a host and on a guest, which stay connected. */
static void test_an_unknown_field(void) {
    uint8_t bytes[64];

    start_both(ALL_FIELDS);
    size_t size = encode_dict(bytes, sizeof(bytes), "k", 1);

    ib_topic_t* sides[] = {host, guest};
    for (int i = 0; i < 2; i++) {
        ib_topic_t* topic = sides[i];
        uint64_t u = 0;
        bool on = false;
        double x = 0;
        size_t used = 0;
        uint32_t count = 0;
        bool is_none = false;
        char text[16];
        int16_t values[4] = {0};
        sm_borrow_t borrow;
        process_t process = {0};
        sm_kind_t kind;
        sm_type_tag_t type;
        sm_numpy_desc_t numpy;
        sm_list_desc_t list;

        TEST_ASSERT_EQUAL_HEX(IB_ERR_UNKNOWN_FIELD, ib_read_uint(topic, "no", &u, &is_none));
        TEST_ASSERT_EQUAL_HEX(IB_ERR_UNKNOWN_FIELD, ib_write_uint(topic, "no", 1));
        TEST_ASSERT_EQUAL_HEX(IB_ERR_UNKNOWN_FIELD, ib_read_bool(topic, "no", &on, &is_none));
        TEST_ASSERT_EQUAL_HEX(IB_ERR_UNKNOWN_FIELD, ib_write_bool(topic, "no", true));
        TEST_ASSERT_EQUAL_HEX(IB_ERR_UNKNOWN_FIELD, ib_read_float(topic, "no", &x, &is_none));
        TEST_ASSERT_EQUAL_HEX(IB_ERR_UNKNOWN_FIELD, ib_write_float(topic, "no", 1));
        TEST_ASSERT_EQUAL_HEX(IB_ERR_UNKNOWN_FIELD, ib_read_string(topic, "no", text, sizeof(text), &used, &is_none));
        TEST_ASSERT_EQUAL_HEX(IB_ERR_UNKNOWN_FIELD, ib_write_string(topic, "no", "a", 1));
        TEST_ASSERT_EQUAL_HEX(IB_ERR_UNKNOWN_FIELD, ib_read_numpy(topic, "no", &IMG, bytes, 6, &is_none));
        TEST_ASSERT_EQUAL_HEX(IB_ERR_UNKNOWN_FIELD, ib_write_numpy(topic, "no", &IMG, PIXELS, 6));
        TEST_ASSERT_EQUAL_HEX(IB_ERR_UNKNOWN_FIELD, ib_read_list(topic, "no", &LIST, values, 4, &count, &is_none));
        TEST_ASSERT_EQUAL_HEX(IB_ERR_UNKNOWN_FIELD, ib_write_list(topic, "no", &LIST, values, 1));
        TEST_ASSERT_EQUAL_HEX(IB_ERR_UNKNOWN_FIELD, ib_update_list(topic, "no", &LIST, 0, values, 1));
        TEST_ASSERT_EQUAL_HEX(IB_ERR_UNKNOWN_FIELD, ib_read_dict(topic, "no", bytes, sizeof(bytes), &used, &is_none));
        TEST_ASSERT_EQUAL_HEX(IB_ERR_UNKNOWN_FIELD, ib_write_dict(topic, "no", bytes, size));
        TEST_ASSERT_EQUAL_HEX(IB_ERR_UNKNOWN_FIELD, ib_update_dict(topic, "no", bytes, size));
        TEST_ASSERT_EQUAL_HEX(IB_ERR_UNKNOWN_FIELD, ib_read_mixed_list(topic, "no", bytes, sizeof(bytes), &used, &is_none));
        TEST_ASSERT_EQUAL_HEX(IB_ERR_UNKNOWN_FIELD, ib_write_mixed_list(topic, "no", bytes, size));
        TEST_ASSERT_EQUAL_HEX(IB_ERR_UNKNOWN_FIELD, ib_read_mixed_tuple(topic, "no", bytes, sizeof(bytes), &used, &is_none));
        TEST_ASSERT_EQUAL_HEX(IB_ERR_UNKNOWN_FIELD, ib_write_mixed_tuple(topic, "no", bytes, size));
        TEST_ASSERT_EQUAL_HEX(IB_ERR_UNKNOWN_FIELD, ib_borrow_numpy(topic, "no", &IMG, &borrow, &is_none));
        TEST_ASSERT_EQUAL_HEX(IB_ERR_UNKNOWN_FIELD, ib_process_numpy(topic, "no", &IMG, keep_pixels, &process, bytes, 6, &is_none));
        TEST_ASSERT_EQUAL_INT(0, process.calls);
        TEST_ASSERT_EQUAL_HEX(IB_ERR_UNKNOWN_FIELD, ib_field_kind(topic, "no", &kind, &type));
        TEST_ASSERT_EQUAL_HEX(IB_ERR_UNKNOWN_FIELD, ib_numpy_desc(topic, "no", &numpy));
        TEST_ASSERT_EQUAL_HEX(IB_ERR_UNKNOWN_FIELD, ib_list_desc(topic, "no", &list, &count));
        TEST_ASSERT_TRUE(is_available(topic));
    }
}

/* API-11: a failed read leaves a number and is_none untouched (D-31), on a host and on a guest. */
static void test_a_failed_read_of_a_number(void) {
    start_both(ALL_FIELDS);

    ib_topic_t* sides[] = {host, guest};
    for (int i = 0; i < 2; i++) {
        const char* wrong[] = {"no", "label"}; /* an unknown field, a field of another type */
        for (int w = 0; w < 2; w++) {
            ib_err_t expected = w == 0 ? IB_ERR_UNKNOWN_FIELD : IB_ERR_SHAREDMEMORY;
            uint64_t u = 1234;
            bool on = true;
            double x = 12.5;
            bool is_none = true;

            TEST_ASSERT_EQUAL_HEX(expected, ib_read_uint(sides[i], wrong[w], &u, &is_none));
            TEST_ASSERT_EQUAL_HEX(expected, ib_read_bool(sides[i], wrong[w], &on, &is_none));
            TEST_ASSERT_EQUAL_HEX(expected, ib_read_float(sides[i], wrong[w], &x, &is_none));
            TEST_ASSERT_EQUAL_UINT64(1234, u);
            TEST_ASSERT_TRUE(on);
            TEST_ASSERT_TRUE(x == 12.5);
            TEST_ASSERT_TRUE(is_none);
        }
        TEST_ASSERT_EQUAL_HEX(SM_ERR_TYPE_MISMATCH, ib_last_sm_error());
    }
}

/* API-12: a failed read of a buffer leaves the length, the count, the size used and is_none untouched (D-31), with one
 * exception: for a buffer too small, the length or the size used says how much is needed, and a read of that size
 * succeeds. What the buffer holds after a failure is unspecified: it is not checked. */
static void test_a_failed_read_of_a_buffer(void) {
    sm_numpy_desc_t other_shape = IMG;
    other_shape.shape[0] = 3;
    other_shape.shape[1] = 2;

    start_both(ALL_FIELDS);

    ib_topic_t* sides[] = {host, guest};
    for (int i = 0; i < 2; i++) {
        ib_topic_t* topic = sides[i];
        char text[16];
        uint8_t bytes[64];
        int16_t values[4];
        size_t used = 1234;
        uint32_t count = 1234;
        bool is_none = true;

        size_t needed = 1234;
        size_t got = 0;
        bool none = true;

        expect_sm(SM_ERR_SIZE_OVERFLOW, ib_read_string(topic, "label", text, 4, &needed, &is_none), "\"idle\" and its final zero take 5 bytes");
        TEST_ASSERT_EQUAL_size_t_MESSAGE(4, needed, "the length of the text, to read again with one byte more");
        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_string(topic, "label", text, needed + 1, &got, &none));
        TEST_ASSERT_EQUAL_STRING("idle", text);
        expect_sm(SM_ERR_TYPE_MISMATCH, ib_read_string(topic, "u", text, sizeof(text), &used, &is_none), "string");
        expect_sm(SM_ERR_SHAPE_MISMATCH, ib_read_numpy(topic, "img", &IMG, bytes, 5, &is_none), "one byte short");
        expect_sm(SM_ERR_TYPE_MISMATCH, ib_read_numpy(topic, "u", &IMG, bytes, 6, &is_none), "numpy");
        expect_sm(SM_ERR_SHAPE_MISMATCH, ib_read_numpy(topic, "img", &other_shape, bytes, 6, &is_none), "3 x 2 is not 2 x 3");
        expect_sm(SM_ERR_SIZE_OVERFLOW, ib_read_list(topic, "list", &LIST, values, 1, &count, &is_none), "the list has 2 elements");
        expect_sm(SM_ERR_TYPE_MISMATCH, ib_read_list(topic, "list", &PAIR, values, 1, &count, &is_none), "elements of another type");
        needed = 1234;
        expect_sm(SM_ERR_SIZE_OVERFLOW, ib_read_dict(topic, "dict", bytes, 4, &needed, &is_none), "dict");
        TEST_ASSERT_TRUE_MESSAGE(needed > 4 && needed <= sizeof(bytes), "the size needed, to read again");
        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_dict(topic, "dict", bytes, needed, &got, &none));
        TEST_ASSERT_EQUAL_size_t(needed, got);
        expect_sm(SM_ERR_TYPE_MISMATCH, ib_read_dict(topic, "mlist", bytes, sizeof(bytes), &used, &is_none), "dict");
        needed = 1234;
        expect_sm(SM_ERR_SIZE_OVERFLOW, ib_read_mixed_list(topic, "mlist", bytes, 4, &needed, &is_none), "mixed list");
        TEST_ASSERT_TRUE_MESSAGE(needed > 4 && needed <= sizeof(bytes), "the size needed, to read again");
        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_mixed_list(topic, "mlist", bytes, needed, &got, &none));
        TEST_ASSERT_EQUAL_size_t(needed, got);
        expect_sm(SM_ERR_TYPE_MISMATCH, ib_read_mixed_tuple(topic, "dict", bytes, sizeof(bytes), &used, &is_none), "mixed tuple");
        needed = 1234;
        expect_sm(SM_ERR_SIZE_OVERFLOW, ib_read_mixed_tuple(topic, "mtuple", bytes, 4, &needed, &is_none), "mixed tuple");
        TEST_ASSERT_TRUE_MESSAGE(needed > 4 && needed <= sizeof(bytes), "the size needed, to read again");
        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_mixed_tuple(topic, "mtuple", bytes, needed, &got, &none));
        TEST_ASSERT_EQUAL_size_t(needed, got);

        TEST_ASSERT_EQUAL_size_t(1234, used);
        TEST_ASSERT_EQUAL_UINT32(1234, count);
        TEST_ASSERT_TRUE(is_none);
        TEST_ASSERT_TRUE(is_available(topic));
    }
}

/* API-13: a refused write gives the code of SharedMemory and writes nothing. */
static void test_a_refused_write(void) {
    const int16_t defaults[] = {1, 2};
    const int16_t five[5] = {9, 9, 9, 9, 9};
    const uint8_t zeros[6] = {0};
    uint8_t large[80];
    char text[41];

    start_both(ALL_FIELDS);
    memset(text, 'k', sizeof(text));
    text[40] = '\0';
    size_t large_size = encode_dict(large, sizeof(large), text, 1);
    TEST_ASSERT_TRUE(large_size <= 64); /* fits alone: too large only once added to the key "a" */

    ib_topic_t* sides[] = {host, guest};
    for (int i = 0; i < 2; i++) {
        ib_topic_t* topic = sides[i];
        uint64_t u = 0;
        double x = 0;
        bool is_none = false;
        uint32_t pairs = 0;
        uint8_t bytes[80] = {0};

        expect_sm(SM_ERR_TYPE_MISMATCH, ib_write_uint(topic, "u", 65536), "too large for 16 bits");
        expect_sm(SM_ERR_SIZE_OVERFLOW, ib_write_string(topic, "label", "1234567890123", 13), "one byte too long");
        expect_sm(SM_ERR_TYPE_MISMATCH, ib_write_float(topic, "x", 1e40), "too large for 32 bits");
        expect_sm(SM_ERR_SIZE_OVERFLOW, ib_write_list(topic, "list", &LIST, five, 5), "the list holds 4 at most");
        expect_sm(SM_ERR_TYPE_MISMATCH, ib_write_bool(topic, "u", true), "u is not a bool");
        expect_sm(SM_ERR_SHAPE_MISMATCH, ib_write_numpy(topic, "img", &IMG, PIXELS, 5), "one byte short");
        expect_sm(SM_ERR_TYPE_MISMATCH, ib_write_string(topic, "label", "\xFF", 1), "not UTF-8");
        expect_sm(SM_ERR_SIZE_OVERFLOW, ib_write_dict(topic, "dict", bytes, 65), "the dict has room for 64 bytes");
        expect_sm(SM_ERR_TYPE_MISMATCH, ib_write_dict(topic, "dict", bytes, 5), "a byte after the dict");
        expect_sm(SM_ERR_SIZE_OVERFLOW, ib_update_dict(topic, "dict", large, large_size), "the result is too large");
        expect_sm(SM_ERR_TYPE_MISMATCH, ib_write_mixed_tuple(topic, "mlist", bytes, 4), "a list is not a tuple");
        expect_sm(SM_ERR_SIZE_OVERFLOW, ib_write_mixed_list(topic, "mlist", bytes, 65), "the list has room for 64 bytes");

        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_uint(topic, "u", &u, &is_none));
        TEST_ASSERT_EQUAL_UINT64(5, u);
        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_float(topic, "x", &x, &is_none));
        TEST_ASSERT_TRUE(x == 1.5);
        expect_label(topic, "idle");
        expect_list(topic, defaults, 2);
        expect_pixels(topic, zeros);
        TEST_ASSERT_EQUAL_INT64(1, dict_value(topic, "a", &pairs));
        TEST_ASSERT_EQUAL_UINT32(1, pairs);
    }
}

/* ---- Missing arguments ---- */

/* API-14: no topic, no field or no place for a result: IB_ERR_INVALID_ARGUMENT, for every function. */
static void test_missing_arguments(void) {
    uint64_t u;
    bool on;
    double x;
    bool none;
    char text[16];
    size_t used;
    uint32_t count;
    uint8_t bytes[64] = {0};
    int16_t values[4] = {0};
    sm_borrow_t borrow = {0};
    process_t process = {0};
    const char* field_name;
    sm_kind_t kind;
    sm_type_tag_t type;
    sm_numpy_desc_t numpy;
    sm_list_desc_t list;
    sm_item_t item = sm_item_uint("u", 1);
    sm_slot_t slot = sm_slot_uint("u", &u);

    start_host(ALL_FIELDS);

    const struct {
        const char* call;
        ib_err_t err;
    } cases[] = {
        {"read_uint: topic", ib_read_uint(NULL, "u", &u, &none)},
        {"read_uint: field", ib_read_uint(host, NULL, &u, &none)},
        {"read_uint: value", ib_read_uint(host, "u", NULL, &none)},
        {"read_uint: is_none", ib_read_uint(host, "u", &u, NULL)},
        {"write_uint: topic", ib_write_uint(NULL, "u", 1)},
        {"write_uint: field", ib_write_uint(host, NULL, 1)},
        {"read_bool: topic", ib_read_bool(NULL, "on", &on, &none)},
        {"read_bool: field", ib_read_bool(host, NULL, &on, &none)},
        {"read_bool: value", ib_read_bool(host, "on", NULL, &none)},
        {"read_bool: is_none", ib_read_bool(host, "on", &on, NULL)},
        {"write_bool: topic", ib_write_bool(NULL, "on", true)},
        {"write_bool: field", ib_write_bool(host, NULL, true)},
        {"read_float: topic", ib_read_float(NULL, "x", &x, &none)},
        {"read_float: field", ib_read_float(host, NULL, &x, &none)},
        {"read_float: value", ib_read_float(host, "x", NULL, &none)},
        {"read_float: is_none", ib_read_float(host, "x", &x, NULL)},
        {"write_float: topic", ib_write_float(NULL, "x", 1)},
        {"write_float: field", ib_write_float(host, NULL, 1)},
        {"read_string: topic", ib_read_string(NULL, "label", text, sizeof(text), &used, &none)},
        {"read_string: field", ib_read_string(host, NULL, text, sizeof(text), &used, &none)},
        {"read_string: buffer", ib_read_string(host, "label", NULL, sizeof(text), &used, &none)},
        {"read_string: length", ib_read_string(host, "label", text, sizeof(text), NULL, &none)},
        {"read_string: is_none", ib_read_string(host, "label", text, sizeof(text), &used, NULL)},
        {"write_string: topic", ib_write_string(NULL, "label", "a", 1)},
        {"write_string: field", ib_write_string(host, NULL, "a", 1)},
        {"read_numpy: topic", ib_read_numpy(NULL, "img", &IMG, bytes, 6, &none)},
        {"read_numpy: field", ib_read_numpy(host, NULL, &IMG, bytes, 6, &none)},
        {"read_numpy: is_none", ib_read_numpy(host, "img", &IMG, bytes, 6, NULL)},
        {"write_numpy: topic", ib_write_numpy(NULL, "img", &IMG, PIXELS, 6)},
        {"write_numpy: field", ib_write_numpy(host, NULL, &IMG, PIXELS, 6)},
        {"read_list: topic", ib_read_list(NULL, "list", &LIST, values, 4, &count, &none)},
        {"read_list: field", ib_read_list(host, NULL, &LIST, values, 4, &count, &none)},
        {"read_list: count", ib_read_list(host, "list", &LIST, values, 4, NULL, &none)},
        {"read_list: is_none", ib_read_list(host, "list", &LIST, values, 4, &count, NULL)},
        {"write_list: topic", ib_write_list(NULL, "list", &LIST, values, 1)},
        {"write_list: field", ib_write_list(host, NULL, &LIST, values, 1)},
        {"update_list: topic", ib_update_list(NULL, "list", &LIST, 0, values, 1)},
        {"update_list: field", ib_update_list(host, NULL, &LIST, 0, values, 1)},
        {"read_dict: topic", ib_read_dict(NULL, "dict", bytes, sizeof(bytes), &used, &none)},
        {"read_dict: field", ib_read_dict(host, NULL, bytes, sizeof(bytes), &used, &none)},
        {"read_dict: used", ib_read_dict(host, "dict", bytes, sizeof(bytes), NULL, &none)},
        {"read_dict: is_none", ib_read_dict(host, "dict", bytes, sizeof(bytes), &used, NULL)},
        {"write_dict: topic", ib_write_dict(NULL, "dict", bytes, 4)},
        {"write_dict: field", ib_write_dict(host, NULL, bytes, 4)},
        {"update_dict: topic", ib_update_dict(NULL, "dict", bytes, 4)},
        {"update_dict: field", ib_update_dict(host, NULL, bytes, 4)},
        {"read_mixed_list: topic", ib_read_mixed_list(NULL, "mlist", bytes, sizeof(bytes), &used, &none)},
        {"read_mixed_list: field", ib_read_mixed_list(host, NULL, bytes, sizeof(bytes), &used, &none)},
        {"read_mixed_list: used", ib_read_mixed_list(host, "mlist", bytes, sizeof(bytes), NULL, &none)},
        {"read_mixed_list: is_none", ib_read_mixed_list(host, "mlist", bytes, sizeof(bytes), &used, NULL)},
        {"write_mixed_list: topic", ib_write_mixed_list(NULL, "mlist", bytes, 4)},
        {"write_mixed_list: field", ib_write_mixed_list(host, NULL, bytes, 4)},
        {"read_mixed_tuple: topic", ib_read_mixed_tuple(NULL, "mtuple", bytes, sizeof(bytes), &used, &none)},
        {"read_mixed_tuple: field", ib_read_mixed_tuple(host, NULL, bytes, sizeof(bytes), &used, &none)},
        {"read_mixed_tuple: used", ib_read_mixed_tuple(host, "mtuple", bytes, sizeof(bytes), NULL, &none)},
        {"read_mixed_tuple: is_none", ib_read_mixed_tuple(host, "mtuple", bytes, sizeof(bytes), &used, NULL)},
        {"write_mixed_tuple: topic", ib_write_mixed_tuple(NULL, "mtuple", bytes, 4)},
        {"write_mixed_tuple: field", ib_write_mixed_tuple(host, NULL, bytes, 4)},
        {"borrow_numpy: topic", ib_borrow_numpy(NULL, "img", &IMG, &borrow, &none)},
        {"borrow_numpy: field", ib_borrow_numpy(host, NULL, &IMG, &borrow, &none)},
        {"borrow_numpy: borrow", ib_borrow_numpy(host, "img", &IMG, NULL, &none)},
        {"borrow_numpy: is_none", ib_borrow_numpy(host, "img", &IMG, &borrow, NULL)},
        {"release: topic", ib_release(NULL, &borrow)},
        {"release: borrow", ib_release(host, NULL)},
        {"process_numpy: topic", ib_process_numpy(NULL, "img", &IMG, keep_pixels, &process, bytes, 6, &none)},
        {"process_numpy: field", ib_process_numpy(host, NULL, &IMG, keep_pixels, &process, bytes, 6, &none)},
        {"process_numpy: is_none", ib_process_numpy(host, "img", &IMG, keep_pixels, &process, bytes, 6, NULL)},
        {"write_group: topic", ib_write_group(NULL, &item, 1)},
        {"write_group: items", ib_write_group(host, NULL, 1)},
        {"write_all: topic", ib_write_all(NULL, &item, 1)},
        {"write_all: items", ib_write_all(host, NULL, 1)},
        {"read_group: topic", ib_read_group(NULL, &slot, 1)},
        {"read_group: slots", ib_read_group(host, NULL, 1)},
        {"field_name: topic", ib_field_name(NULL, 0, &field_name)},
        {"field_name: name", ib_field_name(host, 0, NULL)},
        {"field_kind: topic", ib_field_kind(NULL, "u", &kind, &type)},
        {"field_kind: field", ib_field_kind(host, NULL, &kind, &type)},
        {"field_kind: kind", ib_field_kind(host, "u", NULL, &type)},
        {"numpy_desc: topic", ib_numpy_desc(NULL, "img", &numpy)},
        {"numpy_desc: field", ib_numpy_desc(host, NULL, &numpy)},
        {"numpy_desc: out", ib_numpy_desc(host, "img", NULL)},
        {"list_desc: topic", ib_list_desc(NULL, "list", &list, &count)},
        {"list_desc: field", ib_list_desc(host, NULL, &list, &count)},
        {"list_desc: out", ib_list_desc(host, "list", NULL, &count)},
        {"list_desc: capacity", ib_list_desc(host, "list", &list, NULL)},
    };
    for (size_t i = 0; i < COUNT_OF(cases); i++) TEST_ASSERT_EQUAL_HEX_MESSAGE(IB_ERR_INVALID_ARGUMENT, cases[i].err, cases[i].call);
    TEST_ASSERT_EQUAL_INT(0, process.calls);
}

/* API-15: a missing description, value, buffer or function is a missing argument too (spec 5 §2, ironbark.h). */
static void test_missing_descriptions_and_values(void) {
    bool none;
    uint32_t count;
    size_t used;
    uint8_t bytes[64] = {0};
    int16_t values[4] = {0};
    sm_borrow_t borrow;
    process_t process = {0};
    char wrong[1024] = "";

    start_host(ALL_FIELDS);

    const struct {
        const char* call;
        ib_err_t err;
    } cases[] = {
        {"read_numpy: desc", ib_read_numpy(host, "img", NULL, bytes, 6, &none)},
        {"read_numpy: data", ib_read_numpy(host, "img", &IMG, NULL, 6, &none)},
        {"write_numpy: desc", ib_write_numpy(host, "img", NULL, PIXELS, 6)},
        {"write_numpy: data", ib_write_numpy(host, "img", &IMG, NULL, 6)},
        {"read_list: desc", ib_read_list(host, "list", NULL, values, 4, &count, &none)},
        {"read_list: values", ib_read_list(host, "list", &LIST, NULL, 4, &count, &none)},
        {"write_list: desc", ib_write_list(host, "list", NULL, values, 1)},
        {"write_list: values", ib_write_list(host, "list", &LIST, NULL, 1)},
        {"update_list: desc", ib_update_list(host, "list", NULL, 0, values, 1)},
        {"update_list: values", ib_update_list(host, "list", &LIST, 0, NULL, 1)},
        {"write_string: text", ib_write_string(host, "label", NULL, 1)},
        {"read_dict: buffer", ib_read_dict(host, "dict", NULL, 64, &used, &none)},
        {"write_dict: bytes", ib_write_dict(host, "dict", NULL, 4)},
        {"update_dict: bytes", ib_update_dict(host, "dict", NULL, 4)},
        {"read_mixed_list: buffer", ib_read_mixed_list(host, "mlist", NULL, 64, &used, &none)},
        {"write_mixed_list: bytes", ib_write_mixed_list(host, "mlist", NULL, 4)},
        {"read_mixed_tuple: buffer", ib_read_mixed_tuple(host, "mtuple", NULL, 64, &used, &none)},
        {"write_mixed_tuple: bytes", ib_write_mixed_tuple(host, "mtuple", NULL, 4)},
        {"borrow_numpy: desc", ib_borrow_numpy(host, "img", NULL, &borrow, &none)},
        {"process_numpy: desc", ib_process_numpy(host, "img", NULL, keep_pixels, &process, bytes, 6, &none)},
        {"process_numpy: process", ib_process_numpy(host, "img", &IMG, NULL, &process, bytes, 6, &none)},
        {"process_numpy: buffer", ib_process_numpy(host, "img", &IMG, keep_pixels, &process, NULL, 6, &none)},
    };
    for (size_t i = 0; i < COUNT_OF(cases); i++) {
        TEST_ASSERT_NOT_EQUAL_MESSAGE(IB_OK, cases[i].err, cases[i].call);
        if (cases[i].err != IB_ERR_INVALID_ARGUMENT) {
            size_t end = strlen(wrong);
            snprintf(wrong + end, sizeof(wrong) - end, "%s gives 0x%X; ", cases[i].call, (unsigned)cases[i].err);
        }
    }
    TEST_ASSERT_TRUE_MESSAGE(wrong[0] == '\0', wrong);
}

/* ---- A numpy field without a copy ---- */

/* API-16: a borrow shows the array; its release is good when nothing was written, on a host and on a guest. */
static void test_a_borrow(void) {
    start_both(ALL_FIELDS);
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_numpy(host, "img", &IMG, PIXELS, 6));

    ib_topic_t* sides[] = {host, guest};
    for (int i = 0; i < 2; i++) {
        sm_borrow_t borrow = {0};
        bool is_none = true;

        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_borrow_numpy(sides[i], "img", &IMG, &borrow, &is_none));
        TEST_ASSERT_FALSE(is_none);
        TEST_ASSERT_NOT_NULL(borrow.data);
        TEST_ASSERT_EQUAL_size_t(6, borrow.size);
        TEST_ASSERT_EQUAL_UINT8_ARRAY(PIXELS, borrow.data, 6);
        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_release(sides[i], &borrow));
    }

    const sm_borrow_t nothing = {0};
    TEST_ASSERT_EQUAL_HEX_MESSAGE(IB_OK, ib_release(guest, &nothing), "no view: nothing to release");
}

/* API-17: a write during a borrow is told by the release: IB_ERR_SHAREDMEMORY, SM_ERR_TORN_READ behind. */
static void test_a_borrow_with_a_write(void) {
    sm_borrow_t borrow;
    bool is_none;

    start_both(ALL_FIELDS);
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_borrow_numpy(guest, "img", &IMG, &borrow, &is_none));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_numpy(host, "img", &IMG, PIXELS, 6));
    TEST_ASSERT_EQUAL_UINT8_ARRAY_MESSAGE(PIXELS, borrow.data, 6, "the view is the shared memory itself, not a copy");
    expect_sm(SM_ERR_TORN_READ, ib_release(guest, &borrow), "a write overlapped the view");

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_borrow_numpy(guest, "img", &IMG, &borrow, &is_none));
    TEST_ASSERT_EQUAL_HEX_MESSAGE(IB_OK, ib_release(guest, &borrow), "a new borrow is good");
}

/* API-18: a refused borrow leaves the view and is_none untouched, and holds nothing: a guest still finds a new host. */
static void test_a_refused_borrow(void) {
    sm_numpy_desc_t other_shape = IMG;
    other_shape.shape[0] = 3;
    sm_borrow_t borrow;
    sm_borrow_t before;
    bool is_none = true;

    memset(&borrow, 0x5A, sizeof(borrow));
    memcpy(&before, &borrow, sizeof(borrow));

    start_both(ALL_FIELDS);
    expect_sm(SM_ERR_TYPE_MISMATCH, ib_borrow_numpy(guest, "u", &IMG, &borrow, &is_none), "not a numpy field");
    expect_sm(SM_ERR_SHAPE_MISMATCH, ib_borrow_numpy(guest, "img", &other_shape, &borrow, &is_none), "another shape");
    TEST_ASSERT_EQUAL_MEMORY(&before, &borrow, sizeof(borrow));
    TEST_ASSERT_TRUE(is_none);

    stop_host();
    start_host(ALL_FIELDS);
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_string(host, "label", "new", 3));
    expect_label(guest, "new");
}

/* API-19: while a view is borrowed, a guest stays on the old shared memory, even with a new host there; the view stays
 * readable. The release of the last view frees it: the guest finds the new host. */
static void test_a_borrow_keeps_the_old_host(void) {
    sm_borrow_t first;
    sm_borrow_t second;
    sm_borrow_t refused = {0};
    bool is_none;
    char text[16];
    size_t length;

    start_both(ALL_FIELDS);
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_numpy(host, "img", &IMG, PIXELS, 6));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_borrow_numpy(guest, "img", &IMG, &first, &is_none));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_borrow_numpy(guest, "img", &IMG, &second, &is_none));

    stop_host();
    TEST_ASSERT_FALSE(is_available(guest));
    start_host(ALL_FIELDS);
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_numpy(host, "img", &IMG, OTHER_PIXELS, 6));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_string(host, "label", "new", 3));

    for (int views = 2; views > 0; views--) {
        TEST_ASSERT_FALSE_MESSAGE(is_available(guest), "a view is out: the guest stays on the old shared memory");
        TEST_ASSERT_EQUAL_HEX(IB_ERR_HOST_ABSENT, ib_read_string(guest, "label", text, sizeof(text), &length, &is_none));
        TEST_ASSERT_EQUAL_HEX(IB_ERR_HOST_ABSENT, ib_write_string(guest, "label", "lost", 4));
        TEST_ASSERT_EQUAL_HEX(IB_ERR_HOST_ABSENT, ib_borrow_numpy(guest, "img", &IMG, &refused, &is_none));
        TEST_ASSERT_NULL(refused.data);
        TEST_ASSERT_EQUAL_UINT8_ARRAY_MESSAGE(PIXELS, first.data, 6, "the view still shows the array of the old host");

        /* The code of a release after the host stopped is the matter of API-20. */
        TEST_ASSERT_NOT_EQUAL_MESSAGE(IB_ERR_SHAREDMEMORY, ib_release(guest, views == 2 ? &second : &first), "no write overlapped the view");
    }

    expect_label(guest, "new");
    expect_pixels(guest, OTHER_PIXELS);
    TEST_ASSERT_TRUE(is_available(guest));
}

/* API-20: the release of a view whose host went away meanwhile gives IB_OK when no write overlapped it: the view was
 * good. The topic then sees that its host is not there. */
static void test_a_release_after_the_host_stopped(void) {
    sm_borrow_t borrow;
    bool is_none;

    start_both(ALL_FIELDS);
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_borrow_numpy(guest, "img", &IMG, &borrow, &is_none));
    stop_host();
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_release(guest, &borrow));
    TEST_ASSERT_FALSE(is_available(guest));
}

/* API-21: ib_process_numpy gives the array to the function, once more when a write overlapped it; refusals never call it. */
static void test_process(void) {
    uint8_t copy[6];

    start_both(ALL_FIELDS);

    ib_topic_t* sides[] = {host, guest};
    for (int i = 0; i < 2; i++) {
        process_t process = {0};
        bool is_none = true;

        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_numpy(sides[1 - i], "img", &IMG, PIXELS, 6));
        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_process_numpy(sides[i], "img", &IMG, keep_pixels, &process, copy, sizeof(copy), &is_none));
        TEST_ASSERT_FALSE(is_none);
        TEST_ASSERT_EQUAL_INT(1, process.calls);
        TEST_ASSERT_EQUAL_UINT8_ARRAY(PIXELS, process.seen, 6);

        process = (process_t){.writer = sides[1 - i]};
        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_process_numpy(sides[i], "img", &IMG, keep_pixels, &process, copy, sizeof(copy), &is_none));
        TEST_ASSERT_EQUAL_INT_MESSAGE(2, process.calls, "a write overlapped the first call");
        TEST_ASSERT_EQUAL_UINT8_ARRAY(OTHER_PIXELS, process.seen, 6);

        process = (process_t){0};
        is_none = true;
        expect_sm(SM_ERR_TYPE_MISMATCH, ib_process_numpy(sides[i], "u", &IMG, keep_pixels, &process, copy, sizeof(copy), &is_none), "not a numpy field");
        expect_sm(SM_ERR_SHAPE_MISMATCH, ib_process_numpy(sides[i], "img", &IMG, keep_pixels, &process, copy, 5, &is_none), "one byte short");
        TEST_ASSERT_EQUAL_INT(0, process.calls);
        TEST_ASSERT_TRUE_MESSAGE(is_none, "left untouched (D-31)");
    }
}

/* The function given to ib_process_numpy in API-22: the host stops, then the same guest topic is used. */
static void stop_host_and_ask(const void* data, size_t size, void* context) {
    bool available = true;

    (void)data;
    (void)size;
    (void)context;
    ib_node_close(host_node);
    host_node = NULL;
    ib_topic_available(guest, &available);
}

/* API-22: the host stops while a guest processes an array, and the function uses the topic: the shared memory must be
 * kept until the function has returned. In a child: a use after free stops the program (AddressSanitizer). */
static void test_process_when_the_host_stops(void) {
    write_definition(ALL_FIELDS);
    fflush(stdout);
    pid_t child = fork();
    TEST_ASSERT_NOT_EQUAL(-1, child);

    if (child == 0) {
        uint8_t copy[6];
        bool is_none;

        /* No assertion here: one that fails would make the child run the tests that follow. */
        if (ib_node_create("host", &host_node) != IB_OK || ib_node_host(host_node, topic_name, definition_path) != IB_OK) _exit(3);
        if (ib_node_create("guest", &guest_node) != IB_OK || ib_node_guest(guest_node, topic_name) != IB_OK) _exit(3);
        if (ib_node_topic(guest_node, topic_name, &guest) != IB_OK) _exit(3);

        ib_process_numpy(guest, "img", &IMG, stop_host_and_ask, NULL, copy, sizeof(copy), &is_none);
        _exit(0);
    }

    int status = 0;
    TEST_ASSERT_EQUAL_INT(child, waitpid(child, &status, 0));
    TEST_ASSERT_FALSE_MESSAGE(WIFEXITED(status) && WEXITSTATUS(status) == 3, "the child could not start its nodes");
    TEST_ASSERT_TRUE_MESSAGE(WIFEXITED(status) && WEXITSTATUS(status) == 0, "the child crashed: the handle was closed while ib_process_numpy used it");
}

/* ---- Several fields together ---- */

/* Read every field of ALL_FIELDS with one group and check that it holds the values of all_items. */
static void expect_all_items(ib_topic_t* topic) {
    sm_item_t items[ITEM_COUNT];
    uint8_t sent[3][64];
    uint64_t u = 0;
    bool on = true;
    double x = 0;
    char text[16];
    uint8_t pixels[6];
    int16_t values[4];
    double numbers[2];
    uint8_t received[3][64];

    all_items(items, sent[0], sent[1], sent[2]);
    sm_slot_t slots[] = {
        sm_slot_uint("u", &u),
        sm_slot_bool("on", &on),
        sm_slot_float("x", &x),
        sm_slot_string("label", text, sizeof(text)),
        sm_slot_numpy("img", &IMG, pixels, sizeof(pixels)),
        sm_slot_list("list", &LIST, values, 4),
        sm_slot_list("pair", &PAIR, numbers, 2),
        sm_slot_dict("dict", received[0], 64),
        sm_slot_mixed_list("mlist", received[1], 64),
        sm_slot_mixed_tuple("mtuple", received[2], 64),
    };

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_group(topic, slots, COUNT_OF(slots)));
    for (size_t i = 0; i < COUNT_OF(slots); i++) {
        TEST_ASSERT_EQUAL_HEX_MESSAGE(SM_ERR_OK, slots[i].err, slots[i].field);
        TEST_ASSERT_FALSE_MESSAGE(slots[i].is_none, slots[i].field);
    }
    TEST_ASSERT_EQUAL_UINT64(700, u);
    TEST_ASSERT_FALSE(on);
    TEST_ASSERT_TRUE(x == 7.25);
    TEST_ASSERT_EQUAL_STRING("group", text);
    TEST_ASSERT_EQUAL_size_t(5, slots[3].used);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(PIXELS, pixels, 6);
    TEST_ASSERT_EQUAL_size_t(3, slots[5].used);
    TEST_ASSERT_TRUE(values[0] == 7 && values[1] == 8 && values[2] == 9);
    TEST_ASSERT_TRUE(numbers[0] == 7.5 && numbers[1] == -7.5);
    for (int i = 0; i < 3; i++) {
        size_t size = items[7 + i].value.block.size;
        TEST_ASSERT_EQUAL_size_t(size, slots[7 + i].used);
        TEST_ASSERT_EQUAL_MEMORY(sent[i], received[i], size);
    }
}

/* API-23: every field written together, by ib_write_group and by ib_write_all, and read together by the other side. */
static void test_groups(void) {
    for (int i = 0; i < 2; i++) {
        sm_item_t items[ITEM_COUNT];
        uint8_t dict[64];
        uint8_t list[64];
        uint8_t tuple[64];

        /* A topic per direction: the second write must not find the values of the first. */
        start_both(ALL_FIELDS);
        ib_topic_t* writer = i == 0 ? host : guest;
        ib_topic_t* reader = i == 0 ? guest : host;

        all_items(items, dict, list, tuple);
        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_group(writer, items, ITEM_COUNT));
        expect_all_items(reader);

        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_uint(reader, "u", 1));
        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_string(reader, "label", "", 0));
        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_all(writer, items, ITEM_COUNT));
        expect_all_items(reader);

        ib_node_close(guest_node);
        guest_node = NULL;
        stop_host();
    }
}

/* API-24: one refused item: the code of the first refusal, items[i].err for each, and nothing is written. */
static void test_a_refused_group_write(void) {
    start_both(ALL_FIELDS);

    ib_topic_t* sides[] = {host, guest};
    for (int i = 0; i < 2; i++) {
        uint64_t u = 0;
        bool is_none;

        sm_item_t items[] = {sm_item_uint("u", 42), sm_item_string("label", "1234567890123", 13), sm_item_uint("no", 1)};
        expect_sm(SM_ERR_SIZE_OVERFLOW, ib_write_group(sides[i], items, 3), "the label is too long");
        TEST_ASSERT_EQUAL_HEX(SM_ERR_OK, items[0].err);
        TEST_ASSERT_EQUAL_HEX(SM_ERR_SIZE_OVERFLOW, items[1].err);
        TEST_ASSERT_EQUAL_HEX(SM_ERR_FIELD_NOT_FOUND, items[2].err);

        sm_item_t unknown[] = {sm_item_uint("u", 42), sm_item_uint("no", 1)};
        TEST_ASSERT_EQUAL_HEX(IB_ERR_UNKNOWN_FIELD, ib_write_group(sides[i], unknown, 2));
        TEST_ASSERT_EQUAL_HEX(SM_ERR_FIELD_NOT_FOUND, unknown[1].err);

        sm_item_t partial[] = {sm_item_uint("u", 42)};
        expect_sm(SM_ERR_PARTIAL_WRITE, ib_write_all(sides[i], partial, 1), "every field must be given");

        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_uint(sides[i], "u", &u, &is_none));
        TEST_ASSERT_EQUAL_UINT64_MESSAGE(5, u, "nothing is written");
        expect_label(sides[i], "idle");
    }
}

/* API-25: a group read with a slot refused: the code of the first refusal, and slots[i].err for each. None in a slot. */
static void test_a_refused_group_read(void) {
    start_both(NONE_FIELDS);

    ib_topic_t* sides[] = {host, guest};
    for (int i = 0; i < 2; i++) {
        uint64_t u = 0;
        char text[16];

        sm_slot_t none[] = {sm_slot_uint("u", &u), sm_slot_string("label", text, sizeof(text))};
        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_group(sides[i], none, 2));
        TEST_ASSERT_TRUE(none[0].is_none && none[1].is_none);

        sm_slot_t mismatch[] = {sm_slot_uint("u", &u), sm_slot_uint("label", &u), sm_slot_uint("no", &u)};
        expect_sm(SM_ERR_TYPE_MISMATCH, ib_read_group(sides[i], mismatch, 3), "label is a string");
        TEST_ASSERT_EQUAL_HEX(SM_ERR_OK, mismatch[0].err);
        TEST_ASSERT_EQUAL_HEX(SM_ERR_TYPE_MISMATCH, mismatch[1].err);
        TEST_ASSERT_EQUAL_HEX(SM_ERR_FIELD_NOT_FOUND, mismatch[2].err);

        sm_slot_t unknown[] = {sm_slot_uint("no", &u), sm_slot_uint("u", &u)};
        TEST_ASSERT_EQUAL_HEX(IB_ERR_UNKNOWN_FIELD, ib_read_group(sides[i], unknown, 2));
        TEST_ASSERT_EQUAL_HEX(SM_ERR_FIELD_NOT_FOUND, unknown[0].err);
        TEST_ASSERT_TRUE(is_available(sides[i]));
    }
}

/* ---- The fields of a topic ---- */

/* API-26: the names of the fields in order, their kind and type, the descriptions, on a host and on a guest. */
static void test_the_fields(void) {
    static const struct {
        const char* name;
        sm_kind_t kind;
        sm_type_tag_t type;
    } fields[] = {
        {"u", SM_KIND_UINT, SM_TYPE_INT},
        {"on", SM_KIND_BOOL, SM_TYPE_BOOL},
        {"x", SM_KIND_FLOAT, SM_TYPE_FLOAT},
        {"label", SM_KIND_STRING, SM_TYPE_STRING},
        {"img", SM_KIND_NUMPY, SM_TYPE_NUMPY},
        {"list", SM_KIND_LIST, SM_TYPE_LIST},
        {"pair", SM_KIND_LIST, SM_TYPE_TUPLE},
        {"dict", SM_KIND_DICT, SM_TYPE_DICT},
        {"mlist", SM_KIND_MIXED_LIST, SM_TYPE_LIST},
        {"mtuple", SM_KIND_MIXED_TUPLE, SM_TYPE_TUPLE},
    };

    start_both(ALL_FIELDS);

    ib_topic_t* sides[] = {host, guest};
    for (int i = 0; i < 2; i++) {
        const char* given = NULL;
        sm_kind_t kind = 0;
        sm_type_tag_t type = 0;
        sm_numpy_desc_t numpy;
        sm_list_desc_t list;
        uint32_t capacity = 0;

        for (uint16_t f = 0; f < COUNT_OF(fields); f++) {
            TEST_ASSERT_EQUAL_HEX(IB_OK, ib_field_name(sides[i], f, &given));
            TEST_ASSERT_EQUAL_STRING(fields[f].name, given);
            TEST_ASSERT_EQUAL_HEX(IB_OK, ib_field_kind(sides[i], fields[f].name, &kind, &type));
            TEST_ASSERT_EQUAL_INT_MESSAGE(fields[f].kind, kind, fields[f].name);
            TEST_ASSERT_EQUAL_INT_MESSAGE(fields[f].type, type, fields[f].name);
        }

        given = "untouched";
        TEST_ASSERT_EQUAL_HEX(IB_ERR_UNKNOWN_FIELD, ib_field_name(sides[i], COUNT_OF(fields), &given));
        TEST_ASSERT_EQUAL_STRING("untouched", given);
        TEST_ASSERT_EQUAL_HEX(IB_ERR_UNKNOWN_FIELD, ib_field_kind(sides[i], "no", &kind, &type));
        TEST_ASSERT_TRUE_MESSAGE(kind == SM_KIND_MIXED_TUPLE && type == SM_TYPE_TUPLE, "left untouched when it fails");

        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_numpy_desc(sides[i], "img", &numpy));
        TEST_ASSERT_TRUE(numpy.dtype == SM_DTYPE_UINT8 && numpy.dtype_param == 0 && numpy.ndim == 2);
        TEST_ASSERT_TRUE(numpy.shape[0] == 2 && numpy.shape[1] == 3);

        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_list_desc(sides[i], "list", &list, &capacity));
        TEST_ASSERT_TRUE(list.type == SM_TYPE_INT && list.width == 16 && list.is_signed);
        TEST_ASSERT_EQUAL_UINT32(4, capacity);
        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_list_desc(sides[i], "pair", &list, &capacity));
        TEST_ASSERT_TRUE(list.type == SM_TYPE_FLOAT && list.width == 64);
        TEST_ASSERT_EQUAL_UINT32(2, capacity);

        expect_sm(SM_ERR_TYPE_MISMATCH, ib_numpy_desc(sides[i], "list", &numpy), "not a numpy field");
        expect_sm(SM_ERR_TYPE_MISMATCH, ib_list_desc(sides[i], "mlist", &list, &capacity), "a list without elements");
    }
}

/* API-27: a description that can't be given leaves its result untouched (spec 6 §1). */
static void test_a_failed_description_touches_nothing(void) {
    sm_numpy_desc_t numpy = IMG;
    sm_list_desc_t list = PAIR;
    uint32_t capacity = 1234;

    start_both(ALL_FIELDS);
    TEST_ASSERT_EQUAL_HEX(IB_ERR_UNKNOWN_FIELD, ib_numpy_desc(guest, "no", &numpy));
    TEST_ASSERT_EQUAL_HEX(IB_ERR_UNKNOWN_FIELD, ib_list_desc(guest, "no", &list, &capacity));

    bool numpy_kept = numpy.ndim == IMG.ndim && numpy.shape[0] == IMG.shape[0] && numpy.shape[1] == IMG.shape[1];
    bool list_kept = list.type == PAIR.type && list.width == PAIR.width && capacity == 1234;
    TEST_ASSERT_TRUE_MESSAGE(numpy_kept && list_kept, numpy_kept  ? "ib_list_desc changed its results"
                                                      : list_kept ? "ib_numpy_desc changed its result"
                                                                  : "ib_numpy_desc and ib_list_desc changed their results");
}

/* ---- A guest whose host is not there ---- */

/* Make every read but the group on a guest whose host is not there: the error, and nothing touched, buffers included. */
static void expect_nothing_touched(void) {
    uint64_t u = 1234;
    bool on = true;
    double x = 12.5;
    bool is_none = true;
    size_t used = 1234;
    uint32_t count = 1234;
    uint8_t buffer[64];
    sm_borrow_t borrow;
    sm_borrow_t borrow_before;
    process_t process = {0};

    memset(buffer, 0x5A, sizeof(buffer));
    memset(&borrow, 0x5A, sizeof(borrow));
    memcpy(&borrow_before, &borrow, sizeof(borrow));

    TEST_ASSERT_EQUAL_HEX(IB_ERR_HOST_ABSENT, ib_read_uint(guest, "u", &u, &is_none));
    TEST_ASSERT_EQUAL_HEX(IB_ERR_HOST_ABSENT, ib_read_bool(guest, "on", &on, &is_none));
    TEST_ASSERT_EQUAL_HEX(IB_ERR_HOST_ABSENT, ib_read_float(guest, "x", &x, &is_none));
    TEST_ASSERT_EQUAL_HEX(IB_ERR_HOST_ABSENT, ib_read_string(guest, "label", (char*)buffer, sizeof(buffer), &used, &is_none));
    TEST_ASSERT_EQUAL_HEX(IB_ERR_HOST_ABSENT, ib_read_numpy(guest, "img", &IMG, buffer, 6, &is_none));
    TEST_ASSERT_EQUAL_HEX(IB_ERR_HOST_ABSENT, ib_read_list(guest, "list", &LIST, buffer, 4, &count, &is_none));
    TEST_ASSERT_EQUAL_HEX(IB_ERR_HOST_ABSENT, ib_read_dict(guest, "dict", buffer, sizeof(buffer), &used, &is_none));
    TEST_ASSERT_EQUAL_HEX(IB_ERR_HOST_ABSENT, ib_read_mixed_list(guest, "mlist", buffer, sizeof(buffer), &used, &is_none));
    TEST_ASSERT_EQUAL_HEX(IB_ERR_HOST_ABSENT, ib_read_mixed_tuple(guest, "mtuple", buffer, sizeof(buffer), &used, &is_none));
    TEST_ASSERT_EQUAL_HEX(IB_ERR_HOST_ABSENT, ib_borrow_numpy(guest, "img", &IMG, &borrow, &is_none));
    TEST_ASSERT_EQUAL_HEX(IB_ERR_HOST_ABSENT, ib_process_numpy(guest, "img", &IMG, keep_pixels, &process, buffer, 6, &is_none));

    TEST_ASSERT_EQUAL_UINT64(1234, u);
    TEST_ASSERT_TRUE(on);
    TEST_ASSERT_TRUE(x == 12.5);
    TEST_ASSERT_TRUE_MESSAGE(is_none, "is_none");
    TEST_ASSERT_EQUAL_size_t(1234, used);
    TEST_ASSERT_EQUAL_UINT32(1234, count);
    TEST_ASSERT_EACH_EQUAL_HEX8_MESSAGE(0x5A, buffer, sizeof(buffer), "the content of the buffer");
    TEST_ASSERT_EQUAL_MEMORY(&borrow_before, &borrow, sizeof(borrow));
    TEST_ASSERT_EQUAL_INT(0, process.calls);
}

/* Make one group read on a guest whose host is not there: the error, and nothing touched. */
static void expect_group_untouched(void) {
    uint64_t u = 1234;
    double x = 12.5;
    char text[16] = "before";
    sm_slot_t slots[] = {sm_slot_uint("u", &u), sm_slot_float("x", &x), sm_slot_string("label", text, sizeof(text))};
    for (size_t i = 0; i < COUNT_OF(slots); i++) slots[i].used = 1234;

    TEST_ASSERT_EQUAL_HEX(IB_ERR_HOST_ABSENT, ib_read_group(guest, slots, COUNT_OF(slots)));

    TEST_ASSERT_EQUAL_UINT64_MESSAGE(1234, u, "the number of a slot");
    TEST_ASSERT_TRUE_MESSAGE(x == 12.5, "the number of a slot");
    TEST_ASSERT_EQUAL_STRING("before", text);
    for (size_t i = 0; i < COUNT_OF(slots); i++) TEST_ASSERT_TRUE_MESSAGE(slots[i].used == 1234 && !slots[i].is_none, slots[i].field);
}

/* API-28: the host was never there: every read says so and touches nothing (D-31), a group included. */
static void test_reads_before_the_host(void) {
    start_guest();
    expect_nothing_touched();
    expect_group_untouched();
}

/* API-29: the host stopped after the guest connected: each read, made first after the stop, touches nothing. */
static void test_reads_after_the_host_stopped(void) {
    for (size_t i = 0; i < COUNT_OF(READS); i++) {
        start_both(ALL_FIELDS);
        TEST_ASSERT_TRUE(is_available(guest));
        stop_host();
        TEST_ASSERT_EQUAL_HEX_MESSAGE(IB_ERR_HOST_ABSENT, READS[i].call(guest), READS[i].name);
        expect_nothing_touched();
        ib_node_close(guest_node);
        guest_node = NULL;
    }

    /* The first call is the one that goes through the old handle: each kind of result is checked on it. */
    uint8_t buffer[64];
    memset(buffer, 0x5A, sizeof(buffer));
    for (int call = 0; call < 9; call++) {
        uint64_t u = 1234;
        bool on = true;
        double x = 12.5;
        bool is_none = false; /* SharedMemory sets it to true on a closed segment */
        size_t used = 1234;
        uint32_t count = 1234;
        ib_err_t err = IB_OK;

        start_both(ALL_FIELDS);
        TEST_ASSERT_TRUE(is_available(guest));
        stop_host();
        switch (call) {
            case 0:
                err = ib_read_uint(guest, "u", &u, &is_none);
                break;
            case 1:
                err = ib_read_bool(guest, "on", &on, &is_none);
                break;
            case 2:
                err = ib_read_float(guest, "x", &x, &is_none);
                break;
            case 3:
                err = ib_read_string(guest, "label", (char*)buffer, sizeof(buffer), &used, &is_none);
                break;
            case 4:
                err = ib_read_numpy(guest, "img", &IMG, buffer, 6, &is_none);
                break;
            case 5:
                err = ib_read_list(guest, "list", &LIST, buffer, 4, &count, &is_none);
                break;
            case 6:
                err = ib_read_dict(guest, "dict", buffer, sizeof(buffer), &used, &is_none);
                break;
            case 7:
                err = ib_read_mixed_list(guest, "mlist", buffer, sizeof(buffer), &used, &is_none);
                break;
            default:
                err = ib_read_mixed_tuple(guest, "mtuple", buffer, sizeof(buffer), &used, &is_none);
                break;
        }
        TEST_ASSERT_EQUAL_HEX(IB_ERR_HOST_ABSENT, err);
        TEST_ASSERT_TRUE(u == 1234 && on && x == 12.5 && used == 1234 && count == 1234);
        TEST_ASSERT_FALSE_MESSAGE(is_none, "is_none");
        TEST_ASSERT_EACH_EQUAL_HEX8_MESSAGE(0x5A, buffer, sizeof(buffer), "the content of the buffer");
        ib_node_close(guest_node);
        guest_node = NULL;
    }
}

/* API-30: a group read, first call after the host stopped, touches nothing either (D-31). */
static void test_a_group_read_after_the_host_stopped(void) {
    start_both(ALL_FIELDS);
    TEST_ASSERT_TRUE(is_available(guest));
    stop_host();
    expect_group_untouched();
}

/* API-31: every write on an absent host says so, before the host and after it stopped; a new host has its defaults. */
static void test_writes_without_a_host(void) {
    uint64_t u = 0;
    bool is_none;

    start_guest();
    for (size_t i = 0; i < COUNT_OF(WRITES); i++) TEST_ASSERT_EQUAL_HEX_MESSAGE(IB_ERR_HOST_ABSENT, WRITES[i].call(guest), WRITES[i].name);

    for (size_t i = 0; i < COUNT_OF(WRITES); i++) {
        start_host(ALL_FIELDS);
        TEST_ASSERT_TRUE(is_available(guest));
        stop_host();
        TEST_ASSERT_EQUAL_HEX_MESSAGE(IB_ERR_HOST_ABSENT, WRITES[i].call(guest), WRITES[i].name);
    }

    start_host(ALL_FIELDS);
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_uint(guest, "u", &u, &is_none));
    TEST_ASSERT_EQUAL_UINT64(5, u);
    expect_label(guest, "idle");
}

/* ---- A host that comes back ---- */

/* API-32: whatever the first call after the host came back, read or write, it finds the new host. */
static void test_any_call_finds_a_host_that_came_back(void) {
    start_both(ALL_FIELDS);

    for (size_t i = 0; i < COUNT_OF(READS) + COUNT_OF(WRITES); i++) {
        const call_t* tried = i < COUNT_OF(READS) ? &READS[i] : &WRITES[i - COUNT_OF(READS)];

        /* Replaced between two calls: the guest has not seen the host absent. */
        TEST_ASSERT_TRUE(is_available(guest));
        stop_host();
        start_host(ALL_FIELDS);
        TEST_ASSERT_EQUAL_HEX_MESSAGE(IB_OK, tried->call(guest), tried->name);

        /* Seen absent first. */
        stop_host();
        TEST_ASSERT_EQUAL_HEX_MESSAGE(IB_ERR_HOST_ABSENT, tried->call(guest), tried->name);
        start_host(ALL_FIELDS);
        TEST_ASSERT_EQUAL_HEX_MESSAGE(IB_OK, tried->call(guest), tried->name);
    }
}

/* API-33: the first call gives the values of the new host, not those of the old one: a string, a group, a borrow; and a
 * write reaches the new host. */
static void test_the_values_of_the_new_host(void) {
    uint64_t u = 0;
    char text[16];
    sm_borrow_t borrow;
    bool is_none;

    for (int first = 0; first < 4; first++) {
        start_both(ALL_FIELDS);
        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_string(host, "label", "old", 3));
        expect_label(guest, "old");
        stop_host();
        start_host(ALL_FIELDS);
        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_string(host, "label", "new", 3));
        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_uint(host, "u", 99));
        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_numpy(host, "img", &IMG, OTHER_PIXELS, 6));

        if (first == 0) {
            expect_label(guest, "new");
        } else if (first == 1) {
            sm_slot_t slots[] = {sm_slot_uint("u", &u), sm_slot_string("label", text, sizeof(text))};
            TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_group(guest, slots, 2));
            TEST_ASSERT_TRUE(slots[0].err == SM_ERR_OK && slots[1].err == SM_ERR_OK);
            TEST_ASSERT_EQUAL_UINT64(99, u);
            TEST_ASSERT_EQUAL_STRING("new", text);
        } else if (first == 2) {
            TEST_ASSERT_EQUAL_HEX(IB_OK, ib_borrow_numpy(guest, "img", &IMG, &borrow, &is_none));
            TEST_ASSERT_EQUAL_UINT8_ARRAY(OTHER_PIXELS, borrow.data, 6);
            TEST_ASSERT_EQUAL_HEX(IB_OK, ib_release(guest, &borrow));
        } else {
            TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_string(guest, "label", "guest", 5));
            expect_label(host, "guest");
        }

        ib_node_close(guest_node);
        guest_node = NULL;
        stop_host();
    }
}

/* Ask the four descriptions of a guest: one line for each that does not give `expected`. */
static void wrong_descriptions(ib_err_t expected, char* wrong, size_t size) {
    const char* given = NULL;
    sm_kind_t kind;
    sm_type_tag_t type;
    sm_numpy_desc_t numpy;
    sm_list_desc_t list;
    uint32_t capacity;
    const struct {
        const char* name;
        ib_err_t err;
    } calls[] = {
        {"ib_field_name", ib_field_name(guest, 0, &given)},
        {"ib_field_kind", ib_field_kind(guest, "label", &kind, &type)},
        {"ib_numpy_desc", ib_numpy_desc(guest, "img", &numpy)},
        {"ib_list_desc", ib_list_desc(guest, "list", &list, &capacity)},
    };

    for (size_t i = 0; i < COUNT_OF(calls); i++) {
        size_t end = strlen(wrong);
        if (calls[i].err != expected) snprintf(wrong + end, size - end, "%s gives 0x%X; ", calls[i].name, (unsigned)calls[i].err);
    }
}

/* API-34: the fields of a guest topic are known only while its host is there (ironbark.h, ib_field_name). */
static void test_the_fields_without_a_host(void) {
    char wrong[256] = "";

    start_guest();
    wrong_descriptions(IB_ERR_HOST_ABSENT, wrong, sizeof(wrong));
    TEST_ASSERT_TRUE_MESSAGE(wrong[0] == '\0', wrong);

    start_host(ALL_FIELDS);
    wrong_descriptions(IB_OK, wrong, sizeof(wrong));
    TEST_ASSERT_TRUE_MESSAGE(wrong[0] == '\0', wrong);

    stop_host();
    wrong_descriptions(IB_ERR_HOST_ABSENT, wrong, sizeof(wrong));
    TEST_ASSERT_TRUE_MESSAGE(wrong[0] == '\0', wrong);
}

/* API-35: the host comes back with other fields: a guest that asks for the fields first gets the new ones (spec 3 §2). */
static void test_the_fields_of_a_host_back_with_others(void) {
    const char* given = NULL;
    sm_kind_t kind = 0;
    sm_type_tag_t type = 0;
    sm_numpy_desc_t numpy = {0};
    sm_list_desc_t list = {0};
    uint32_t capacity = 0;
    char wrong[256] = "";

    start_both(ALL_FIELDS);
    TEST_ASSERT_TRUE(is_available(guest));
    stop_host();
    start_host(OTHER_FIELDS);

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_field_name(guest, 0, &given));
    if (strcmp(given, "count") != 0) snprintf(wrong, sizeof(wrong), "ib_field_name gives the old \"%s\"; ", given);
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_field_kind(guest, "label", &kind, &type));
    if (kind != SM_KIND_BOOL) strcat(wrong, "ib_field_kind gives the old kind; ");
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_numpy_desc(guest, "img", &numpy));
    if (numpy.ndim != 1 || numpy.shape[0] != 4) strcat(wrong, "ib_numpy_desc gives the old shape; ");
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_list_desc(guest, "list", &list, &capacity));
    if (capacity != 8) strcat(wrong, "ib_list_desc gives the old capacity; ");
    TEST_ASSERT_TRUE_MESSAGE(wrong[0] == '\0', wrong);
}

int main(void) {
    setenv("IB_BRIDGE_PATH", "", 1); /* before any node: no test starts a bridge with the settings of the user */
    UNITY_BEGIN();
    RUN_TEST(test_numbers);
    RUN_TEST(test_a_string);
    RUN_TEST(test_a_numpy_array);
    RUN_TEST(test_a_list);
    RUN_TEST(test_a_tuple);
    RUN_TEST(test_a_part_of_a_list);
    RUN_TEST(test_a_dict);
    RUN_TEST(test_mixed_values);
    RUN_TEST(test_none);
    RUN_TEST(test_an_unknown_field);
    RUN_TEST(test_a_failed_read_of_a_number);
    RUN_TEST(test_a_failed_read_of_a_buffer);
    RUN_TEST(test_a_refused_write);
    RUN_TEST(test_missing_arguments);
    RUN_TEST(test_missing_descriptions_and_values);
    RUN_TEST(test_a_borrow);
    RUN_TEST(test_a_borrow_with_a_write);
    RUN_TEST(test_a_refused_borrow);
    RUN_TEST(test_a_borrow_keeps_the_old_host);
    RUN_TEST(test_a_release_after_the_host_stopped);
    RUN_TEST(test_process);
    RUN_TEST(test_process_when_the_host_stops);
    RUN_TEST(test_groups);
    RUN_TEST(test_a_refused_group_write);
    RUN_TEST(test_a_refused_group_read);
    RUN_TEST(test_the_fields);
    RUN_TEST(test_a_failed_description_touches_nothing);
    RUN_TEST(test_reads_before_the_host);
    RUN_TEST(test_reads_after_the_host_stopped);
    RUN_TEST(test_a_group_read_after_the_host_stopped);
    RUN_TEST(test_writes_without_a_host);
    RUN_TEST(test_any_call_finds_a_host_that_came_back);
    RUN_TEST(test_the_values_of_the_new_host);
    RUN_TEST(test_the_fields_without_a_host);
    RUN_TEST(test_the_fields_of_a_host_back_with_others);
    return UNITY_END();
}
