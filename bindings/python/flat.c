/*
 * flat.c — for the Python module only: an encoded value in one call of C, not one call per element.
 *
 * Included by the source of ironbark._core (build_ffi.py); not a part of the library. It is flat.c of SharedMemory's own
 * binding, with a topic in place of the handle: only smpy_read and smpy_store differ.
 *
 * A dict, or a list or tuple without declared elements, is stored as encoded bytes (SharedMemory's
 * docs/spec/1 - Binary Layout.md §4).
 * The library reads them element by element with its cursor and writes them element by element with its writer. From
 * Python each of these calls costs more than the work it does, so the functions here do the loop in C:
 *
 *   smpy_pickle   the encoded bytes → the same value in the pickle format, which Python loads in one call
 *   smpy_read     a field read, then smpy_pickle, in one call
 *   smpy_store    the pickle that Python made of a value → the encoded bytes, written to a field if asked
 *   smpy_encode   a "flat" description of a Python value → the encoded bytes: for what smpy_store leaves
 *
 * Values that hold a numpy array or a numpy number are not handled here: Python then uses the cursor and the writer
 * itself (ironbark/_codec.py).
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "ironbark/ironbark.h"

/* ---- Reading: the encoded bytes as a pickle ---- */

/**
 * The opcodes of the pickle format that smpy_pickle writes: protocol 2 (PEP 307), which every Python reads. Only
 * these: none of them names or calls anything, so that loading the result can only build None, bools, ints, floats,
 * strings, lists, tuples and dicts, whatever the bytes of the segment are.
 */
enum {
    PICKLE_PROTO = 0x80, /* then the protocol: 2 */
    PICKLE_STOP = '.',   /* the end */
    PICKLE_NONE = 'N',
    PICKLE_TRUE = 0x88,
    PICKLE_FALSE = 0x89,
    PICKLE_INT32 = 'J',      /* then 4 bytes, little-endian, signed */
    PICKLE_LONG = 0x8a,      /* then the number of bytes, then the bytes: little-endian, two's complement */
    PICKLE_FLOAT = 'G',      /* then 8 bytes: a double, big-endian */
    PICKLE_STRING = 'X',     /* then the length on 4 bytes, little-endian, then the text, UTF-8 */
    PICKLE_MARK = '(',       /* the start of the elements of a container */
    PICKLE_EMPTY_LIST = ']', /* a list; its elements follow between PICKLE_MARK and PICKLE_APPENDS */
    PICKLE_APPENDS = 'e',
    PICKLE_EMPTY_DICT = '}', /* a dict; its keys and values follow between PICKLE_MARK and PICKLE_SETITEMS */
    PICKLE_SETITEMS = 'u',
    PICKLE_EMPTY_TUPLE = ')', /* a tuple without elements */
    PICKLE_TUPLE = 't'        /* a tuple of the elements since PICKLE_MARK */
};

/**
 * More opcodes, which smpy_store reads and smpy_pickle does not write: what Python's own pickler, at protocol 2,
 * writes for the same values.
 */
enum {
    PICKLE_INT8 = 'K',     /* an int of 1 byte, unsigned */
    PICKLE_INT16 = 'M',    /* an int of 2 bytes, unsigned, little-endian */
    PICKLE_APPEND = 'a',   /* one element for the list under it */
    PICKLE_SETITEM = 's',  /* one key and its value for the dict under them */
    PICKLE_TUPLE1 = 0x85,  /* a tuple of the last element */
    PICKLE_TUPLE2 = 0x86,  /* a tuple of the last 2 elements */
    PICKLE_TUPLE3 = 0x87,  /* a tuple of the last 3 elements */
    PICKLE_PUT = 'q',      /* remember the last value under a number of 1 byte */
    PICKLE_LONG_PUT = 'r', /* the same, a number of 4 bytes */
    PICKLE_GET = 'h',      /* the value remembered under a number of 1 byte, once more */
    PICKLE_LONG_GET = 'j'  /* the same, a number of 4 bytes */
};

/** Where smpy_pickle writes. Bytes past the room are counted and not written. */
typedef struct {
    uint8_t* dst;
    size_t room;
    size_t pos;
} smpy_out_t;

/**
 * Add one byte to the output.
 * @param out The output.
 * @param byte The byte.
 */
static void smpy_byte(smpy_out_t* out, uint8_t byte) {
    if (out->pos < out->room) {
        out->dst[out->pos] = byte;
    }
    out->pos++;
}

/**
 * Add the low bytes of a number to the output, the lowest first.
 * @param out The output.
 * @param value The number.
 * @param count How many bytes, 1 to 8.
 */
