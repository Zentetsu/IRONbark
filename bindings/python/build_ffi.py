"""Build ironbark._core, the module through which Python calls the C library (cffi, "API mode").

Run by `pip install .` (setup.py names this file). Two parts:

ffi.cdef(...)
    What Python may call: C declarations, copied from project/ib/include/ironbark/ and from the
    headers of SharedMemory.

ffi.set_source(...)
    What is compiled: the C code of IRONBark and that of SharedMemory together, so that the module
    needs no other library, and flat.c, a few functions for this module only.

The C code of SharedMemory is in dependencies/sharedmemory, put there by
tools/fetch_sharedmemory.py; a source package carries it.

In ffi.cdef, `...` is cffi's own syntax: "the compiler knows the rest" — the value of a #define,
the other names of an enum, the other members of a struct. Nothing is typed twice: a value that
changes in a header changes here too.

After any change to this file, install again: `pip install -e .` — the module is compiled, not read
at import.
"""

import os
import sys

import cffi

# The paths are relative to the top of the repository, where setup.py runs.
IB_SRC = "project/ib/src"
SM = "dependencies/sharedmemory"
SM_SRC = f"{SM}/project/sm/src"
PLATFORM = "platform/macos.c" if sys.platform == "darwin" else "platform/linux.c"

if not os.path.isfile(f"{SM_SRC}/sharedmemory.c"):
    raise SystemExit(
        f"The C code of SharedMemory is not in {SM}. Put it there with:\n"
        "    python tools/fetch_sharedmemory.py\n"
        "and install again."
    )

# The JSON parser: IRONBark and SharedMemory have the same copy of it; one is compiled.
CJSON = f"{IB_SRC}/vendor/cjson/cJSON.c"

# What SharedMemory is compiled from: for the extension module (below), and for the sm_cleanup
# program (setup.py).
SM_SOURCES = [
    *(
        f"{SM_SRC}/{name}"
        for name in (
            "sharedmemory.c",
            "format/layout.c",
            "format/integrity.c",
            "format/utf8.c",
            "schema/schema.c",
            "schema/hash.c",
            "codec/codec.c",
            "sync/tierlock.c",
            "sync/seqlock.c",
            "lifecycle/lifecycle.c",
            "cleanup/cleanup.c",
            "report/report.c",
            PLATFORM,
        )
    ),
    CJSON,
]
SOURCES = [
    *(
        f"{IB_SRC}/{name}"
        for name in (
            "ironbark.c",
            "error/error.c",
            "file/file.c",
            "machine/machine.c",
            "node/node.c",
            "presence/presence.c",
            "request/request.c",
            "starter/starter.c",
            "status/status.c",
            "topic/topic.c",
        )
    ),
    *SM_SOURCES,
]
CLEANUP_MAIN = f"{SM}/project/tools/sm_cleanup/main.c"

# What the ib_bridge program is compiled from (setup.py), as in project/bridge/CMakeLists.txt.
BRIDGE_SRC = "project/bridge/src"
BRIDGE_SOURCES = [
    "project/tools/ib_bridge/main.c",
    *(
        f"{BRIDGE_SRC}/{name}/{name}.c"
        for name in (
            "requests",
            "measures",
            "definition",
            "values",
            "source",
            "copy",
            "digest",
            "proof",
            "wire",
            "net",
            "connection",
            "discovery",
            "event",
            "imports",
            "exports",
            "link",
        )
    ),
    *SOURCES,
]
SM_INCLUDE_DIRS = [f"{SM}/project/sm/include", SM_SRC, f"{IB_SRC}/vendor/cjson"]
# flat.c, beside this file, is included by the source of the module (set_source, below).
INCLUDE_DIRS = ["project/ib/include", IB_SRC, *SM_INCLUDE_DIRS, "bindings/python"]
BRIDGE_INCLUDE_DIRS = ["project/ib/include", IB_SRC, BRIDGE_SRC, *SM_INCLUDE_DIRS]
# The feature macro is the one the CMakeLists.txt of both projects give, so that every build compiles
# the same code: on macOS _POSIX_C_SOURCE hides functions that macos.c needs.
FEATURE_MACROS = (
    [("_DARWIN_C_SOURCE", "1")]
    if sys.platform == "darwin"
    else [("_POSIX_C_SOURCE", "200809L"), ("_XOPEN_SOURCE", "700")]
)
DEFINE_MACROS = [
    *FEATURE_MACROS,
    # The version of SharedMemory: of the commit in cmake/SharedMemory.cmake.
    ("SM_VERSION_MAJOR", "2"),
    ("SM_VERSION_MINOR", "0"),
    ("SM_VERSION_PATCH", "0"),
    # For the JSON parser, as in project/ib/CMakeLists.txt.
    ("ENABLE_LOCALES", None),
    ("CJSON_NESTING_LIMIT", "128"),
]
COMPILE_ARGS = ["-std=c11", "-fvisibility=hidden"]
LIBRARIES = [] if sys.platform == "darwin" else ["rt", "pthread"]

