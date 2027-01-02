/*
 * file.h — internal: reads a node file and checks it; gives a plain description of it. Creates nothing.
 *
 * Spec: docs/spec/2 - JSON Files.md.
 * Internal: not installed. Knows neither the node module nor SharedMemory (docs/ARCHITECTURE.md).
 */
#ifndef IB_SRC_FILE_H
#define IB_SRC_FILE_H

#include <stddef.h>

#include "ironbark/error.h"

/* ---- Limits ---- */

/** The longest name of a node or of a topic: the limit of a SharedMemory name. */
#define IB_NAME_MAX_LENGTH 25

/** The largest JSON file read, in bytes: the limit SharedMemory gives to a schema file. */
#define IB_FILE_MAX_SIZE (16u * 1024u * 1024u)

/** The version of the node file format (spec 2 §2). */
#define IB_FILE_VERSION 2

/** The version of the SharedMemory schema format this IRONBark is built for: added to an inline definition (D-22). */
#define IB_SCHEMA_VERSION 2

/* ---- Types ---- */

/** A hosted topic of a node file. Exactly one of definition and path is given. */
typedef struct {
    char* name;       /* the key of the topic in "host" */
    char* definition; /* inline: the JSON text of the definition, with its name and version; otherwise NULL */
    char* path;       /* by path: the absolute path of the file of the definition; otherwise NULL */
} ib_file_host_t;

/** What a node file says. */
typedef struct {
    char* name;            /* the name of the node */
    ib_file_host_t* hosts; /* the hosted topics, in the order of the file */
    size_t host_count;
    char** guests; /* the names of the guest topics, in the order of the file */
    size_t guest_count;
} ib_file_t;

/* ---- Functions ---- */

/**
 * Read a node file and check it (spec 2 §2). Nothing is created: no shared memory, no file.
 * @param path The path of the node file.
 * @param file The description; to end with ib_file_free. Left untouched when the function fails.
 * @return IB_ERR_INVALID_FILE for a file that is missing, unreadable, too large, badly formed, or that breaks a rule of
 *         spec 2; IB_ERR_NAME_MISMATCH when the name in a definition differs from its key in "host"; IB_ERR_NO_MEMORY.
 *         ib_last_error_message says why.
 */
ib_err_t ib_file_read(const char* path, ib_file_t** file);

/**
 * End a description.
 * @param file The description; NULL is accepted.
 */
void ib_file_free(ib_file_t* file);

/** A JSON value of the parser (cJSON.h). */
struct cJSON;

/**
 * Read a whole JSON file and parse it: one JSON value, and nothing after it.
 * @param path The path of the file.
 * @param json The value; to end with cJSON_Delete. Left untouched when the function fails.
 * @return IB_ERR_INVALID_FILE for a file that is missing, unreadable, too large or badly formed; IB_ERR_NO_MEMORY.
 */
ib_err_t ib_file_parse(const char* path, struct cJSON** json);

/**
 * Check the file of a topic definition given by its path: it can be read, it is a JSON object, and its name is the one
 * expected (spec 2, Hosted topics). The rest of the definition is checked by SharedMemory when the topic is created.
 * @param path The path of the file of the definition.
 * @param name The name the topic has for its node.
 * @return IB_ERR_INVALID_FILE for a file that is missing, unreadable, too large, badly formed or without a name;
 *         IB_ERR_NAME_MISMATCH when its name differs from name.
 */
ib_err_t ib_file_check_definition(const char* path, const char* name);

/**
 * Tell whether a text is a valid name of a node or of a topic: `[a-zA-Z][a-zA-Z0-9_]*`, 1 to 25 characters.
 * @param name The text; NULL is not a valid name.
 * @return 1 if valid, 0 otherwise.
 */
int ib_file_name_is_valid(const char* name);

#endif /* IB_SRC_FILE_H */