static void smpy_little_endian(smpy_out_t* out, uint64_t value, int count) {
    for (int i = 0; i < count; i++) {
        smpy_byte(out, (uint8_t)(value >> (8 * i)));
    }
}

/**
 * Add an int to the output.
 * @param out The output.
 * @param bits The value: an int64_t, or a uint64_t, as 64 bits.
 * @param is_unsigned Whether the bits are those of a uint64_t.
 */
static void smpy_int(smpy_out_t* out, uint64_t bits, bool is_unsigned) {
    bool negative = !is_unsigned && (int64_t)bits < 0;
    if (negative ? (int64_t)bits >= INT32_MIN : bits <= INT32_MAX) {
        smpy_byte(out, PICKLE_INT32);
        smpy_little_endian(out, bits, 4);
        return;
    }

    /* 8 bytes say an int64; a uint64 above its range needs a ninth, 0, to stay positive. */
    bool ninth = is_unsigned && bits > INT64_MAX;
    smpy_byte(out, PICKLE_LONG);
    smpy_byte(out, ninth ? 9 : 8);
    smpy_little_endian(out, bits, 8);
    if (ninth) {
        smpy_byte(out, 0);
    }
}

/**
 * Add the start of a container to the output.
 * @param out The output.
 * @param type The type of the container.
 * @param count Its number of elements; for a dict, of pairs.
 * @return The opcode that ends the container, to add after its last element; 0 if it has no element: nothing is then
 *         to be added.
 */
static uint8_t smpy_open(smpy_out_t* out, sm_type_tag_t type, uint32_t count) {
    if (type == SM_TYPE_TUPLE) {
        smpy_byte(out, count == 0 ? PICKLE_EMPTY_TUPLE : PICKLE_MARK);
        return count == 0 ? 0 : PICKLE_TUPLE;
    }

    smpy_byte(out, type == SM_TYPE_DICT ? PICKLE_EMPTY_DICT : PICKLE_EMPTY_LIST);
    if (count == 0) {
        return 0;
    }
    smpy_byte(out, PICKLE_MARK);

    return type == SM_TYPE_DICT ? PICKLE_SETITEMS : PICKLE_APPENDS;
}

/**
 * Write encoded bytes as the same value in the pickle format.
 * @param bytes The encoded value: what sm_read_dict, sm_read_mixed_list or sm_read_mixed_tuple gave.
 * @param size Its size.
 * @param type The type of the field: SM_TYPE_DICT, SM_TYPE_LIST or SM_TYPE_TUPLE.
 * @param dst The buffer that receives the pickle.
 * @param room Its size.
 * @param used Receives the size of the pickle. Above `room`: the buffer holds its first bytes only, and the call is
 *        to be done again with a larger one.
 * @param plain Receives false if the value is not one for this function: it holds a numpy array, or is 2 GB or more.
 *        The buffer and `used` then mean nothing.
 * @return The error code of the cursor; SM_ERR_CORRUPTED_DATA if the bytes end before the last element.
 */