# The object that setup.py names: "bindings/python/build_ffi.py:ffi".
ffi = cffi.FFI()

ffi.cdef(
    """
    /* ---- sharedmemory/error.h ---- */
    #define SM_ERR_OK ...
    #define SM_ERR_NOT_FOUND ...
    #define SM_ERR_ALREADY_EXISTS ...
    #define SM_ERR_NOT_INITIALIZED ...
    #define SM_ERR_CLOSED ...
    #define SM_ERR_INVALID_STATE ...
    #define SM_ERR_PERMISSION ...
    #define SM_ERR_CLEANUP_FAILED ...
    #define SM_ERR_RESTARTING ...
    #define SM_ERR_ABANDONED ...
    #define SM_ERR_SYSTEM ...
    #define SM_ERR_PID_NAMESPACE ...
    #define SM_ERR_VERSION_MISMATCH ...
    #define SM_ERR_HASH_MISMATCH ...
    #define SM_ERR_INVALID_MAGIC ...
    #define SM_ERR_INVALID_SCHEMA ...
    #define SM_ERR_FIELD_NOT_FOUND ...
    #define SM_ERR_TYPE_MISMATCH ...
    #define SM_ERR_INVALID_DTYPE ...
    #define SM_ERR_SHAPE_MISMATCH ...
    #define SM_ERR_DUPLICATE_FIELD ...
    #define SM_ERR_INVALID_NAME ...
    #define SM_ERR_ENDIAN_MISMATCH ...
    #define SM_ERR_CORRUPTED_HEADER ...
    #define SM_ERR_CORRUPTED_DATA ...
    #define SM_ERR_SIZE_OVERFLOW ...
    #define SM_ERR_LOCK_TIMEOUT ...
    #define SM_ERR_LOCK_FAILED ...
    #define SM_ERR_PARTIAL_WRITE ...
    #define SM_ERR_TORN_READ ...
    #define SM_ERR_TORN_FIELD ...

    /* ---- sharedmemory/types.h ---- */
    typedef int sm_err_t;

    typedef enum {
        SM_DTYPE_UINT8, SM_DTYPE_UINT16, SM_DTYPE_UINT32, SM_DTYPE_UINT64,
        SM_DTYPE_INT8, SM_DTYPE_INT16, SM_DTYPE_INT32, SM_DTYPE_INT64,
        SM_DTYPE_FLOAT32, SM_DTYPE_FLOAT64, SM_DTYPE_COMPLEX64, SM_DTYPE_COMPLEX128,
        SM_DTYPE_UNICODE, SM_DTYPE_BYTES, ...
    } sm_dtype_tag_t;

    typedef enum {
        SM_TYPE_BOOL, SM_TYPE_INT, SM_TYPE_FLOAT, SM_TYPE_NUMPY, SM_TYPE_STRING,
        SM_TYPE_LIST, SM_TYPE_TUPLE, SM_TYPE_DICT, SM_TYPE_NONE, ...
    } sm_type_tag_t;

    typedef enum {
        SM_KIND_INT, SM_KIND_UINT, SM_KIND_BOOL, SM_KIND_FLOAT, SM_KIND_NUMPY, SM_KIND_LIST,
        SM_KIND_STRING, SM_KIND_DICT, SM_KIND_MIXED_LIST, SM_KIND_MIXED_TUPLE, ...
    } sm_kind_t;

    typedef struct {
        uint8_t dtype;
        uint32_t dtype_param;
        uint8_t ndim;
        uint64_t shape[64];
    } sm_numpy_desc_t;

    typedef struct {
        uint8_t type;
        uint8_t width;
        bool is_signed;
    } sm_list_desc_t;

    typedef struct {
        const void* data;
        size_t size;
        ...;
    } sm_borrow_t;

    typedef struct {
        sm_type_tag_t tag;
        uint8_t depth;
        bool is_key;
        sm_dtype_tag_t numeric;
        union {
            bool b;
            int64_t i;
            uint64_t u;
            double f;
        } value;
        const uint8_t* bytes;
        uint64_t size;
        uint32_t count;
        sm_numpy_desc_t numpy;
    } sm_element_t;

    typedef void (*sm_process_t)(const void* data, size_t size, void* context);

    typedef struct { ...; } sm_cursor_t;
    typedef struct { ...; } sm_writer_t;

    typedef struct {
        const char* field;
        sm_err_t err;
        ...;
    } sm_item_t;

    typedef struct {
        const char* field;
        sm_err_t err;
        bool is_none;
        size_t used;
        ...;
    } sm_slot_t;

    /* ---- dicts, lists and tuples without declared elements: the writer, the cursor ---- */
    sm_err_t sm_writer_begin(sm_writer_t* w, uint8_t* dst, size_t size, sm_type_tag_t field_type, uint32_t count);
    sm_err_t sm_put_none(sm_writer_t* w);
    sm_err_t sm_put_bool(sm_writer_t* w, bool value);
    sm_err_t sm_put_int(sm_writer_t* w, sm_dtype_tag_t numeric, int64_t value);
    sm_err_t sm_put_uint(sm_writer_t* w, sm_dtype_tag_t numeric, uint64_t value);
    sm_err_t sm_put_float(sm_writer_t* w, sm_dtype_tag_t numeric, double value);
    sm_err_t sm_put_string(sm_writer_t* w, const char* text, size_t length);
    sm_err_t sm_put_numpy(sm_writer_t* w, const sm_numpy_desc_t* desc, const void* data, size_t size);
    sm_err_t sm_put_container(sm_writer_t* w, sm_type_tag_t type, uint32_t count);
    sm_err_t sm_writer_end(sm_writer_t* w, size_t* used);

    sm_err_t sm_cursor_begin(sm_cursor_t* c, const uint8_t* src, size_t size, sm_type_tag_t field_type, uint32_t* count);
    sm_err_t sm_cursor_next(sm_cursor_t* c, sm_element_t* e, bool* done);

    /* ---- several fields together (items.h: small inline functions, called like any other) ---- */
    sm_item_t sm_item_int(const char* field, int64_t value);
    sm_item_t sm_item_uint(const char* field, uint64_t value);
    sm_item_t sm_item_bool(const char* field, bool value);
    sm_item_t sm_item_float(const char* field, double value);
    sm_item_t sm_item_numpy(const char* field, const sm_numpy_desc_t* desc, const void* data, size_t size);
    sm_item_t sm_item_list(const char* field, const sm_list_desc_t* desc, const void* values, uint32_t count);
    sm_item_t sm_item_string(const char* field, const char* text, size_t length);
    sm_item_t sm_item_dict(const char* field, const uint8_t* bytes, size_t size);
    sm_item_t sm_item_mixed_list(const char* field, const uint8_t* bytes, size_t size);
    sm_item_t sm_item_mixed_tuple(const char* field, const uint8_t* bytes, size_t size);

    sm_slot_t sm_slot_int(const char* field, int64_t* value);
    sm_slot_t sm_slot_uint(const char* field, uint64_t* value);
    sm_slot_t sm_slot_bool(const char* field, bool* value);
    sm_slot_t sm_slot_float(const char* field, double* value);
    sm_slot_t sm_slot_numpy(const char* field, const sm_numpy_desc_t* desc, void* data, size_t size);
    sm_slot_t sm_slot_list(const char* field, const sm_list_desc_t* desc, void* values, uint32_t max_count);
    sm_slot_t sm_slot_string(const char* field, char* buffer, size_t size);
    sm_slot_t sm_slot_dict(const char* field, uint8_t* buffer, size_t size);
    sm_slot_t sm_slot_mixed_list(const char* field, uint8_t* buffer, size_t size);
    sm_slot_t sm_slot_mixed_tuple(const char* field, uint8_t* buffer, size_t size);

    /* ---- ironbark/error.h ---- */
    #define IB_OK ...
    #define IB_ERR_HOST_ABSENT ...
    #define IB_ERR_ALREADY_HOSTED ...
    #define IB_ERR_UNKNOWN_TOPIC ...
    #define IB_ERR_UNKNOWN_FIELD ...
    #define IB_ERR_NAME_MISMATCH ...
    #define IB_ERR_INVALID_FILE ...
    #define IB_ERR_TOPIC_EXISTS ...
    #define IB_ERR_INVALID_NAME ...
    #define IB_ERR_SHAREDMEMORY ...
    #define IB_ERR_NO_MEMORY ...
    #define IB_ERR_INVALID_ARGUMENT ...
    typedef int ib_err_t;

    /* ---- ironbark/ironbark.h ---- */
    typedef struct ib_node ib_node_t;
    typedef struct ib_topic ib_topic_t;

    ib_err_t ib_node_load(const char* path, ib_node_t** node);
    ib_err_t ib_node_create(const char* name, ib_node_t** node);
    ib_err_t ib_node_close(ib_node_t* node);
    ib_err_t ib_node_host(ib_node_t* node, const char* name, const char* definition_path);
    ib_err_t ib_node_guest(ib_node_t* node, const char* name);
    ib_err_t ib_node_topic(ib_node_t* node, const char* name, ib_topic_t** topic);
    ib_err_t ib_topic_available(ib_topic_t* topic, bool* available);
    ib_err_t ib_topic_age(ib_topic_t* topic, double* seconds);
    ib_err_t ib_topic_delay(ib_topic_t* topic, double* seconds);
    ib_err_t ib_read_int(ib_topic_t* topic, const char* field, int64_t* value, bool* is_none);
    ib_err_t ib_write_int(ib_topic_t* topic, const char* field, int64_t value);
    ib_err_t ib_read_uint(ib_topic_t* topic, const char* field, uint64_t* value, bool* is_none);
    ib_err_t ib_write_uint(ib_topic_t* topic, const char* field, uint64_t value);
    ib_err_t ib_read_bool(ib_topic_t* topic, const char* field, bool* value, bool* is_none);
    ib_err_t ib_write_bool(ib_topic_t* topic, const char* field, bool value);
    ib_err_t ib_read_float(ib_topic_t* topic, const char* field, double* value, bool* is_none);
    ib_err_t ib_write_float(ib_topic_t* topic, const char* field, double value);
    ib_err_t ib_read_string(ib_topic_t* topic, const char* field, char* buffer, size_t size, size_t* length, bool* is_none);
    ib_err_t ib_write_string(ib_topic_t* topic, const char* field, const char* text, size_t length);
    ib_err_t ib_read_numpy(ib_topic_t* topic, const char* field, const sm_numpy_desc_t* desc, void* data, size_t size, bool* is_none);
    ib_err_t ib_write_numpy(ib_topic_t* topic, const char* field, const sm_numpy_desc_t* desc, const void* data, size_t size);
    ib_err_t ib_read_list(ib_topic_t* topic, const char* field, const sm_list_desc_t* desc, void* values, uint32_t max_count, uint32_t* count, bool* is_none);
    ib_err_t ib_write_list(ib_topic_t* topic, const char* field, const sm_list_desc_t* desc, const void* values, uint32_t count);
    ib_err_t ib_update_list(ib_topic_t* topic, const char* field, const sm_list_desc_t* desc, uint32_t first, const void* values, uint32_t count);
    ib_err_t ib_read_dict(ib_topic_t* topic, const char* field, uint8_t* buffer, size_t size, size_t* used, bool* is_none);
    ib_err_t ib_write_dict(ib_topic_t* topic, const char* field, const uint8_t* bytes, size_t size);
    ib_err_t ib_read_mixed_list(ib_topic_t* topic, const char* field, uint8_t* buffer, size_t size, size_t* used, bool* is_none);
    ib_err_t ib_write_mixed_list(ib_topic_t* topic, const char* field, const uint8_t* bytes, size_t size);
    ib_err_t ib_read_mixed_tuple(ib_topic_t* topic, const char* field, uint8_t* buffer, size_t size, size_t* used, bool* is_none);
    ib_err_t ib_write_mixed_tuple(ib_topic_t* topic, const char* field, const uint8_t* bytes, size_t size);
    ib_err_t ib_update_dict(ib_topic_t* topic, const char* field, const uint8_t* bytes, size_t size);
    ib_err_t ib_borrow_numpy(ib_topic_t* topic, const char* field, const sm_numpy_desc_t* desc, sm_borrow_t* borrow, bool* is_none);
    ib_err_t ib_release(ib_topic_t* topic, const sm_borrow_t* borrow);
    ib_err_t ib_process_numpy(ib_topic_t* topic, const char* field, const sm_numpy_desc_t* desc, sm_process_t process, void* context, void* buffer, size_t size, bool* is_none);
    ib_err_t ib_write_group(ib_topic_t* topic, sm_item_t* items, size_t count);
    ib_err_t ib_write_all(ib_topic_t* topic, sm_item_t* items, size_t count);
    ib_err_t ib_read_group(ib_topic_t* topic, sm_slot_t* slots, size_t count);
    ib_err_t ib_field_name(ib_topic_t* topic, uint16_t index, const char** name);
    ib_err_t ib_field_kind(ib_topic_t* topic, const char* field, sm_kind_t* kind, sm_type_tag_t* type);
    ib_err_t ib_numpy_desc(ib_topic_t* topic, const char* field, sm_numpy_desc_t* out);
    ib_err_t ib_list_desc(ib_topic_t* topic, const char* field, sm_list_desc_t* out, uint32_t* capacity);
    const char* ib_last_error_message(void);
    sm_err_t ib_last_sm_error(void);

    /* SharedMemory's own call, for ironbark.silence_warnings(): this module has its own copy of SharedMemory. */
    void sm_silence_warnings(bool silent);

    /* Calls the function of a Topic.process() (ironbark/_topic.py). */
    extern "Python" void ib_python_process(const void* data, size_t size, void* context);

    /* ---- flat.c: for this module only ---- */
    #define SM_MAX_DEPTH ...
    #define SMPY_NONE ...
    #define SMPY_FALSE ...
    #define SMPY_TRUE ...
    #define SMPY_INT ...
    #define SMPY_FLOAT ...
    #define SMPY_STRING ...
    #define SMPY_LIST ...
    #define SMPY_TUPLE ...
    #define SMPY_DICT ...
    #define SMPY_DONE ...
    #define SMPY_OTHER_WAY ...
    #define SMPY_REFUSED ...
    #define SMPY_MORE_WORK ...
    #define SMPY_MORE_ROOM ...
    #define SMPY_ENCODE ...
    #define SMPY_WRITE ...
    #define SMPY_UPDATE ...

    sm_err_t smpy_pickle(const uint8_t* bytes, size_t size, sm_type_tag_t type, uint8_t* dst,
                         size_t room, size_t* used, bool* plain);
    sm_err_t smpy_encode(uint8_t* dst, size_t size, sm_type_tag_t type, uint32_t top,
                         const uint8_t* kinds, uint32_t count, const int64_t* numbers,
                         const double* floats, const char* text, size_t* used);
    ib_err_t smpy_read(ib_topic_t* topic, const char* field, sm_type_tag_t type, uint8_t* bytes, size_t size,
                       size_t* stored, bool* is_none, uint8_t* dst, size_t room, size_t* used,
                       bool* plain, sm_err_t* refused);
    ib_err_t smpy_store(ib_topic_t* topic, const char* field, int how, sm_type_tag_t type,
                        const uint8_t* stream, size_t size, uint64_t* work, size_t work_count,
                        uint8_t* dst, size_t room, size_t* used, int* state);
    """
)

ffi.set_source(
    "ironbark._core",
    '#include "ironbark/ironbark.h"\n#include "flat.c"',
    sources=SOURCES,
    # Included and not compiled by itself: named here so that a change in it is compiled, also
    # where a build folder was left by a build before.
    depends=["bindings/python/flat.c"],
    include_dirs=INCLUDE_DIRS,
    define_macros=DEFINE_MACROS,
    extra_compile_args=COMPILE_ARGS,
    libraries=LIBRARIES,
)
