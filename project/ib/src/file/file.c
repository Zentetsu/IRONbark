/*
 * file.c — reads a node file and checks it; gives a plain description of it. Creates nothing.
 *
 * Spec: docs/spec/2 - JSON Files.md.
 */
#include "file/file.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "error/error.h"

/* ---- Small helpers ---- */

static char* copy_text(const char* text) {
    size_t size = strlen(text) + 1;
    char* copy = malloc(size);

    if (copy) memcpy(copy, text, size);
    return copy;
}

/* Check that the name in a definition, when there is one, is the key of the topic. */
static ib_err_t check_definition_name(const cJSON* definition, const char* name, const char* where, int required) {
    const cJSON* item = cJSON_GetObjectItemCaseSensitive(definition, "name");

    if (!item) {
        if (!required) return IB_OK;
        return ib_error_refuse(IB_ERR_INVALID_FILE, "%s: the definition has no \"name\"", where);
    }
    if (!cJSON_IsString(item)) return ib_error_refuse(IB_ERR_INVALID_FILE, "%s: \"name\" is not a text", where);

    if (strcmp(item->valuestring, name) != 0) return ib_error_refuse(IB_ERR_NAME_MISMATCH, "%s: the definition is named '%s', and its topic '%s'", where, item->valuestring, name);

    return IB_OK;
}

/* Give the absolute path of the folder of a file. The result is to free. */
static char* folder_of(const char* path) {
    const char* slash = strrchr(path, '/');
    char relative[PATH_MAX];

    if (!slash) {
        snprintf(relative, sizeof(relative), ".");
    } else if (slash == path) {
        snprintf(relative, sizeof(relative), "/");
    } else {
        if ((size_t)(slash - path) >= sizeof(relative)) return NULL;
        memcpy(relative, path, (size_t)(slash - path));
        relative[slash - path] = '\0';
    }

    return realpath(relative, NULL);
}

/* ---- The parts of a node file ---- */

static ib_err_t read_host(const cJSON* item, const char* folder, const char* node_path, ib_file_host_t* host) {
    const char* name = item->string;
    char where[PATH_MAX + 64];

    snprintf(where, sizeof(where), "The file '%s', topic '%s'", node_path, name);

    if (!ib_file_name_is_valid(name)) return ib_error_refuse(IB_ERR_INVALID_FILE, "%s: not a valid name of a topic", where);

    host->name = copy_text(name);
    if (!host->name) return ib_error_refuse(IB_ERR_NO_MEMORY, "%s: not enough memory", where);

    /* By path: relative to the folder of the node file (spec 2). */
    if (cJSON_IsString(item)) {
        const char* given = item->valuestring;
        size_t size = strlen(folder) + strlen(given) + 2;

        host->path = malloc(size);
        if (!host->path) return ib_error_refuse(IB_ERR_NO_MEMORY, "%s: not enough memory", where);

        if (given[0] == '/') {
            snprintf(host->path, size, "%s", given);
        } else {
            snprintf(host->path, size, "%s/%s", folder, given);
        }
        return ib_file_check_definition(host->path, name);
    }

    /* Inline: the definition itself; its name and its version may be left out, and are added (D-22). */
    if (cJSON_IsObject(item)) {
        ib_err_t err = check_definition_name(item, name, where, 0);
        if (err != IB_OK) return err;

        cJSON* complete = cJSON_Duplicate(item, 1);
        int ok = complete != NULL;

        if (ok && !cJSON_GetObjectItemCaseSensitive(complete, "name")) ok = cJSON_AddStringToObject(complete, "name", name) != NULL;
        if (ok && !cJSON_GetObjectItemCaseSensitive(complete, "version")) ok = cJSON_AddNumberToObject(complete, "version", IB_SCHEMA_VERSION) != NULL;
        if (ok) host->definition = cJSON_PrintUnformatted(complete);
        cJSON_Delete(complete);

        if (!host->definition) return ib_error_refuse(IB_ERR_NO_MEMORY, "%s: not enough memory", where);
        return IB_OK;
    }

    return ib_error_refuse(IB_ERR_INVALID_FILE, "%s: neither a definition (an object) nor the path of its file (a text)", where);
}

static int has_host(const ib_file_t* file, const char* name) {
    for (size_t i = 0; i < file->host_count; i++) {
        if (strcmp(file->hosts[i].name, name) == 0) return 1;
    }
    return 0;
}

static int has_guest(const ib_file_t* file, const char* name) {
    for (size_t i = 0; i < file->guest_count; i++) {
        if (strcmp(file->guests[i], name) == 0) return 1;
    }
    return 0;
}