static sm_err_t smpy_pickle(const uint8_t* bytes, size_t size, sm_type_tag_t type, uint8_t* dst, size_t room, size_t* used, bool* plain) {
    *used = 0;
    *plain = size <= INT32_MAX;
    if (!*plain) {
        return SM_ERR_OK;
    }

    sm_cursor_t cursor;
    uint32_t count = 0;
    sm_err_t err = sm_cursor_begin(&cursor, bytes, size, type, &count);
    if (err != SM_ERR_OK) {
        return err;
    }

    /* The containers that are open, the field itself at level 1: the elements that each still waits for, and the
     * opcode that ends it. */
    uint64_t left[SM_MAX_DEPTH + 1];
    uint8_t closing[SM_MAX_DEPTH + 1];
    int depth = 0;

    smpy_out_t out = {dst, room, 0};
    smpy_byte(&out, PICKLE_PROTO);
    smpy_byte(&out, 2);
    uint8_t close = smpy_open(&out, type, count);
    if (close != 0) {
        depth = 1;
        left[1] = type == SM_TYPE_DICT ? 2 * (uint64_t)count : count;
        closing[1] = close;
    }

    while (depth > 0) {
        sm_element_t e;
        bool done = false;
        err = sm_cursor_next(&cursor, &e, &done);
        if (err != SM_ERR_OK) {
            return err;
        }
        if (done) {
            return SM_ERR_CORRUPTED_DATA;
        }

        left[depth]--;
        switch (e.tag) {
            case SM_TYPE_NONE:
                smpy_byte(&out, PICKLE_NONE);
                break;
            case SM_TYPE_BOOL:
                smpy_byte(&out, e.value.b ? PICKLE_TRUE : PICKLE_FALSE);
                break;
            case SM_TYPE_INT:
                /* The four unsigned types come first in the enum. */
                smpy_int(&out, e.value.u, e.numeric <= SM_DTYPE_UINT64);
                break;
            case SM_TYPE_FLOAT: {
                uint64_t bits;
                memcpy(&bits, &e.value.f, sizeof bits);
                smpy_byte(&out, PICKLE_FLOAT);
                for (int shift = 56; shift >= 0; shift -= 8) {
                    smpy_byte(&out, (uint8_t)(bits >> shift));
                }
                break;
            }
            case SM_TYPE_STRING:
                smpy_byte(&out, PICKLE_STRING);
                smpy_little_endian(&out, e.size, 4);
                if (out.pos + e.size <= out.room) {
                    memcpy(out.dst + out.pos, e.bytes, (size_t)e.size);
                }
                out.pos += (size_t)e.size;
                break;
            case SM_TYPE_LIST:
            case SM_TYPE_TUPLE:
            case SM_TYPE_DICT:
                close = smpy_open(&out, e.tag, e.count);
                if (close != 0) {
                    if (depth == SM_MAX_DEPTH) {
                        return SM_ERR_CORRUPTED_DATA;
                    }
                    depth++;
                    left[depth] = e.tag == SM_TYPE_DICT ? 2 * (uint64_t)e.count : e.count;
                    closing[depth] = close;
                }
                break;
            default: /* a numpy array */
                *plain = false;
                return SM_ERR_OK;
        }

        while (depth > 0 && left[depth] == 0) {
            smpy_byte(&out, closing[depth]);
            depth--;
        }
    }

    smpy_byte(&out, PICKLE_STOP);
    *used = out.pos;

    return SM_ERR_OK;
}

/* ---- Writing: a Python value described element by element ---- */

/** What an element is, in the array `kinds` of smpy_encode. sharedmemory/_codec.py reads these values from the module. */
enum {
    SMPY_NONE = 0,
    SMPY_FALSE = 1,
    SMPY_TRUE = 2,
    SMPY_INT = 3,    /* numbers: the value */
    SMPY_FLOAT = 4,  /* floats: the value */
    SMPY_STRING = 5, /* numbers: the length of its text */
    SMPY_LIST = 6,   /* numbers: the number of elements */
    SMPY_TUPLE = 7,  /* numbers: the number of elements */
    SMPY_DICT = 8    /* numbers: the number of pairs */
};

/**
 * Encode a value from the description of its elements: what sm_writer_begin, one sm_put_* per element and
 * sm_writer_end do.
 * @param dst The buffer that receives the encoded bytes.
 * @param size Its size.
 * @param type The type of the field: SM_TYPE_DICT, SM_TYPE_LIST or SM_TYPE_TUPLE.
 * @param top The number of elements of the value itself; for a dict, of pairs.
 * @param kinds What each element is, in the order of the bytes, a container before what it holds: SMPY_NONE to
 *        SMPY_DICT. A Python int is stored as an int64.
 * @param count The number of elements.
 * @param numbers One entry per element that is an int (its value), a string (the length of its text) or a container
 *        (its number of elements or pairs), in the order of the elements; the others have none.
 * @param floats One entry per element that is a float, in the order of the elements.
 * @param text The texts of the strings, UTF-8, one after the other.
 * @param used Receives the size of the encoded bytes; with SM_ERR_SIZE_OVERFLOW, nothing useful.
 * @return What sm_writer_end returns: the first error of the writer, SM_ERR_SIZE_OVERFLOW when `dst` is too small.
 */
static sm_err_t smpy_encode(uint8_t* dst, size_t size, sm_type_tag_t type, uint32_t top, const uint8_t* kinds, uint32_t count, const int64_t* numbers, const double* floats, const char* text,
                            size_t* used) {
    sm_writer_t writer;
    sm_writer_begin(&writer, dst, size, type, top);

    /* The writer keeps its first error, which sm_writer_end reports: the codes of sm_put_* are not looked at. */
    for (uint32_t i = 0; i < count; i++) {
        switch (kinds[i]) {
            case SMPY_NONE:
                sm_put_none(&writer);
                break;
            case SMPY_FALSE:
            case SMPY_TRUE:
                sm_put_bool(&writer, kinds[i] == SMPY_TRUE);
                break;
            case SMPY_INT:
                sm_put_int(&writer, SM_DTYPE_INT64, *numbers++);
                break;
            case SMPY_FLOAT:
                sm_put_float(&writer, SM_DTYPE_FLOAT64, *floats++);
                break;
            case SMPY_STRING:
                sm_put_string(&writer, text, (size_t)*numbers);
                text += *numbers++;
                break;
            case SMPY_LIST:
                sm_put_container(&writer, SM_TYPE_LIST, (uint32_t)*numbers++);
                break;
            case SMPY_TUPLE:
                sm_put_container(&writer, SM_TYPE_TUPLE, (uint32_t)*numbers++);
                break;
            case SMPY_DICT:
                sm_put_container(&writer, SM_TYPE_DICT, (uint32_t)*numbers++);
                break;
            default:
                return SM_ERR_TYPE_MISMATCH;
        }
    }

    return sm_writer_end(&writer, used);
}

