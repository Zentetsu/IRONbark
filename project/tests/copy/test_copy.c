/*
 * test_copy.c — a topic read by the bridge on the machine of its host, and copied by the bridge on another machine.
 *
 * Spec: docs/spec/4 - Remote Protocol.md, §1, §5, §6 and §8.
 * Plan: docs/TEST_PLAN.md §9, CPY-01 to CPY-16.
 * One Unity test program per module; its exit code is the number of failed tests.
 *
 * The two machines are one here, and the network is the test: it takes the definition and the blocks of values from the
 * source and gives them to the copy. A copy has the name of its topic; two shared memories of one machine can't share a
 * name, so the test changes the name in the definition: the topic is <prefix>a, its copy <prefix>b.
 * The last test hosts the request list: this program never runs beside another that does (RESOURCE_LOCK in CMake).
 */

#include <dirent.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "copy/copy.h"
#include "ironbark/ironbark.h"
#include "requests/requests.h"
#include "source/source.h"
#include "unity.h"

#define ALL_FIELDS                                                                                                                      \
    "{ \"name\": \"i\", \"type\": \"int\", \"width\": 64, \"default\": -5 },"                                                           \
    "{ \"name\": \"u\", \"type\": \"int\", \"width\": 64, \"signed\": false, \"default\": 5 },"                                         \
    "{ \"name\": \"small\", \"type\": \"int\", \"width\": 8, \"default\": -8 },"                                                        \
    "{ \"name\": \"on\", \"type\": \"bool\", \"default\": true },"                                                                      \
    "{ \"name\": \"x\", \"type\": \"float\", \"width\": 32, \"default\": 1.5 },"                                                        \
    "{ \"name\": \"label\", \"type\": \"string\", \"max_size\": 16, \"default\": \"idle\" },"                                           \
    "{ \"name\": \"img\", \"type\": \"numpy\", \"shape\": [2, 3], \"dtype\": \"uint8\" },"                                              \
    "{ \"name\": \"list\", \"type\": \"list\", \"elements\": { \"type\": \"int\", \"width\": 16 }, \"max_length\": 4, "                 \
    "\"default\": [1, 2] },"                                                                                                            \
    "{ \"name\": \"flags\", \"type\": \"list\", \"elements\": { \"type\": \"bool\" }, \"max_length\": 3, \"default\": [true, false] }," \
    "{ \"name\": \"pair\", \"type\": \"tuple\", \"elements\": { \"type\": \"float\" }, \"length\": 2, \"default\": [0.5, 0.25] },"      \
    "{ \"name\": \"dict\", \"type\": \"dict\", \"max_size\": 64, \"default\": { \"a\": 1 } },"                                          \
    "{ \"name\": \"mlist\", \"type\": \"list\", \"max_size\": 64, \"default\": [1, \"a\"] },"                                           \
    "{ \"name\": \"mtuple\", \"type\": \"tuple\", \"max_size\": 64, \"default\": [true] }"

/* The same without defaults: every field but the numpy array holds none until it is written. */
#define NONE_FIELDS                                                                                                      \
    "{ \"name\": \"i\", \"type\": \"int\", \"width\": 64 },"                                                             \
    "{ \"name\": \"on\", \"type\": \"bool\" },"                                                                          \
    "{ \"name\": \"x\", \"type\": \"float\" },"                                                                          \
    "{ \"name\": \"label\", \"type\": \"string\", \"max_size\": 16 },"                                                   \
    "{ \"name\": \"list\", \"type\": \"list\", \"elements\": { \"type\": \"int\", \"width\": 16 }, \"max_length\": 4 }," \
    "{ \"name\": \"dict\", \"type\": \"dict\", \"max_size\": 64 }"

static const sm_numpy_desc_t IMG = {.dtype = SM_DTYPE_UINT8, .ndim = 2, .shape = {2, 3}};
static const sm_list_desc_t LIST = {.type = SM_TYPE_INT, .width = 16, .is_signed = true};
static const sm_list_desc_t FLAGS = {.type = SM_TYPE_BOOL, .width = 8, .is_signed = false};
static const sm_list_desc_t PAIR = {.type = SM_TYPE_FLOAT, .width = 64, .is_signed = false};

static char folder[PATH_MAX];
static char temporary[PATH_MAX + 16];
static char name_a[32]; /* the topic */
static char name_b[32]; /* its copy */
static int test_number = 0;

static ib_node_t* host_node = NULL;
static ib_node_t* guest_node = NULL;
static ib_topic_t* host = NULL;  /* the topic, in the node of its host */
static ib_topic_t* guest = NULL; /* the copy, in a node that is a guest of it */
static ib_bridge_source_t* source = NULL;
static ib_bridge_copy_t* copy = NULL;
static ib_bridge_requests_t* requests = NULL;

/* ---- Helpers ---- */