static ib_err_t read_hosts(const cJSON* hosts, const char* folder, const char* path, ib_file_t* file) {
    if (!cJSON_IsObject(hosts)) return ib_error_refuse(IB_ERR_INVALID_FILE, "The file '%s': \"host\" is not an object", path);

    int count = cJSON_GetArraySize(hosts);
    if (count == 0) return IB_OK;

    file->hosts = calloc((size_t)count, sizeof(*file->hosts));
    if (!file->hosts) return ib_error_refuse(IB_ERR_NO_MEMORY, "The file '%s': not enough memory", path);

    const cJSON* item = NULL;
    cJSON_ArrayForEach(item, hosts) {
        if (has_host(file, item->string)) return ib_error_refuse(IB_ERR_INVALID_FILE, "The file '%s': the topic '%s' is hosted twice", path, item->string);

        /* Counted first: a host half read is freed with the others. */
        ib_file_host_t* host = &file->hosts[file->host_count++];
        ib_err_t err = read_host(item, folder, path, host);
        if (err != IB_OK) return err;
    }
    return IB_OK;
}

static ib_err_t read_guests(const cJSON* guests, const char* path, ib_file_t* file) {
    if (!cJSON_IsArray(guests)) return ib_error_refuse(IB_ERR_INVALID_FILE, "The file '%s': \"guest\" is not a list", path);

    int count = cJSON_GetArraySize(guests);
    if (count == 0) return IB_OK;

    file->guests = calloc((size_t)count, sizeof(*file->guests));
    if (!file->guests) return ib_error_refuse(IB_ERR_NO_MEMORY, "The file '%s': not enough memory", path);

    const cJSON* item = NULL;
    cJSON_ArrayForEach(item, guests) {
        if (!cJSON_IsString(item) || !ib_file_name_is_valid(item->valuestring))
            return ib_error_refuse(IB_ERR_INVALID_FILE, "The file '%s': an element of \"guest\" is not a valid name of a topic", path);

        const char* name = item->valuestring;
        if (has_guest(file, name)) return ib_error_refuse(IB_ERR_INVALID_FILE, "The file '%s': the topic '%s' is twice in \"guest\"", path, name);
        if (has_host(file, name)) return ib_error_refuse(IB_ERR_INVALID_FILE, "The file '%s': the topic '%s' is in \"host\" and in \"guest\"", path, name);

        file->guests[file->guest_count] = copy_text(name);
        if (!file->guests[file->guest_count]) return ib_error_refuse(IB_ERR_NO_MEMORY, "The file '%s': not enough memory", path);
        file->guest_count++;
    }
    return IB_OK;
}

static ib_err_t read_node(const cJSON* json, const char* folder, const char* path, ib_file_t* file) {
    if (!cJSON_IsObject(json)) return ib_error_refuse(IB_ERR_INVALID_FILE, "The file '%s' is not a JSON object", path);

    const cJSON* version = NULL;
    const cJSON* name = NULL;
    const cJSON* hosts = NULL;
    const cJSON* guests = NULL;
    const cJSON* info = NULL;
    const cJSON* item = NULL;

    /* Every key is looked at: an unknown one is refused, and so is one written twice. */
    cJSON_ArrayForEach(item, json) {
        const cJSON** known = NULL;

        if (strcmp(item->string, "version") == 0) {
            known = &version;
        } else if (strcmp(item->string, "name") == 0) {
            known = &name;
        } else if (strcmp(item->string, "host") == 0) {
            known = &hosts;
        } else if (strcmp(item->string, "guest") == 0) {
            known = &guests;
        } else if (strcmp(item->string, "info") == 0) {
            known = &info;
        } else if (strcmp(item->string, "sender") == 0 || strcmp(item->string, "listener") == 0) {
            /* Said before the version is looked for: a file of IRONbark 1 has these keys, and no "version". */
            return ib_error_refuse(IB_ERR_INVALID_FILE, "The file '%s' has the key \"%s\": is it a file of IRONbark 1?", path, item->string);
        } else {
            return ib_error_refuse(IB_ERR_INVALID_FILE, "The file '%s': unknown key \"%s\"", path, item->string);
        }

        if (*known) return ib_error_refuse(IB_ERR_INVALID_FILE, "The file '%s': the key \"%s\" is written twice", path, item->string);
        *known = item;

        if (known == &info && !cJSON_IsString(item)) return ib_error_refuse(IB_ERR_INVALID_FILE, "The file '%s': \"info\" is not a text", path);
    }

    if (!version) return ib_error_refuse(IB_ERR_INVALID_FILE, "The file '%s' has no \"version\": is it a file of IRONbark 1?", path);
    if (!cJSON_IsNumber(version) || version->valuedouble != IB_FILE_VERSION) return ib_error_refuse(IB_ERR_INVALID_FILE, "The file '%s': \"version\" is not %d", path, IB_FILE_VERSION);

    if (!name) return ib_error_refuse(IB_ERR_INVALID_FILE, "The file '%s' has no \"name\"", path);
    if (!cJSON_IsString(name) || !ib_file_name_is_valid(name->valuestring)) return ib_error_refuse(IB_ERR_INVALID_FILE, "The file '%s': \"name\" is not a valid name of a node", path);

    file->name = copy_text(name->valuestring);
    if (!file->name) return ib_error_refuse(IB_ERR_NO_MEMORY, "The file '%s': not enough memory", path);

    if (hosts) {
        ib_err_t err = read_hosts(hosts, folder, path, file);
        if (err != IB_OK) return err;
    }
    if (guests) {
        ib_err_t err = read_guests(guests, path, file);
        if (err != IB_OK) return err;
    }
    return IB_OK;
}