/**
 * Read an encoded field and write its value in the pickle format: ib_read_dict, ib_read_mixed_list or
 * ib_read_mixed_tuple, then smpy_pickle, in one call.
 * @param topic The topic.
 * @param field The field to read.
 * @param type The type of the field, which says which function reads it: SM_TYPE_DICT, SM_TYPE_LIST or SM_TYPE_TUPLE.
 * @param bytes The buffer that receives the encoded value.
 * @param size Its size.
 * @param stored Receives the size of the encoded value. Above `size` with SM_ERR_SIZE_OVERFLOW: the size to give.
 * @param is_none Receives whether the value is None: there is then no pickle.
 * @param dst The buffer that receives the pickle.
 * @param room Its size.
 * @param used As smpy_pickle. The encoded value is in `bytes`: smpy_pickle can be called again on it.
 * @param plain As smpy_pickle.
 * @param refused Receives the code of smpy_pickle: SM_ERR_OK, or why the bytes are not a value of this type. Apart from
 *        the code of the read: the codes of SharedMemory and those of IRONBark are two lists.
 * @return The error code of the read.
 */
static ib_err_t smpy_read(ib_topic_t* topic, const char* field, sm_type_tag_t type, uint8_t* bytes, size_t size, size_t* stored, bool* is_none, uint8_t* dst, size_t room, size_t* used, bool* plain,
                          sm_err_t* refused) {
    *used = 0;
    *plain = true;
    *refused = SM_ERR_OK;

    ib_err_t err = IB_ERR_INVALID_ARGUMENT;
    switch (type) {
        case SM_TYPE_DICT:
            err = ib_read_dict(topic, field, bytes, size, stored, is_none);
            break;
        case SM_TYPE_LIST:
            err = ib_read_mixed_list(topic, field, bytes, size, stored, is_none);
            break;
        case SM_TYPE_TUPLE:
            err = ib_read_mixed_tuple(topic, field, bytes, size, stored, is_none);
            break;
        default:
            break;
    }

    if (err != IB_OK || *is_none) {
        return err;
    }

    *refused = smpy_pickle(bytes, *stored, type, dst, room, used, plain);

    return IB_OK;
}

/* ---- Writing: the pickle of a value as encoded bytes ---- */

/** What smpy_store says beside its code. */
enum {
    SMPY_DONE = 0,      /* the code is the result of the call */
    SMPY_OTHER_WAY = 1, /* the value is not one for this function: nothing was written to the field */
    SMPY_REFUSED = 2,   /* the writer refuses the value, or cannot hold one of its ints: nothing was written */
    SMPY_MORE_WORK = 3, /* `work` is too small: nothing was written to the field */
    SMPY_MORE_ROOM = 4  /* `dst` is too small: nothing was written to the field */
};

/** What smpy_store does with the encoded bytes. */
enum {
    SMPY_ENCODE = 0, /* nothing more */
    SMPY_WRITE = 1,  /* ib_write_dict, ib_write_mixed_list or ib_write_mixed_tuple, as the type says */
    SMPY_UPDATE = 2  /* ib_update_dict */
};

/** On the stack of smpy_store: where the elements of a container start. */
#define SMPY_MARK UINT32_MAX

/** More bytes than the writer needs for one element, the text of a string apart, or for the start of a value. */
#define SMPY_MOST_BYTES 32

/**
 * One value of the pickle. The values are kept in a list, in the order of the encoded bytes: a container, then what
 * it holds. The pickle has them in another order, a tuple after its elements, and says the number of elements of a
 * container after them, where the writer wants it before.
 */
typedef struct {
    union {
        int64_t number; /* SMPY_INT */
        double real;    /* SMPY_FLOAT */
        uint64_t text;  /* SMPY_STRING: where its bytes are in the pickle */
    } value;
    uint32_t count; /* a container: its elements, for a dict its pairs; SMPY_STRING: its bytes */
    uint32_t next;  /* the value after this one, 0 after the last */
    uint32_t prev;  /* the value before this one, 0 before the first */
    uint8_t kind;   /* SMPY_NONE to SMPY_DICT */
} smpy_node_t;

