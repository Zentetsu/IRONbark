/*
 * machine.c — reads the file of the machine, ~/.ironbark/bridge.json, and checks it. Starts nothing.
 *
 * Spec: docs/spec/4 - Remote Protocol.md, §2.
 */
#include "machine/machine.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "error/error.h"
#include "file/file.h"

/* ---- Helpers ---- */

static char* copy_text(const char* text) {
    size_t size = strlen(text) + 1;
    char* copy = malloc(size);

    if (copy) memcpy(copy, text, size);
    return copy;
}

static ib_err_t refuse_memory(const char* path) { return ib_error_refuse(IB_ERR_NO_MEMORY, "The file '%s': not enough memory", path); }

/* Give the path of the key file: "~/" is the home folder; what is relative is relative to the folder of the file of the
 * machine, and not to the folder the first node happened to be started from. */
static ib_err_t read_key_file(const cJSON* item, const char* path, ib_machine_t* machine) {
    if (!cJSON_IsString(item) || !item->valuestring[0]) return ib_error_refuse(IB_ERR_INVALID_FILE, "The file '%s': \"key_file\" is not the path of a file", path);

    const char* given = item->valuestring;
    const char* folder = "";
    size_t folder_length = 0;

    if (strncmp(given, "~/", 2) == 0) {
        folder = getenv("HOME");
        if (!folder || !folder[0]) return ib_error_refuse(IB_ERR_INVALID_FILE, "The file '%s': \"key_file\" is in the home folder, and HOME is not set", path);
        folder_length = strlen(folder);
        given++;
    } else if (given[0] != '/') {
        const char* slash = strrchr(path, '/');
        folder = path;
        folder_length = slash ? (size_t)(slash - path) + 1 : 0;
    }

    size_t size = folder_length + strlen(given) + 1;
    machine->key_file = malloc(size);
    if (!machine->key_file) return refuse_memory(path);

    memcpy(machine->key_file, folder, folder_length);
    memcpy(machine->key_file + folder_length, given, size - folder_length);
    return IB_OK;
}

static ib_err_t read_peers(const cJSON* peers, const char* path, ib_machine_t* machine) {
    if (!cJSON_IsArray(peers)) return ib_error_refuse(IB_ERR_INVALID_FILE, "The file '%s': \"peers\" is not a list", path);

    int count = cJSON_GetArraySize(peers);
    if (count == 0) return IB_OK;

    machine->peers = calloc((size_t)count, sizeof(*machine->peers));
    if (!machine->peers) return refuse_memory(path);

    const cJSON* item = NULL;
    cJSON_ArrayForEach(item, peers) {
        char host[IB_MACHINE_HOST_SIZE];
        uint16_t port = 0;

        if (!cJSON_IsString(item)) return ib_error_refuse(IB_ERR_INVALID_FILE, "The file '%s': an element of \"peers\" is not a text", path);
        if (ib_machine_read_address(item->valuestring, IB_MACHINE_DEFAULT_PORT, host, &port) != IB_OK)
            return ib_error_refuse(IB_ERR_INVALID_FILE, "The file '%s': in \"peers\", '%s' is not \"<host>\" or \"<host>:<port>\"", path, item->valuestring);

        machine->peers[machine->peer_count] = copy_text(item->valuestring);
        if (!machine->peers[machine->peer_count]) return refuse_memory(path);
        machine->peer_count++;
    }
    return IB_OK;
}