static void quiet(sm_err_t code, const char* message, void* user_data) {
    (void)code;
    (void)message;
    (void)user_data;
}

/* Host the topic, with these fields. */
static void start_host(const char* fields) {
    char path[PATH_MAX + 32];
    snprintf(path, sizeof(path), "%s/topic.json", folder);

    FILE* file = fopen(path, "w");
    TEST_ASSERT_NOT_NULL(file);
    fprintf(file, "{ \"version\": 2, \"name\": \"%s\", \"fields\": [%s] }", name_a, fields);
    fclose(file);

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_create("host", &host_node));
    TEST_ASSERT_EQUAL_HEX_MESSAGE(IB_OK, ib_node_host(host_node, name_a, path), ib_last_error_message());
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_topic(host_node, name_a, &host));
}

static void stop_host(void) {
    ib_node_close(host_node);
    host_node = NULL;
    host = NULL;
}

/* The definition of the source, with the name of the copy in place of the name of the topic; to free. */
static char* definition_for_copy(size_t* length) {
    const char* text = ib_bridge_source_definition(source, length);
    char* renamed = malloc(*length + 1);
    TEST_ASSERT_NOT_NULL(renamed);
    memcpy(renamed, text, *length + 1);

    char* at = strstr(renamed, name_a);
    TEST_ASSERT_NOT_NULL_MESSAGE(at, "the definition holds the name of its topic");
    memcpy(at, name_b, strlen(name_b)); /* the two names have the same length */
    return renamed;
}

static void open_source(void) { TEST_ASSERT_EQUAL_HEX_MESSAGE(IB_OK, ib_bridge_source_open(name_a, &source), ib_last_error_message()); }

/* What the bridge of the other machine does when it receives the definition. */
static void start_copy(void) {
    size_t length = 0;
    char* definition = definition_for_copy(&length);

    ib_err_t err = ib_bridge_copy_start(definition, length, &copy);
    free(definition);
    TEST_ASSERT_EQUAL_HEX_MESSAGE(IB_OK, err, ib_last_error_message());
}

/* A node that is a guest of the copy, as a program of the other machine. */
static void start_guest(void) {
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_create("guest", &guest_node));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_guest(guest_node, name_b));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_node_topic(guest_node, name_b, &guest));
}

/* The whole of it: a host with these fields, its source, the copy, a guest of the copy. */
static void start_all(const char* fields) {
    start_host(fields);
    open_source();
    start_copy();
    start_guest();
}

/* The network: the values of the topic go to its copy. */
static void send_values(void) {
    const uint8_t* block = NULL;
    size_t size = 0;

    TEST_ASSERT_EQUAL_HEX_MESSAGE(IB_OK, ib_bridge_source_read(source, &block, &size), ib_last_error_message());
    TEST_ASSERT_EQUAL_HEX_MESSAGE(IB_OK, ib_bridge_copy_write(copy, block, size), ib_last_error_message());
}

static int64_t read_i(ib_topic_t* topic, const char* field) {
    int64_t value = 0;
    bool is_none = true;

    TEST_ASSERT_EQUAL_HEX_MESSAGE(IB_OK, ib_read_int(topic, field, &value, &is_none), field);
    TEST_ASSERT_FALSE_MESSAGE(is_none, field);
    return value;
}

static void expect_text(ib_topic_t* topic, const char* expected, int line) {
    char text[64];
    size_t length = 0;
    bool is_none = true;

    UNITY_TEST_ASSERT_EQUAL_HEX32(IB_OK, ib_read_string(topic, "label", text, sizeof(text), &length, &is_none), line, NULL);
    UNITY_TEST_ASSERT(!is_none, line, "the label holds none");
    UNITY_TEST_ASSERT_EQUAL_STRING(expected, text, line, NULL);
}
#define EXPECT_TEXT(topic, expected) expect_text((topic), (expected), __LINE__)

/* Encode { key: value } for a dict field; gives the size. */
static size_t encode_dict(uint8_t* bytes, size_t size, const char* key, int64_t value) {
    sm_writer_t writer;
    size_t used = 0;

    sm_writer_begin(&writer, bytes, size, SM_TYPE_DICT, 1);
    sm_put_string(&writer, key, strlen(key));
    sm_put_int(&writer, SM_DTYPE_INT64, value);
    TEST_ASSERT_EQUAL_HEX(SM_ERR_OK, sm_writer_end(&writer, &used));
    return used;
}

/* Encode [value, "text"] for a list or tuple field without elements; gives the size. */
static size_t encode_mixed(uint8_t* bytes, size_t size, sm_type_tag_t type, int64_t value) {
    sm_writer_t writer;
    size_t used = 0;

    sm_writer_begin(&writer, bytes, size, type, 2);
    sm_put_int(&writer, SM_DTYPE_INT64, value);
    sm_put_string(&writer, "text", 4);
    TEST_ASSERT_EQUAL_HEX(SM_ERR_OK, sm_writer_end(&writer, &used));
    return used;
}