_Static_assert(sizeof(smpy_node_t) == 3 * sizeof(uint64_t), "smpy_store shares `work` by this size");

/** The state of smpy_store while it reads the pickle. */
typedef struct {
    const uint8_t* stream; /* the pickle */
    size_t size;           /* its size */
    size_t at;             /* the next byte to read */
    smpy_node_t* nodes;    /* the values; nodes[0] is no value: its next is the first one, its prev the last one */
    uint32_t* stack;       /* the values that no container holds yet (their place in nodes), and marks */
    uint32_t* memo;        /* the values that the pickle may ask for once more, by their number */
    uint32_t room;         /* how many each of the three can hold */
    uint32_t count;        /* how many nodes are used */
    uint32_t depth;        /* how many entries the stack has */
    uint32_t memos;        /* how many values are remembered */
    int state;             /* SMPY_DONE while all is well */
} smpy_in_t;

/**
 * Take the next bytes of the pickle.
 * @param in The state.
 * @param count How many.
 * @return The bytes; NULL if the pickle ends before, and the state says SMPY_OTHER_WAY.
 */
static const uint8_t* smpy_take(smpy_in_t* in, size_t count) {
    if (in->state != SMPY_DONE || count > in->size - in->at) {
        if (in->state == SMPY_DONE) {
            in->state = SMPY_OTHER_WAY;
        }
        return NULL;
    }

    const uint8_t* bytes = in->stream + in->at;
    in->at += count;

    return bytes;
}

/**
 * Take the next bytes of the pickle as an unsigned number, little-endian.
 * @param in The state.
 * @param count How many bytes: 1 to 4.
 * @return The number; 0 if the pickle ends before, and the state says SMPY_OTHER_WAY.
 */
static uint32_t smpy_number(smpy_in_t* in, size_t count) {
    const uint8_t* bytes = smpy_take(in, count);
    uint32_t number = 0;
    for (size_t i = 0; bytes != NULL && i < count; i++) {
        number |= (uint32_t)bytes[i] << (8 * i);
    }

    return number;
}

/**
 * Add a value to the list, before another one.
 * @param in The state.
 * @param kind What the value is: SMPY_NONE to SMPY_DICT.
 * @param before The value that it comes before; 0 to put it last.
 * @return Its place in nodes; 0 if there is no room, and the state says SMPY_MORE_WORK.
 */
static uint32_t smpy_new(smpy_in_t* in, uint8_t kind, uint32_t before) {
    if (in->state != SMPY_DONE || in->count >= in->room) {
        if (in->state == SMPY_DONE) {
            in->state = SMPY_MORE_WORK;
        }
        return 0;
    }

    uint32_t index = in->count++;
    smpy_node_t* node = &in->nodes[index];
    node->kind = kind;
    node->count = 0;
    node->value.number = 0;
    node->prev = in->nodes[before].prev;
    node->next = before;
    in->nodes[node->prev].next = index;
    in->nodes[before].prev = index;

    return index;
}

/**
 * Put an entry on the stack.
 * @param in The state.
 * @param entry The place of a value in nodes, or SMPY_MARK.
 */
static void smpy_push(smpy_in_t* in, uint32_t entry) {
    if (in->state != SMPY_DONE) {
        return;
    }

    if (in->depth >= in->room) {
        in->state = SMPY_MORE_WORK;
        return;
    }

    in->stack[in->depth++] = entry;
}

/**
 * Add a value at the end of the list and put it on the stack: what most opcodes do.
 * @param in The state.
 * @param kind What the value is.
 * @return The value, to fill; NULL if there is no room.
 */
static smpy_node_t* smpy_value(smpy_in_t* in, uint8_t kind) {
    uint32_t index = smpy_new(in, kind, 0);
    if (index == 0) {
        return NULL;
    }

    smpy_push(in, index);

    return &in->nodes[index];
}

/**
 * Take the last values off the stack.
 * @param in The state.
 * @param count How many; negative: all those above the last mark, and the mark.
 * @param first Receives the oldest of them; 0 if there is none.
 * @return How many were taken; 0 too if the stack does not hold them, and the state says SMPY_OTHER_WAY.
 */
