# 2 - JSON Files

IRONBark reads two kinds of JSON: the definition of a **topic**, and the description of a **node**.

## 1. Topic definition

One JSON defines one topic (D-15). The definition of a topic is a **SharedMemory 2 schema**, with no IRONBark key
added (D-22). The reference for its keys is the JSON Format spec of SharedMemory 2.

**In a file of its own**, the definition is complete, with its `name` and its `version`. The file can be used with
SharedMemory alone, without IRONBark.

```json
{
  "version": 2,
  "name": "camera",
  "fields": [
    { "name": "tick", "type": "int", "default": 0 },
    { "name": "state", "type": "string", "max_size": 32, "default": "idle" }
  ]
}
```

## 2. Node file

The node file names the node and lists its topics (D-21): the topics it hosts under `host`, the topics it is a
guest of under `guest`. Each may be empty. Topics can also be added by calls, with the same result.

```json
{
  "version": 2,
  "name": "test",
  "host": {
    "sender_1": {
      "fields": [{ "name": "tick", "type": "int", "default": 0 }]
    },
    "camera": "topics/camera.json"
  },
  "guest": ["other_topic"]
}
```

| Key | Required | Value |
|-----|----------|-------|
| `version` | yes | `2`, the version of the node file format. A file without it, or with another value, is refused. A 1.x file is recognised by its keys `sender` and `listener`, and the message says so |
| `name` | yes | the name of the node. Pattern: `[a-zA-Z][a-zA-Z0-9_]*`, 1 to 25 characters, as a SharedMemory name |
| `info` | no | a free text for the reader; IRONBark does not use it |
| `host` | no | the hosted topics; absent is the same as empty |
| `guest` | no | the topics the node is a guest of; absent is the same as empty |

Rules (agreed 2027-01-01), each one following SharedMemory's rule for its schema:

- **An unknown key is an error**, `IBInvalidFileError`: `"hots"` typed for `"host"` is reported and not ignored.
- **A file with neither `host` nor `guest` is accepted.** It gives a node with no topic, to which topics are added
  by calls (D-21). 1.x refused it.
- A key written twice is an error, and so is an `info` that is not a text.
- A JSON file is at most 16 MiB, the limit SharedMemory gives to a schema file.

Every breach of a rule of this section is `IBInvalidFileError`, except a name mismatch (`IBNameMismatchError`).

### Hosted topics

`host` is an object: each key is the name of a topic, and its value gives the definition in one of two ways (D-09):

- **inline**: an object, the definition itself, in the style of 1.x;
- **by path**: a string, the path of the topic's own file.

The definition is written the same way in both places, with one allowance: **inline, `name` and `version` may be
left out**. IRONBark adds them when it creates the shared memory of the topic:

| Key | Value added |
|-----|-------------|
| `name` | the key the topic has in `host` |
| `version` | the version of the SharedMemory schema format this IRONBark is built for |

**A `name` in a definition must equal its key in `host`**, inline or in a file. A different name is an error: the
node is not created, and the key does not win.

| In `host` | Result |
|-----------|--------|
| `"camera": "topics/camera.json"`, the file says `"name": "camera"` | accepted |
| `"camera": "topics/cam.json"`, the file says `"name": "front_cam"` | error |
| `"camera": { "fields": […] }` | accepted, named `camera` |
| `"camera": { "name": "front_cam", "fields": […] }` | error |
**A relative path is relative to the folder of the node file**, not to the folder the program was started from.
An absolute path is used as it is.

The name of a topic, in `host` and in `guest`, follows the pattern of the name of a node. A topic is hosted once.
The file of a definition given by path is checked when the node file is read: it must be there, be a JSON object,
and have its `name`. The rest of a definition is checked by SharedMemory when the topic is created.

### Guest topics

A guest needs no definition: `guest` gives the name of each topic. A topic hosted on another machine is listed
the same way, with nothing added (D-08): the bridge finds it.

A name is listed once in `guest`, and a topic the node hosts is not listed in `guest`.