static int count_temporary_files(void) {
    DIR* directory = opendir(temporary);
    TEST_ASSERT_NOT_NULL(directory);

    int count = 0;
    for (struct dirent* entry = readdir(directory); entry; entry = readdir(directory)) {
        if (entry->d_name[0] != '.') count++;
    }
    closedir(directory);
    return count;
}

void setUp(void) {
    test_number++;
    snprintf(name_a, sizeof(name_a), "cp%ld_%da", (long)getpid() % 100000, test_number);
    snprintf(name_b, sizeof(name_b), "cp%ld_%db", (long)getpid() % 100000, test_number);

    snprintf(folder, sizeof(folder), "/tmp/ib_copy_XXXXXX");
    TEST_ASSERT_NOT_NULL(mkdtemp(folder));
    snprintf(temporary, sizeof(temporary), "%s/tmp", folder);
    TEST_ASSERT_EQUAL(0, mkdir(temporary, 0700));
    setenv("TMPDIR", temporary, 1);
}

void tearDown(void) {
    char command[PATH_MAX + 16];

    ib_node_close(guest_node);
    ib_node_close(host_node);
    guest_node = host_node = NULL;
    guest = host = NULL;

    ib_bridge_source_close(source);
    ib_bridge_copy_stop(copy);
    ib_bridge_requests_stop(requests);
    source = NULL;
    copy = NULL;
    requests = NULL;

    snprintf(command, sizeof(command), "rm -rf '%s'", folder);
    TEST_ASSERT_EQUAL(0, system(command));
}

/* ---- Tests ---- */

/* CPY-01: the copy has the definition of the topic: the same text but for the name, so the same fields, in the same
 * order, with the same sizes. No temporary file is left. */
static void test_the_copy_has_the_definition(void) {
    start_all(ALL_FIELDS);

    ib_bridge_source_t* of_copy = NULL;
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_bridge_source_open(name_b, &of_copy));

    size_t length = 0;
    size_t copy_length = 0;
    char* expected = definition_for_copy(&length);
    const char* found = ib_bridge_source_definition(of_copy, &copy_length);

    TEST_ASSERT_EQUAL_STRING(expected, found);
    TEST_ASSERT_EQUAL_size_t(length, copy_length);
    free(expected);
    ib_bridge_source_close(of_copy);

    const char* first = NULL;
    const char* last = NULL;
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_field_name(guest, 0, &first));
    TEST_ASSERT_EQUAL_STRING("i", first);
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_field_name(guest, 12, &last));
    TEST_ASSERT_EQUAL_STRING("mtuple", last);
    TEST_ASSERT_EQUAL_HEX(IB_ERR_UNKNOWN_FIELD, ib_field_name(guest, 13, &last));

    TEST_ASSERT_EQUAL(0, count_temporary_files());
}

/* CPY-02: before any value is sent, the fields of the copy hold none (a numpy array holds zeros): the definition carries
 * no value. */
static void test_a_new_copy_holds_none(void) {
    int64_t i = 77;
    bool is_none = false;
    uint8_t pixels[6] = {9, 9, 9, 9, 9, 9};
    const uint8_t zeros[6] = {0};

    start_all(ALL_FIELDS);

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_int(guest, "i", &i, &is_none));
    TEST_ASSERT_TRUE(is_none);
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_numpy(guest, "img", &IMG, pixels, sizeof(pixels), &is_none));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(zeros, pixels, 6);
}