static uint32_t smpy_pop(smpy_in_t* in, int count, uint32_t* first) {
    *first = 0;
    if (in->state != SMPY_DONE) {
        return 0;
    }

    uint32_t base = in->depth;
    if (count < 0) {
        while (base > 0 && in->stack[base - 1] != SMPY_MARK) {
            base--;
        }
        if (base == 0) {
            in->state = SMPY_OTHER_WAY;
            return 0;
        }
    } else {
        for (int i = 0; i < count; i++) {
            if (base == 0 || in->stack[base - 1] == SMPY_MARK) {
                in->state = SMPY_OTHER_WAY;
                return 0;
            }
            base--;
        }
    }

    uint32_t taken = in->depth - base;
    if (taken > 0) {
        *first = in->stack[base];
    }
    in->depth = count < 0 ? base - 1 : base;

    return taken;
}

/**
 * Give the last values of the stack to the container under them: PICKLE_APPEND, PICKLE_APPENDS, PICKLE_SETITEM and
 * PICKLE_SETITEMS. In the list they already follow the container and what it held.
 * @param in The state.
 * @param kind What the container must be: SMPY_LIST or SMPY_DICT.
 * @param count How many values, as smpy_pop.
 */
static void smpy_fill(smpy_in_t* in, uint8_t kind, int count) {
    uint32_t first;
    uint32_t taken = smpy_pop(in, count, &first);
    if (in->state != SMPY_DONE) {
        return;
    }

    if (in->depth == 0 || in->stack[in->depth - 1] == SMPY_MARK || in->nodes[in->stack[in->depth - 1]].kind != kind || (kind == SMPY_DICT && taken % 2 != 0)) {
        in->state = SMPY_OTHER_WAY;
        return;
    }

    in->nodes[in->stack[in->depth - 1]].count += kind == SMPY_DICT ? taken / 2 : taken;
}

/**
 * Make a tuple of the last values of the stack: PICKLE_TUPLE and PICKLE_TUPLE1 to 3. In the list the tuple goes
 * before the first of them.
 * @param in The state.
 * @param count How many values, as smpy_pop.
 */
static void smpy_tuple(smpy_in_t* in, int count) {
    uint32_t first;
    uint32_t taken = smpy_pop(in, count, &first);
    uint32_t index = smpy_new(in, SMPY_TUPLE, first);
    if (index == 0) {
        return;
    }

    in->nodes[index].count = taken;
    smpy_push(in, index);
}

/**
 * Read the pickle into the list of its values.
 * @param in The state: stream, size, nodes, stack, memo and room are set.
 * @return The first value, which holds the others; 0 if the pickle is not one of a value for smpy_store, or if there
 *         is no room: the state says which.
 */
