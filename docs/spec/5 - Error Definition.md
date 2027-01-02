# Spec 5 — Error Definition

Every error of IRONBark, in C and in Python, and when it is given.

## 1. Rules

- In C, every function that can fail returns a code of type `ib_err_t` and gives its result through a pointer
  (D-23). Success is `IB_OK`, `0x0`. The hundreds give the category, as in SharedMemory: 1 connection, 2
  definition, 3 SharedMemory, 4 system. A read that fails leaves the value untouched.
- In Python, each code has one exception. All derive from `ironbark.IBError`, so `except ironbark.IBError`
  catches every error of IRONBark.
- The binding adds no error of its own: an exception is always the image of a C code.
- A call that creates a node or a topic and is refused also leaves a sentence that says why: `ib_last_error_message`
  in C (spec 6), the text of the exception in Python (D-28).

## 2. The errors

| Python | C | Value | Given when |
|---|---|---|---|
| `IBHostAbsentError` | `IB_ERR_HOST_ABSENT` | `0x100` | a field is read or written and the host is not there: never started, stopped, killed or restarting (spec 3) |
| `IBAlreadyHostedError` | `IB_ERR_ALREADY_HOSTED` | `0x101` | a node hosts a topic that a running host already has (spec 3) |
| `IBUnknownTopicError` | `IB_ERR_UNKNOWN_TOPIC` | `0x200` | a topic is asked from a node that neither hosts it nor is a guest of it |
| `IBUnknownFieldError` | `IB_ERR_UNKNOWN_FIELD` | `0x201` | a field that the topic does not have |
| `IBNameMismatchError` | `IB_ERR_NAME_MISMATCH` | `0x202` | the `name` in a definition differs from its key in `host` (spec 2) |
| `IBInvalidFileError` | `IB_ERR_INVALID_FILE` | `0x203` | a JSON file that is missing, unreadable or badly formed |
| `IBTopicExistsError` | `IB_ERR_TOPIC_EXISTS` | `0x204` | a topic is added to a node that has a topic of this name already, hosted or guest (D-30) |
| `IBInvalidNameError` | `IB_ERR_INVALID_NAME` | `0x205` | a name given by a call that is not a valid name of a node or of a topic, or that is one of the two names of the bridge (`ironbark_requests`, `ironbark_status`, spec 4). In a file, a wrong name is `IB_ERR_INVALID_FILE` |
| `MemoryError` (of Python) | `IB_ERR_NO_MEMORY` | `0x400` | the system gives no more memory |
| none: the binding always gives its arguments | `IB_ERR_INVALID_ARGUMENT` | `0x401` | a required argument is missing (a `NULL` pointer) |

`topic.available` and `ib_topic_available` never give `IBHostAbsentError`: an absent host is their answer `False`.
Neither do the age and the delay of a topic: without a number, their answer is 0. `topic.get(field, default=...)`
gives the default in place of `IBHostAbsentError` only; the other errors are raised.

## 3. Errors that come from SharedMemory

An error of SharedMemory that is none of the errors above (a value of the wrong type, a text too long for its
field...) reaches the program as one error of IRONBark that carries the original one (D-24):

| Python | C | Value | Carries |
|---|---|---|---|
| `IBSharedMemoryError` | `IB_ERR_SHAREDMEMORY` | `0x300` | the code and the message of SharedMemory |

In Python the original code is `error.sm_code` and the message of the exception contains SharedMemory's. In C,
`ib_last_sm_error()` gives the code of SharedMemory behind the last `IB_ERR_SHAREDMEMORY` of the thread
(spec 6). A program so deals with one family of errors, and IRONBark does not follow each change of SharedMemory's
list.

## 4. From a code of SharedMemory to a code of IRONBark

| SharedMemory returns | IRONBark gives |
|---|---|
| `SM_ERR_OK` | `IB_OK` |
| `SM_ERR_NOT_FOUND`, `SM_ERR_NOT_INITIALIZED`, `SM_ERR_CLOSED`, `SM_ERR_ABANDONED`, `SM_ERR_RESTARTING` | `IB_ERR_HOST_ABSENT` |
| `SM_ERR_ALREADY_EXISTS` | `IB_ERR_ALREADY_HOSTED` |
| `SM_ERR_FIELD_NOT_FOUND` | `IB_ERR_UNKNOWN_FIELD` |
| every other code | `IB_ERR_SHAREDMEMORY`; the code is kept for `ib_last_sm_error` |

The warnings of SharedMemory go to its warning handler and are never returned.

## 5. The bridge

An error of the network never reaches a node as an error of its own: the node sees "host not there" (spec 4).

Nor does a bridge that can't be started (a wrong `~/.ironbark/bridge.json`, a program that is not found): the node is
created, `ib_last_error_message` is empty, and one line per process, which starts with `ironbark: warning: `, is written on the
errors of the program (spec 4 §2). `IB_BRIDGE_PATH`, set and empty, starts no bridge and gives no warning.