/* CPY-03: the values of every type arrive in the copy: the defaults of the host, then what it writes. */
static void test_every_type(void) {
    const uint8_t pixels[6] = {1, 2, 3, 4, 5, 6};
    const int16_t numbers[3] = {-7, 8, 9};
    const bool flags[3] = {false, true, true};
    const double pair[2] = {7.5, -7.5};
    uint8_t bytes[64];
    uint8_t read_bytes[64];
    uint8_t read_pixels[6];
    int16_t read_numbers[4];
    bool read_flags[3];
    double read_pair[2];
    uint64_t u = 0;
    double x = 0;
    bool on = false;
    bool is_none = true;
    uint32_t count = 0;
    size_t used = 0;

    start_all(ALL_FIELDS);

    /* The defaults. */
    send_values();
    TEST_ASSERT_EQUAL_INT64(-5, read_i(guest, "i"));
    TEST_ASSERT_EQUAL_INT64(-8, read_i(guest, "small"));
    EXPECT_TEXT(guest, "idle");
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_list(guest, "list", &LIST, read_numbers, 4, &count, &is_none));
    TEST_ASSERT_EQUAL_UINT32(2, count);
    TEST_ASSERT_EQUAL_INT16(2, read_numbers[1]);

    /* What the host writes. */
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_int(host, "i", INT64_MIN));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_uint(host, "u", UINT64_MAX));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_int(host, "small", 127));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_bool(host, "on", false));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_float(host, "x", 2.25));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_string(host, "label", "h\xc3\xa9llo", 6));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_numpy(host, "img", &IMG, pixels, sizeof(pixels)));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_list(host, "list", &LIST, numbers, 3));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_list(host, "flags", &FLAGS, flags, 3));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_list(host, "pair", &PAIR, pair, 2));
    size_t dict_size = encode_dict(bytes, sizeof(bytes), "gain", 70);
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_dict(host, "dict", bytes, dict_size));
    uint8_t mixed_list[64];
    size_t list_size = encode_mixed(mixed_list, sizeof(mixed_list), SM_TYPE_LIST, 71);
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_mixed_list(host, "mlist", mixed_list, list_size));
    uint8_t mixed_tuple[64];
    size_t tuple_size = encode_mixed(mixed_tuple, sizeof(mixed_tuple), SM_TYPE_TUPLE, 72);
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_mixed_tuple(host, "mtuple", mixed_tuple, tuple_size));

    send_values();

    TEST_ASSERT_EQUAL_INT64(INT64_MIN, read_i(guest, "i"));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_uint(guest, "u", &u, &is_none));
    TEST_ASSERT_EQUAL_UINT64(UINT64_MAX, u);
    TEST_ASSERT_EQUAL_INT64(127, read_i(guest, "small"));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_bool(guest, "on", &on, &is_none));
    TEST_ASSERT_FALSE(on);
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_float(guest, "x", &x, &is_none));
    TEST_ASSERT_TRUE(x == 2.25); /* Unity is built without doubles */
    EXPECT_TEXT(guest, "h\xc3\xa9llo");
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_numpy(guest, "img", &IMG, read_pixels, sizeof(read_pixels), &is_none));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(pixels, read_pixels, 6);
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_list(guest, "list", &LIST, read_numbers, 4, &count, &is_none));
    TEST_ASSERT_EQUAL_UINT32(3, count);
    TEST_ASSERT_EQUAL_INT16_ARRAY(numbers, read_numbers, 3);
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_list(guest, "flags", &FLAGS, read_flags, 3, &count, &is_none));
    TEST_ASSERT_EQUAL_UINT32(3, count);
    TEST_ASSERT_EQUAL_MEMORY(flags, read_flags, sizeof(flags));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_list(guest, "pair", &PAIR, read_pair, 2, &count, &is_none));
    TEST_ASSERT_EQUAL_MEMORY(pair, read_pair, sizeof(pair));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_dict(guest, "dict", read_bytes, sizeof(read_bytes), &used, &is_none));
    TEST_ASSERT_EQUAL_size_t(dict_size, used);
    TEST_ASSERT_EQUAL_MEMORY(bytes, read_bytes, used);
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_mixed_list(guest, "mlist", read_bytes, sizeof(read_bytes), &used, &is_none));
    TEST_ASSERT_EQUAL_size_t(list_size, used);
    TEST_ASSERT_EQUAL_MEMORY(mixed_list, read_bytes, used);
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_mixed_tuple(guest, "mtuple", read_bytes, sizeof(read_bytes), &used, &is_none));
    TEST_ASSERT_EQUAL_size_t(tuple_size, used);
    TEST_ASSERT_EQUAL_MEMORY(mixed_tuple, read_bytes, used);
}

/* CPY-04: a field that holds none in the topic holds none in the copy, until the host writes it. */
static void test_none(void) {
    const char* fields[] = {"i", "on", "x", "label", "list", "dict"};
    int64_t i = 0;
    bool is_none = false;

    start_all(NONE_FIELDS);
    send_values();

    for (int n = 0; n < 6; n++) {
        sm_kind_t kind = 0;
        TEST_ASSERT_EQUAL_HEX(IB_OK, ib_field_kind(guest, fields[n], &kind, NULL));
    }
    is_none = false;
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_int(guest, "i", &i, &is_none));
    TEST_ASSERT_TRUE(is_none);
    char text[32];
    size_t length = 0;
    is_none = false;
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_string(guest, "label", text, sizeof(text), &length, &is_none));
    TEST_ASSERT_TRUE(is_none);

    /* One field written: it arrives, the others still hold none. */
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_string(host, "label", "now", 3));
    send_values();
    EXPECT_TEXT(guest, "now");
    is_none = false;
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_int(guest, "i", &i, &is_none));
    TEST_ASSERT_TRUE(is_none);
}

/* CPY-05: the values that fill their field arrive whole: a text as long as its field allows (its max_size less the 4 bytes of its length), a list at its capacity; and a value
 * that became shorter leaves nothing of the longer one. */