static uint32_t smpy_parse(smpy_in_t* in) {
    in->at = 0;
    in->count = 1;
    in->depth = 0;
    in->memos = 0;
    in->state = SMPY_DONE;
    in->nodes[0].next = in->nodes[0].prev = 0;

    while (in->state == SMPY_DONE) {
        const uint8_t* opcode = smpy_take(in, 1);
        if (opcode == NULL) {
            break;
        }

        smpy_node_t* node = NULL;
        const uint8_t* bytes = NULL;
        uint32_t number = 0;

        switch (*opcode) {
            case PICKLE_PROTO:
                smpy_take(in, 1);
                break;
            case PICKLE_NONE:
                smpy_value(in, SMPY_NONE);
                break;
            case PICKLE_TRUE:
                smpy_value(in, SMPY_TRUE);
                break;
            case PICKLE_FALSE:
                smpy_value(in, SMPY_FALSE);
                break;
            case PICKLE_INT8:
            case PICKLE_INT16:
            case PICKLE_INT32:
                number = smpy_number(in, *opcode == PICKLE_INT8 ? 1 : *opcode == PICKLE_INT16 ? 2 : 4);
                node = smpy_value(in, SMPY_INT);
                if (node != NULL) {
                    node->value.number = *opcode == PICKLE_INT32 ? (int64_t)(int32_t)number : (int64_t)number;
                }
                break;
            case PICKLE_LONG: {
                /* 0 to 8 bytes, little-endian, two's complement. More: not an int64, which the writer cannot hold. */
                number = smpy_number(in, 1);
                bytes = number <= 8 ? smpy_take(in, number) : NULL;
                if (bytes == NULL) {
                    in->state = in->state == SMPY_DONE ? SMPY_REFUSED : in->state;
                    break;
                }
                uint64_t bits = number > 0 && (bytes[number - 1] & 0x80) != 0 ? UINT64_MAX : 0;
                for (uint32_t i = 0; i < number; i++) {
                    bits = (bits & ~((uint64_t)0xFF << (8 * i))) | ((uint64_t)bytes[i] << (8 * i));
                }
                node = smpy_value(in, SMPY_INT);
                if (node != NULL) {
                    memcpy(&node->value.number, &bits, sizeof bits);
                }
                break;
            }
            case PICKLE_FLOAT: {
                bytes = smpy_take(in, 8);
                node = bytes != NULL ? smpy_value(in, SMPY_FLOAT) : NULL;
                if (node != NULL) {
                    uint64_t bits = 0;
                    for (int i = 0; i < 8; i++) {
                        bits = (bits << 8) | bytes[i];
                    }
                    memcpy(&node->value.real, &bits, sizeof bits);
                }
                break;
            }
            case PICKLE_STRING:
                number = smpy_number(in, 4);
                bytes = smpy_take(in, number);
                node = bytes != NULL ? smpy_value(in, SMPY_STRING) : NULL;
                if (node != NULL) {
                    node->value.text = (uint64_t)(bytes - in->stream);
                    node->count = number;
                }
                break;
            case PICKLE_EMPTY_LIST:
                smpy_value(in, SMPY_LIST);
                break;
            case PICKLE_EMPTY_DICT:
                smpy_value(in, SMPY_DICT);
                break;
            case PICKLE_EMPTY_TUPLE:
                smpy_value(in, SMPY_TUPLE);
                break;
            case PICKLE_MARK:
                smpy_push(in, SMPY_MARK);
                break;
            case PICKLE_APPEND:
                smpy_fill(in, SMPY_LIST, 1);
                break;
            case PICKLE_APPENDS:
                smpy_fill(in, SMPY_LIST, -1);
                break;
            case PICKLE_SETITEM:
                smpy_fill(in, SMPY_DICT, 2);
                break;
            case PICKLE_SETITEMS:
                smpy_fill(in, SMPY_DICT, -1);
                break;
            case PICKLE_TUPLE1:
            case PICKLE_TUPLE2:
            case PICKLE_TUPLE3:
                smpy_tuple(in, *opcode - PICKLE_TUPLE1 + 1);
                break;
            case PICKLE_TUPLE:
                smpy_tuple(in, -1);
                break;
            case PICKLE_PUT:
            case PICKLE_LONG_PUT:
                /* The pickler numbers what it remembers from 0, in order. */
                number = smpy_number(in, *opcode == PICKLE_PUT ? 1 : 4);
                if (in->state == SMPY_DONE && (number != in->memos || in->depth == 0 || in->stack[in->depth - 1] == SMPY_MARK)) {
                    in->state = SMPY_OTHER_WAY;
                } else if (in->state == SMPY_DONE && number >= in->room) {
                    in->state = SMPY_MORE_WORK;
                } else if (in->state == SMPY_DONE) {
                    in->memo[in->memos++] = in->stack[in->depth - 1];
                }
                break;
            case PICKLE_GET:
            case PICKLE_LONG_GET:
                /* The same object twice in the value. A string is written twice. A container may also be one that
                   holds itself: the other way deals with it. */
                number = smpy_number(in, *opcode == PICKLE_GET ? 1 : 4);
                if (in->state == SMPY_DONE && (number >= in->memos || in->nodes[in->memo[number]].kind != SMPY_STRING)) {
                    in->state = SMPY_OTHER_WAY;
                    break;
                }
                node = smpy_value(in, SMPY_STRING);
                if (node != NULL) {
                    node->value.text = in->nodes[in->memo[number]].value.text;
                    node->count = in->nodes[in->memo[number]].count;
                }
                break;
            case PICKLE_STOP:
                /* One value is left, the first of the list, and the pickle ends here. */
                if (in->depth != 1 || in->stack[0] == SMPY_MARK || in->stack[0] != in->nodes[0].next || in->at != in->size) {
                    in->state = SMPY_OTHER_WAY;
                    break;
                }
                return in->stack[0];
            default:
                /* Anything else: a numpy object, an instance of a class, bytes, a set... */
                in->state = SMPY_OTHER_WAY;
                break;
        }
    }

    return 0;
}