static ib_err_t read_machine(const cJSON* json, const char* path, ib_machine_t* machine) {
    if (!cJSON_IsObject(json)) return ib_error_refuse(IB_ERR_INVALID_FILE, "The file '%s' is not a JSON object", path);

    enum { GROUP, KEY_FILE, PORT, PEERS, DISCOVERY, STOP_AFTER, KEY_COUNT };
    static const char* const names[KEY_COUNT] = {"group", "key_file", "port", "peers", "discovery", "stop_after"};
    const cJSON* found[KEY_COUNT] = {NULL};
    const cJSON* item = NULL;

    /* An unknown key is refused: a "keyfile" that is let through would be a bridge without a key. */
    cJSON_ArrayForEach(item, json) {
        int key = 0;

        while (key < KEY_COUNT && strcmp(item->string, names[key]) != 0) key++;
        if (key == KEY_COUNT) return ib_error_refuse(IB_ERR_INVALID_FILE, "The file '%s': unknown key \"%s\"", path, item->string);
        if (found[key]) return ib_error_refuse(IB_ERR_INVALID_FILE, "The file '%s': the key \"%s\" is written twice", path, item->string);
        found[key] = item;
    }

    if (!found[GROUP]) return ib_error_refuse(IB_ERR_INVALID_FILE, "The file '%s' has no \"group\"", path);
    if (!cJSON_IsString(found[GROUP]) || !ib_file_name_is_valid(found[GROUP]->valuestring))
        return ib_error_refuse(IB_ERR_INVALID_FILE, "The file '%s': \"group\" is not a valid name of a group", path);
    machine->group = copy_text(found[GROUP]->valuestring);
    if (!machine->group) return refuse_memory(path);

    if (found[KEY_FILE]) {
        ib_err_t err = read_key_file(found[KEY_FILE], path, machine);
        if (err != IB_OK) return err;
    }
    if (found[PORT]) {
        double port = cJSON_IsNumber(found[PORT]) ? found[PORT]->valuedouble : -1;
        if (!(port >= 0 && port <= UINT16_MAX) || port != (double)(uint16_t)port) return ib_error_refuse(IB_ERR_INVALID_FILE, "The file '%s': \"port\" is not a port, 0 to 65535", path);
        machine->port = (uint16_t)port;
    }
    if (found[PEERS]) {
        ib_err_t err = read_peers(found[PEERS], path, machine);
        if (err != IB_OK) return err;
    }
    if (found[DISCOVERY]) {
        if (!cJSON_IsBool(found[DISCOVERY])) return ib_error_refuse(IB_ERR_INVALID_FILE, "The file '%s': \"discovery\" is neither true nor false", path);
        machine->discovery = cJSON_IsTrue(found[DISCOVERY]);
    }
    if (found[STOP_AFTER]) {
        double seconds = cJSON_IsNumber(found[STOP_AFTER]) ? found[STOP_AFTER]->valuedouble : -1;
        if (!(seconds >= 0 && seconds <= IB_MACHINE_STOP_AFTER_MAX))
            return ib_error_refuse(IB_ERR_INVALID_FILE, "The file '%s': \"stop_after\" is not a number of seconds, 0 to %d", path, IB_MACHINE_STOP_AFTER_MAX);
        machine->stop_after_ms = (int64_t)(seconds * 1000);
    }
    return IB_OK;
}

/* ---- Internal API ---- */

bool ib_machine_path(const char* name, char path[IB_MACHINE_PATH_SIZE]) {
    const char* home = getenv("HOME");

    if (!home || !home[0]) return false;
    return snprintf(path, IB_MACHINE_PATH_SIZE, "%s/%s/%s", home, IB_MACHINE_FOLDER, name) < IB_MACHINE_PATH_SIZE;
}

ib_err_t ib_machine_read(const char* path, ib_machine_t** machine) {
    ib_error_clear_message();

    cJSON* json = NULL;
    ib_err_t err = ib_file_parse(path, &json);
    if (err != IB_OK) return err;

    ib_machine_t* result = calloc(1, sizeof(*result));
    if (!result) {
        err = refuse_memory(path);
    } else {
        result->port = IB_MACHINE_DEFAULT_PORT;
        result->discovery = true;
        result->stop_after_ms = IB_MACHINE_DEFAULT_STOP_AFTER * 1000;
        err = read_machine(json, path, result);
    }
    cJSON_Delete(json);

    if (err != IB_OK) {
        ib_machine_free(result);
        return err;
    }

    *machine = result;
    return IB_OK;
}

void ib_machine_free(ib_machine_t* machine) {
    if (!machine) return;

    for (size_t i = 0; i < machine->peer_count; i++) free(machine->peers[i]);
    free(machine->peers);
    free(machine->key_file);
    free(machine->group);
    free(machine);
}

ib_err_t ib_machine_read_address(const char* text, uint16_t default_port, char host[IB_MACHINE_HOST_SIZE], uint16_t* port) {
    size_t length = strcspn(text, ":");
    unsigned long number = default_port;

    if (length == 0 || length >= IB_MACHINE_HOST_SIZE || strspn(text, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-_") != length)
        return ib_error_refuse(IB_ERR_INVALID_ARGUMENT, "'%s' is not the address of a peer", text);

    if (text[length] == ':') {
        const char* digits = text + length + 1;

        number = 0;
        for (size_t i = 0; digits[i] >= '0' && digits[i] <= '9' && number <= UINT16_MAX; i++) number = number * 10 + (unsigned long)(digits[i] - '0');
        if (digits[strspn(digits, "0123456789")] != '\0') number = 0;
    }
    if (number == 0 || number > UINT16_MAX) return ib_error_refuse(IB_ERR_INVALID_ARGUMENT, "'%s' has a wrong port", text);

    memcpy(host, text, length);
    host[length] = '\0';
    *port = (uint16_t)number;
    return IB_OK;
}