static void test_full_and_shorter_values(void) {
    const int16_t four[4] = {1, 2, 3, 4};
    const int16_t one[1] = {9};
    int16_t read_numbers[4];
    uint32_t count = 0;
    bool is_none = true;

    start_all(ALL_FIELDS);

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_string(host, "label", "0123456789ab", 12));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_list(host, "list", &LIST, four, 4));
    send_values();
    EXPECT_TEXT(guest, "0123456789ab");
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_list(guest, "list", &LIST, read_numbers, 4, &count, &is_none));
    TEST_ASSERT_EQUAL_UINT32(4, count);
    TEST_ASSERT_EQUAL_INT16_ARRAY(four, read_numbers, 4);

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_string(host, "label", "", 0));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_list(host, "list", &LIST, one, 1));
    send_values();
    EXPECT_TEXT(guest, "");
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_list(guest, "list", &LIST, read_numbers, 4, &count, &is_none));
    TEST_ASSERT_EQUAL_UINT32(1, count);
    TEST_ASSERT_EQUAL_INT16(9, read_numbers[0]);
}

/* CPY-06: numpy arrays of the types whose elements are not 1 byte: their size is computed by the bridge. */
static void test_numpy_types(void) {
    const sm_numpy_desc_t doubles = {.dtype = SM_DTYPE_FLOAT64, .ndim = 1, .shape = {3}};
    const sm_numpy_desc_t shorts = {.dtype = SM_DTYPE_INT16, .ndim = 2, .shape = {2, 2}};
    const sm_numpy_desc_t complexes = {.dtype = SM_DTYPE_COMPLEX128, .ndim = 1, .shape = {2}};
    const sm_numpy_desc_t singles = {.dtype = SM_DTYPE_COMPLEX64, .ndim = 1, .shape = {1}};
    const sm_numpy_desc_t words = {.dtype = SM_DTYPE_UNICODE, .dtype_param = 4, .ndim = 1, .shape = {2}};
    const sm_numpy_desc_t raw = {.dtype = SM_DTYPE_BYTES, .dtype_param = 3, .ndim = 1, .shape = {2}};
    const double d[3] = {1.5, -2.5, 1e300};
    const int16_t s[4] = {-1, 2, -3, 4};
    const double c[4] = {1, 2, 3, 4};                            /* two complex numbers */
    const float f[2] = {5, 6};                                   /* one */
    const uint32_t w[8] = {'a', 'b', 'c', 'd', 0x00e9, 0, 0, 0}; /* "abcd", "é" */
    const char r[6] = {'x', 'y', 'z', 'q', 0, 0};
    uint8_t out[64];
    bool is_none = true;

    start_all(
        "{ \"name\": \"d\", \"type\": \"numpy\", \"shape\": [3], \"dtype\": \"float64\" },"
        "{ \"name\": \"s\", \"type\": \"numpy\", \"shape\": [2, 2], \"dtype\": \"int16\" },"
        "{ \"name\": \"c\", \"type\": \"numpy\", \"shape\": [2], \"dtype\": \"complex128\" },"
        "{ \"name\": \"f\", \"type\": \"numpy\", \"shape\": [1], \"dtype\": \"complex64\" },"
        "{ \"name\": \"w\", \"type\": \"numpy\", \"shape\": [2], \"dtype\": \"U4\" },"
        "{ \"name\": \"r\", \"type\": \"numpy\", \"shape\": [2], \"dtype\": \"S3\" }");

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_numpy(host, "d", &doubles, d, sizeof(d)));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_numpy(host, "s", &shorts, s, sizeof(s)));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_numpy(host, "c", &complexes, c, sizeof(c)));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_numpy(host, "f", &singles, f, sizeof(f)));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_numpy(host, "w", &words, w, sizeof(w)));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_numpy(host, "r", &raw, r, sizeof(r)));
    send_values();

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_numpy(guest, "d", &doubles, out, sizeof(d), &is_none));
    TEST_ASSERT_EQUAL_MEMORY(d, out, sizeof(d));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_numpy(guest, "s", &shorts, out, sizeof(s), &is_none));
    TEST_ASSERT_EQUAL_MEMORY(s, out, sizeof(s));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_numpy(guest, "c", &complexes, out, sizeof(c), &is_none));
    TEST_ASSERT_EQUAL_MEMORY(c, out, sizeof(c));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_numpy(guest, "f", &singles, out, sizeof(f), &is_none));
    TEST_ASSERT_EQUAL_MEMORY(f, out, sizeof(f));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_numpy(guest, "w", &words, out, sizeof(w), &is_none));
    TEST_ASSERT_EQUAL_MEMORY(w, out, sizeof(w));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_read_numpy(guest, "r", &raw, out, sizeof(r), &is_none));
    TEST_ASSERT_EQUAL_MEMORY(r, out, sizeof(r));
}

/* CPY-07: a topic with no host is no source; a source whose host stopped, or came back with other fields, says so:
 * opened again, it gives the new definition. */