/**
 * Encode a value from the pickle that Python made of it (pickle.dumps, protocol 2), and write it to a field if asked:
 * what smpy_encode does from a description that Python builds element by element, then ib_write_dict or another.
 * Only for a value made of None, bools, ints, floats, strings, lists, tuples and dicts, of these exact types. For any
 * other value, and for one that the writer refuses, nothing is written to the field and `state` says so: Python then
 * encodes the value the other way, which gives the error.
 * @param topic The topic; not used with SMPY_ENCODE.
 * @param field The field to write; not used with SMPY_ENCODE.
 * @param how What to do with the encoded bytes: SMPY_ENCODE, SMPY_WRITE or SMPY_UPDATE.
 * @param type The type of the field: SM_TYPE_DICT, SM_TYPE_LIST or SM_TYPE_TUPLE. A list field takes a tuple, and a
 *        tuple field a list, as with smpy_encode.
 * @param stream The pickle.
 * @param size Its size.
 * @param work Memory for this call, as 64-bit words: 4 for each value of the pickle, and 8 more.
 * @param work_count How many words.
 * @param dst The buffer that receives the encoded bytes.
 * @param room Its size.
 * @param used Receives the size of the encoded bytes, when `state` is SMPY_DONE.
 * @param state Receives SMPY_DONE, or why nothing was done: SMPY_OTHER_WAY, SMPY_REFUSED, SMPY_MORE_WORK, SMPY_MORE_ROOM.
 * @return With SMPY_DONE: IB_OK for SMPY_ENCODE, else the code of the function that wrote the field. Otherwise
 *         nothing useful.
 */
static ib_err_t smpy_store(ib_topic_t* topic, const char* field, int how, sm_type_tag_t type, const uint8_t* stream, size_t size, uint64_t* work, size_t work_count, uint8_t* dst, size_t room, size_t* used,
                           int* state) {
    *used = 0;
    *state = SMPY_OTHER_WAY;
    if (size > UINT32_MAX || work_count / 4 > UINT32_MAX - 1) {
        return IB_OK;
    }

    smpy_in_t in;
    in.stream = stream;
    in.size = size;
    in.room = (uint32_t)(work_count / 4);
    in.nodes = (smpy_node_t*)work;
    in.stack = (uint32_t*)(work + 3 * (size_t)in.room);
    in.memo = in.stack + in.room;
    if (in.room < 2) {
        *state = SMPY_MORE_WORK;
        return IB_OK;
    }

    uint32_t root = smpy_parse(&in);
    if (root == 0) {
        *state = in.state;
        return IB_OK;
    }

    uint8_t kind = in.nodes[root].kind;
    bool fits = type == SM_TYPE_DICT ? kind == SMPY_DICT : (type == SM_TYPE_LIST || type == SM_TYPE_TUPLE) && (kind == SMPY_LIST || kind == SMPY_TUPLE);
    if (!fits) {
        return IB_OK;
    }

    /* The writer keeps its first error, which sm_writer_end reports: the codes of sm_put_* are not looked at. */
    sm_writer_t writer;
    uint64_t most = SMPY_MOST_BYTES;
    sm_writer_begin(&writer, dst, room, type, in.nodes[root].count);
    for (uint32_t at = in.nodes[root].next; at != 0; at = in.nodes[at].next) {
        const smpy_node_t* node = &in.nodes[at];
        most += SMPY_MOST_BYTES + (node->kind == SMPY_STRING ? node->count : 0);
        switch (node->kind) {
            case SMPY_NONE:
                sm_put_none(&writer);
                break;
            case SMPY_FALSE:
            case SMPY_TRUE:
                sm_put_bool(&writer, node->kind == SMPY_TRUE);
                break;
            case SMPY_INT:
                sm_put_int(&writer, SM_DTYPE_INT64, node->value.number);
                break;
            case SMPY_FLOAT:
                sm_put_float(&writer, SM_DTYPE_FLOAT64, node->value.real);
                break;
            case SMPY_STRING:
                sm_put_string(&writer, (const char*)stream + node->value.text, node->count);
                break;
            case SMPY_LIST:
                sm_put_container(&writer, SM_TYPE_LIST, node->count);
                break;
            case SMPY_TUPLE:
                sm_put_container(&writer, SM_TYPE_TUPLE, node->count);
                break;
            default:
                sm_put_container(&writer, SM_TYPE_DICT, node->count);
                break;
        }
    }

    sm_err_t err = sm_writer_end(&writer, used);
    if (err != SM_ERR_OK) {
        /* Too small, unless the buffer has more room than any value of these elements takes: the writer then
           refuses the value for another reason. */
        *state = err == SM_ERR_SIZE_OVERFLOW && room < most ? SMPY_MORE_ROOM : SMPY_REFUSED;
        return IB_OK;
    }

    *state = SMPY_DONE;
    if (how == SMPY_UPDATE) {
        return ib_update_dict(topic, field, dst, *used);
    }
    if (how != SMPY_WRITE) {
        return IB_OK;
    }
    if (type == SM_TYPE_DICT) {
        return ib_write_dict(topic, field, dst, *used);
    }

    return type == SM_TYPE_LIST ? ib_write_mixed_list(topic, field, dst, *used) : ib_write_mixed_tuple(topic, field, dst, *used);
}