/* ---- Internal API ---- */

int ib_file_name_is_valid(const char* name) {
    if (!name) return 0;

    size_t length = strlen(name);
    if (length < 1 || length > IB_NAME_MAX_LENGTH) return 0;

    for (size_t i = 0; i < length; i++) {
        char c = name[i];
        int letter = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
        int other = (c >= '0' && c <= '9') || c == '_';

        if (!letter && !(i > 0 && other)) return 0;
    }
    return 1;
}

ib_err_t ib_file_parse(const char* path, cJSON** json) {
    FILE* file = fopen(path, "r");
    if (!file) return ib_error_refuse(IB_ERR_INVALID_FILE, "The file '%s' can't be opened: %s", path, strerror(errno));

    /* Grown as the file is read: most files are a few hundred bytes, the limit is 16 MiB. */
    size_t capacity = 4096;
    size_t length = 0;
    char* text = malloc(capacity);

    while (text) {
        length += fread(text + length, 1, capacity - length, file);
        if (length < capacity || length > IB_FILE_MAX_SIZE) break;

        capacity *= 2;
        char* larger = realloc(text, capacity);
        if (!larger) free(text);
        text = larger;
    }

    int failed = ferror(file);
    fclose(file);

    if (!text) return ib_error_refuse(IB_ERR_NO_MEMORY, "Not enough memory to read the file '%s'", path);

    if (failed) {
        free(text);
        return ib_error_refuse(IB_ERR_INVALID_FILE, "The file '%s' can't be read", path);
    }
    if (length > IB_FILE_MAX_SIZE) {
        free(text);
        return ib_error_refuse(IB_ERR_INVALID_FILE, "The file '%s' is larger than %u bytes", path, IB_FILE_MAX_SIZE);
    }

    /* The whole text must be one JSON value: what follows it is refused. */
    const char* end = NULL;
    cJSON* parsed = cJSON_ParseWithLengthOpts(text, length, &end, 0);
    if (parsed) {
        while (end < text + length && (*end == ' ' || *end == '\t' || *end == '\n' || *end == '\r')) end++;
        if (end != text + length) {
            cJSON_Delete(parsed);
            parsed = NULL;
        }
    }
    free(text);

    if (!parsed) return ib_error_refuse(IB_ERR_INVALID_FILE, "The file '%s' is not well-formed JSON", path);

    *json = parsed;
    return IB_OK;
}

ib_err_t ib_file_check_definition(const char* path, const char* name) {
    if (!path || !name) return ib_error_refuse(IB_ERR_INVALID_ARGUMENT, "No path or no name given for a definition");

    cJSON* json = NULL;
    ib_err_t err = ib_file_parse(path, &json);
    if (err != IB_OK) return err;

    char where[PATH_MAX + 32];
    snprintf(where, sizeof(where), "The file '%s'", path);

    if (!cJSON_IsObject(json)) {
        err = ib_error_refuse(IB_ERR_INVALID_FILE, "%s is not a JSON object", where);
    } else {
        /* A definition in a file of its own is complete: it has its name (spec 2 §1). */
        err = check_definition_name(json, name, where, 1);
    }

    cJSON_Delete(json);
    return err;
}

ib_err_t ib_file_read(const char* path, ib_file_t** file) {
    ib_error_clear_message();

    if (!path || !file) return ib_error_refuse(IB_ERR_INVALID_ARGUMENT, "No path or no result given for a node file");

    cJSON* json = NULL;
    ib_err_t err = ib_file_parse(path, &json);
    if (err != IB_OK) return err;

    char* folder = folder_of(path);
    ib_file_t* result = calloc(1, sizeof(*result));

    if (!result) {
        err = ib_error_refuse(IB_ERR_NO_MEMORY, "The file '%s': not enough memory", path);
    } else if (!folder) {
        err = ib_error_refuse(IB_ERR_INVALID_FILE, "The file '%s': its folder can't be found", path);
    } else {
        err = read_node(json, folder, path, result);
    }

    free(folder);
    cJSON_Delete(json);

    if (err != IB_OK) {
        ib_file_free(result);
        return err;
    }

    *file = result;
    return IB_OK;
}

void ib_file_free(ib_file_t* file) {
    if (!file) return;

    for (size_t i = 0; i < file->host_count; i++) {
        free(file->hosts[i].name);
        free(file->hosts[i].definition);
        free(file->hosts[i].path);
    }
    for (size_t i = 0; i < file->guest_count; i++) free(file->guests[i]);

    free(file->hosts);
    free(file->guests);
    free(file->name);
    free(file);
}