static void test_a_source_without_its_host(void) {
    const uint8_t* block = NULL;
    size_t size = 0;

    TEST_ASSERT_EQUAL_HEX(IB_ERR_HOST_ABSENT, ib_bridge_source_open(name_a, &source));
    TEST_ASSERT_NULL(source);

    start_host(ALL_FIELDS);
    open_source();
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_bridge_source_read(source, &block, &size));

    stop_host();
    TEST_ASSERT_EQUAL_HEX(IB_ERR_HOST_ABSENT, ib_bridge_source_read(source, &block, &size));

    start_host(NONE_FIELDS);
    TEST_ASSERT_EQUAL_HEX(IB_ERR_HOST_ABSENT, ib_bridge_source_read(source, &block, &size));
    TEST_ASSERT_EQUAL_HEX(IB_ERR_HOST_ABSENT, ib_bridge_source_write(source, block, size));

    ib_bridge_source_close(source);
    source = NULL;
    open_source();
    TEST_ASSERT_NULL(strstr(ib_bridge_source_definition(source, NULL), "mtuple"));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_bridge_source_read(source, &block, &size));
}

/* CPY-08: a copy that stops is a host that is not there; a guest finds the copy that is made again. No copy is made of a
 * topic that a host of the machine has. */
static void test_a_copy_that_stops(void) {
    int64_t i = 0;
    bool is_none = false;

    start_all(ALL_FIELDS);
    send_values();
    TEST_ASSERT_EQUAL_INT64(-5, read_i(guest, "i"));

    ib_bridge_copy_stop(copy);
    copy = NULL;
    TEST_ASSERT_EQUAL_HEX(IB_ERR_HOST_ABSENT, ib_read_int(guest, "i", &i, &is_none));

    start_copy();
    send_values();
    TEST_ASSERT_EQUAL_INT64(-5, read_i(guest, "i"));

    /* The topic itself is hosted on this machine: its definition, unchanged, makes no copy. */
    ib_bridge_copy_t* second = NULL;
    size_t length = 0;
    const char* definition = ib_bridge_source_definition(source, &length);
    TEST_ASSERT_EQUAL_HEX(IB_ERR_ALREADY_HOSTED, ib_bridge_copy_start(definition, length, &second));
    TEST_ASSERT_NULL(second);
    TEST_ASSERT_EQUAL(0, count_temporary_files());
}

/* CPY-09: a block that is not one of this definition is refused whole: cut at any byte, too long, with another number
 * of fields, a wrong state or a wrong size. The copy keeps its values. */
static void test_wrong_blocks(void) {
    const uint8_t* block = NULL;
    size_t size = 0;

    start_all(ALL_FIELDS);
    send_values();
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_int(host, "i", 1234));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_bridge_source_read(source, &block, &size));

    uint8_t* wrong = malloc(size + 1);
    TEST_ASSERT_NOT_NULL(wrong);

    for (size_t cut = 0; cut < size; cut++) {
        memcpy(wrong, block, cut);
        TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_ARGUMENT, ib_bridge_copy_write(copy, wrong, cut));
    }

    memcpy(wrong, block, size);
    wrong[size] = 0;
    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_ARGUMENT, ib_bridge_copy_write(copy, wrong, size + 1)); /* one byte too many */

    memcpy(wrong, block, size);
    wrong[0]++;
    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_ARGUMENT, ib_bridge_copy_write(copy, wrong, size)); /* one field more */

    memcpy(wrong, block, size);
    wrong[4] = 2;
    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_ARGUMENT, ib_bridge_copy_write(copy, wrong, size)); /* a state that is none */

    memcpy(wrong, block, size);
    wrong[5] = 4;
    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_ARGUMENT, ib_bridge_copy_write(copy, wrong, size)); /* an int of 4 bytes */

    TEST_ASSERT_EQUAL_INT64_MESSAGE(-5, read_i(guest, "i"), "nothing of a refused block is written");

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_bridge_copy_write(copy, block, size));
    TEST_ASSERT_EQUAL_INT64(1234, read_i(guest, "i"));
    free(wrong);
}

/* CPY-10: a definition that is not one makes no copy, and leaves no temporary file. */
static void test_a_wrong_definition(void) {
    const char* not_json = "not a definition";
    const char* no_fields = "{ \"version\": 2, \"name\": \"nofields\" }";

    TEST_ASSERT_EQUAL_HEX(IB_ERR_SHAREDMEMORY, ib_bridge_copy_start(not_json, strlen(not_json), &copy));
    TEST_ASSERT_NULL(copy);
    TEST_ASSERT_NOT_EQUAL(0, strlen(ib_last_error_message()));
    TEST_ASSERT_EQUAL_HEX(IB_ERR_SHAREDMEMORY, ib_bridge_copy_start(no_fields, strlen(no_fields), &copy));
    TEST_ASSERT_NULL(copy);
    TEST_ASSERT_EQUAL_HEX(IB_ERR_SHAREDMEMORY, ib_bridge_copy_start("", 0, &copy));
    TEST_ASSERT_NULL(copy);

    TEST_ASSERT_EQUAL(0, count_temporary_files());
}

/* CPY-11: what a guest writes on the copy goes back to the topic, the same way (spec 4 §6). */
static void test_a_write_on_the_copy(void) {
    const uint8_t* block = NULL;
    size_t size = 0;

    start_all(ALL_FIELDS);
    send_values();

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_int(guest, "i", 4321));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_string(guest, "label", "from afar", 9));

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_bridge_copy_read(copy, &block, &size));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_bridge_source_write(source, block, size));

    TEST_ASSERT_EQUAL_INT64(4321, read_i(host, "i"));
    EXPECT_TEXT(host, "from afar");
    TEST_ASSERT_EQUAL_INT64_MESSAGE(-8, read_i(host, "small"), "the other fields keep their values");
}

/* CPY-12: with the request list: a guest asks for a topic that is not on its machine, the bridge sees it and makes the
 * copy, and the guest reads it at its next call, with nothing changed in its program; when the guest closes, the topic
 * is no longer wanted. */
static void test_with_the_request_list(void) {
    ib_bridge_wanted_t wanted = {0};
    int64_t i = 0;
    bool is_none = false;

    TEST_ASSERT_EQUAL_HEX_MESSAGE(IB_OK, ib_bridge_requests_start(&requests), ib_last_error_message());
    start_host(ALL_FIELDS);

    start_guest();
    TEST_ASSERT_EQUAL_HEX(IB_ERR_HOST_ABSENT, ib_read_int(guest, "i", &i, &is_none));

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_bridge_requests_read(requests, &wanted));
    TEST_ASSERT_EQUAL_size_t(1, wanted.count);
    TEST_ASSERT_EQUAL_STRING(name_b, wanted.names[0]);

    open_source();
    start_copy();
    send_values();
    TEST_ASSERT_EQUAL_INT64(-5, read_i(guest, "i"));

    ib_node_close(guest_node);
    guest_node = NULL;
    guest = NULL;
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_bridge_requests_read(requests, &wanted));
    TEST_ASSERT_EQUAL_size_t(0, wanted.count);
}

/* Tell which fields of a block have a value: one bit per field, the first field in the lowest. */
static unsigned fields_of(const uint8_t* block, size_t size) {
    unsigned result = 0;
    uint32_t count = 0;
    size_t at = 4;

    memcpy(&count, block, 4);
    for (uint32_t i = 0; i < count; i++) {
        uint32_t value_size = 0;
        TEST_ASSERT_TRUE(at + 5 <= size);
        if (block[at]) result |= 1u << i;
        memcpy(&value_size, block + at + 1, 4);
        at += 5 + value_size;
    }
    TEST_ASSERT_EQUAL_size_t(size, at);
    return result;
}

static unsigned source_changes(const uint8_t** block, size_t* size) {
    bool any = false;

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_bridge_source_changes(source, block, size, &any));
    unsigned fields = fields_of(*block, *size);
    TEST_ASSERT_EQUAL(fields != 0, any);
    return fields;
}

static unsigned copy_changes(const uint8_t** block, size_t* size) {
    bool any = false;

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_bridge_copy_changes(copy, block, size, &any));
    unsigned fields = fields_of(*block, *size);
    TEST_ASSERT_EQUAL(fields != 0, any);
    return fields;
}

/* CPY-13: the first changes of a source are every field that is not none; then only the fields that changed: a value, a
 * size alone; a value written again as it was is no change. Once forgotten, every field comes again. */
static void test_changes_of_a_source(void) {
    const uint8_t* block = NULL;
    size_t size = 0;
    const int16_t one[1] = {1}; /* the start of the default, [1, 2] */

    start_host(ALL_FIELDS);
    open_source();

    TEST_ASSERT_EQUAL_HEX(0x1fff, source_changes(&block, &size));
    TEST_ASSERT_EQUAL_HEX(0, source_changes(&block, &size));

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_int(host, "small", 3));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_list(host, "list", &LIST, one, 1));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_int(host, "i", -5));
    TEST_ASSERT_EQUAL_HEX(1u << 2 | 1u << 7, source_changes(&block, &size));
    TEST_ASSERT_EQUAL_HEX(0, source_changes(&block, &size));

    ib_bridge_source_forget(source);
    TEST_ASSERT_EQUAL_HEX(0x1fff, source_changes(&block, &size));

    /* A whole reading does not touch what is known. */
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_int(host, "i", 6));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_bridge_source_read(source, &block, &size));
    TEST_ASSERT_EQUAL_HEX(1, source_changes(&block, &size));

    stop_host();
    start_host(NONE_FIELDS);
    ib_bridge_source_close(source);
    source = NULL;
    open_source();
    TEST_ASSERT_EQUAL_HEX(0, source_changes(&block, &size));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_bool(host, "on", false));
    TEST_ASSERT_EQUAL_HEX(1u << 1, source_changes(&block, &size));
}

/* CPY-14: a new copy has no change to send, its numpy zeros included; nor has one that received values; then only what
 * its guest wrote. */
static void test_changes_of_a_copy(void) {
    const uint8_t* block = NULL;
    size_t size = 0;

    start_all(ALL_FIELDS);
    TEST_ASSERT_EQUAL_HEX(0, copy_changes(&block, &size));

    source_changes(&block, &size);
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_bridge_copy_write(copy, block, size));
    TEST_ASSERT_EQUAL_HEX(0, copy_changes(&block, &size));

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_int(guest, "small", 44));
    TEST_ASSERT_EQUAL_HEX(1u << 2, copy_changes(&block, &size));
    TEST_ASSERT_EQUAL_HEX(0, copy_changes(&block, &size));
}

/* CPY-15: a write of one field on the copy does not take the other fields of the topic back to older values, and the
 * topic sends back what it holds for this field, once (D-35); what the host wrote meanwhile goes to the copy too. The copy
 * sends nothing back of what it receives. */
static void test_no_roll_back_and_one_confirmation(void) {
    const uint8_t* block = NULL;
    size_t size = 0;

    start_all(ALL_FIELDS);
    source_changes(&block, &size);
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_bridge_copy_write(copy, block, size));

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_int(host, "i", 1000)); /* not sent yet */
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_string(guest, "label", "guest", 5));
    TEST_ASSERT_EQUAL_HEX(1u << 5, copy_changes(&block, &size));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_bridge_source_write(source, block, size));

    TEST_ASSERT_EQUAL_INT64(1000, read_i(host, "i"));
    EXPECT_TEXT(host, "guest");
    TEST_ASSERT_EQUAL_HEX_MESSAGE(1 | 1u << 5, source_changes(&block, &size), "the label is confirmed, i is sent");
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_bridge_copy_write(copy, block, size));
    TEST_ASSERT_EQUAL_INT64(1000, read_i(guest, "i"));
    EXPECT_TEXT(guest, "guest");

    TEST_ASSERT_EQUAL_HEX_MESSAGE(0, source_changes(&block, &size), "confirmed once");
    TEST_ASSERT_EQUAL_HEX_MESSAGE(0, copy_changes(&block, &size), "the copy sends back nothing of what it receives");
}

/* CPY-16: a block refused, or one with no value, changes nothing of what is known; a byte that is no bool is refused. */
static void test_what_is_known_after_a_refusal(void) {
    const uint8_t* block = NULL;
    size_t size = 0;
    uint8_t wrong[512];

    start_all(ALL_FIELDS);
    source_changes(&block, &size);
    TEST_ASSERT_TRUE(size < sizeof(wrong));
    memcpy(wrong, block, size);

    wrong[size] = 0;
    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_ARGUMENT, ib_bridge_copy_write(copy, wrong, size + 1));
    const size_t on = 4 + 3 * (5 + 8) + 5; /* the value of "on", after i, u and small */
    TEST_ASSERT_EQUAL_UINT8(1, wrong[on]);
    wrong[on] = 2;
    TEST_ASSERT_EQUAL_HEX(IB_ERR_INVALID_ARGUMENT, ib_bridge_copy_write(copy, wrong, size));
    TEST_ASSERT_EQUAL_HEX(0, copy_changes(&block, &size));

    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_write_int(guest, "i", -5)); /* what the refused block held */
    TEST_ASSERT_EQUAL_HEX(0, source_changes(&block, &size));
    TEST_ASSERT_EQUAL_HEX(IB_OK, ib_bridge_copy_write(copy, block, size)); /* no value in it */
    TEST_ASSERT_EQUAL_HEX(1, copy_changes(&block, &size));
}

int main(void) {
    setenv("IB_BRIDGE_PATH", "", 1); /* before any node: no test starts a bridge with the settings of the user */
    setenv("SM_CLEANUP_PATH", "", 1);
    sm_set_warning_handler(quiet, NULL);

    UNITY_BEGIN();
    RUN_TEST(test_the_copy_has_the_definition);
    RUN_TEST(test_a_new_copy_holds_none);
    RUN_TEST(test_every_type);
    RUN_TEST(test_none);
    RUN_TEST(test_full_and_shorter_values);
    RUN_TEST(test_numpy_types);
    RUN_TEST(test_a_source_without_its_host);
    RUN_TEST(test_a_copy_that_stops);
    RUN_TEST(test_wrong_blocks);
    RUN_TEST(test_a_wrong_definition);
    RUN_TEST(test_a_write_on_the_copy);
    RUN_TEST(test_with_the_request_list);
    RUN_TEST(test_changes_of_a_source);
    RUN_TEST(test_changes_of_a_copy);
    RUN_TEST(test_no_roll_back_and_one_confirmation);
    RUN_TEST(test_what_is_known_after_a_refusal);
    return UNITY_END();
}
