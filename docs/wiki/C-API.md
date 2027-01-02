IRONBark is a C library, and the Python package is built on it. This page shows the same host and guest as the
[Tutorial](Tutorial.md), in C, then lists the functions. A C program and a Python program can share a topic.

## Rules
- Every function that can fail returns a code of type `ib_err_t`, and gives its result through a pointer. `IB_OK` is
  success. The codes are in [IBError](IBError.md).
- A node and its topics are used by one thread, the one that created the node.
- No function waits: a call on a topic whose host is not there answers `IB_ERR_HOST_ABSENT` at once.
- There is one header, `ironbark/ironbark.h`.

## A host
The definition of the topic, `battery.json`:
<!-- test: definition -->
```json
{
    "version": 2,
    "name": "battery",
    "fields": [
        {"name": "level", "type": "int", "default": 100},
        {"name": "voltage", "type": "float"}
    ]
}
```
`monitor.c`:
<!-- test: program monitor -->
```c
#include <ironbark/ironbark.h>
#include <stdio.h>

int main(void) {
    ib_node_t* node;
    ib_topic_t* battery;

    if (ib_node_create("monitor", &node) != IB_OK || ib_node_host(node, "battery", "battery.json") != IB_OK) {
        fprintf(stderr, "%s\n", ib_last_error_message());
        return 1;
    }
    ib_node_topic(node, "battery", &battery);

    ib_write_int(battery, "level", 80);
    ib_write_float(battery, "voltage", 12.4);

    fprintf(stderr, "Enter to stop\n");
    getchar();
    ib_node_close(node);
    return 0;
}
```

## A guest
`display.c`:
<!-- test: program display -->
```c
#include <inttypes.h>
#include <ironbark/ironbark.h>
#include <stdio.h>

int main(void) {
    ib_node_t* node;
    ib_topic_t* battery;
    int64_t level = 0;
    bool is_none;

    if (ib_node_create("display", &node) != IB_OK || ib_node_guest(node, "battery") != IB_OK) {
        fprintf(stderr, "%s\n", ib_last_error_message());
        return 1;
    }
    ib_node_topic(node, "battery", &battery);

    ib_err_t err = ib_read_int(battery, "level", &level, &is_none);
    if (err == IB_OK)
        printf("level: %" PRId64 "\n", level);
    else if (err == IB_ERR_HOST_ABSENT)
        printf("the host is not there\n");
    else
        printf("error 0x%x\n", (unsigned)err);

    ib_node_close(node);
    return 0;
}
```
While `monitor` runs:
```text
$ ./display
level: 80
```
In place of `ib_node_create`, `ib_node_load("monitor.json", &node)` creates a node from its file: see [JSON](JSON.md).

## Building
Once the library is installed ([Installation](Installation.md)), in a CMake project:
<!-- test: same project/tests/install/consumer/CMakeLists.txt -->
```cmake
cmake_minimum_required(VERSION 3.18)
project(monitor LANGUAGES C)

find_package(IRONBark 2 CONFIG REQUIRED)

add_executable(monitor monitor.c)
target_link_libraries(monitor PRIVATE IRONBark::ironbark)
```
When the library is in a folder where CMake does not look, such as `~/.local`, name the folder:
`cmake -S . -B build -DCMAKE_PREFIX_PATH=~/.local`. SharedMemory is found with IRONBark.

Without CMake for the program:
```console
> gcc monitor.c -o monitor \
      -I ~/.local/include -L ~/.local/lib -l ironbark -l sharedmemory -Wl,-rpath,$HOME/.local/lib
```
On some systems the folder `lib` is `lib64`.

From C, two environment variables give the programs that the library starts, `SM_CLEANUP_PATH` and `IB_BRIDGE_PATH`.
Without them, `sm_cleanup` and `ib_bridge` are looked for in the folders of `PATH`: `~/.local/bin` must be one of them.

# The functions
Each function is described in the header,
[`ironbark.h`](https://github.com/Zentetsu/IRONbark/blob/main/project/ib/include/ironbark/ironbark.h).

## Node
| Function | |
|---|---|
| `ib_node_load` | creates a node from its JSON file |
| `ib_node_create` | creates a node with no topic |
| `ib_node_close` | closes the node and its topics |
| `ib_node_host` | creates a topic from the file of its definition, and hosts it |
| `ib_node_guest` | opens a topic as a guest, whether its host is there or not |
| `ib_node_topic` | gives a topic of the node; it is good until `ib_node_close` |

## State of a topic
| Function | |
|---|---|
| `ib_topic_available` | whether the host is there |
| `ib_topic_age` | how long ago the machine of the host was last heard, in seconds |
| `ib_topic_delay` | the longest time that the values take to another machine, in seconds |

The two times are explained in [How old is a value](Several-machines.md#how-old-is-a-value).

## Reading and writing a field
One function for each type. The first two arguments are the topic and the name of the field.

| Type of the field | Read | Write | Change a part |
|---|---|---|---|
| `int` | `ib_read_int` | `ib_write_int` | |
| `int`, with `"signed": false` | `ib_read_uint` | `ib_write_uint` | |
| `bool` | `ib_read_bool` | `ib_write_bool` | |
| `float` | `ib_read_float` | `ib_write_float` | |
| `string` | `ib_read_string` | `ib_write_string` | |
| `numpy` | `ib_read_numpy` | `ib_write_numpy` | |
| `list` or `tuple` with `elements` | `ib_read_list` | `ib_write_list` | `ib_update_list` |
| `dict` | `ib_read_dict` | `ib_write_dict` | `ib_update_dict` |
| `list` without `elements` | `ib_read_mixed_list` | `ib_write_mixed_list` | |
| `tuple` without `elements` | `ib_read_mixed_tuple` | `ib_write_mixed_tuple` | |

`is_none` tells whether the field was never written.

**A read that fails leaves a number untouched.** So a default is given before the call, and the code is not needed:
<!-- test: fragment -->
```c
int64_t level = 0;      /* the value if the host is not there */
bool is_none;

ib_read_int(topic, "level", &level, &is_none);
```
After a failed read of a string, an array, a list or a dict, the content of the buffer is not to be used.

**A string** is read into a buffer of the program:
<!-- test: fragment -->
```c
char state[32];
size_t length;
bool is_none;

err = ib_read_string(topic, "state", state, sizeof(state), &length, &is_none);
```

**A dict, and a list or a tuple without `elements`,** are read and written as bytes. SharedMemory has the functions that
make these bytes and walk through them: `sm_writer_begin`, `sm_put_int`..., `sm_cursor_begin`, `sm_cursor_next`. They are
in the header `sharedmemory/sharedmemory.h`, which `ironbark.h` includes.

## Several fields together
| Function | |
|---|---|
| `ib_read_group` | reads several fields of the same moment |
| `ib_write_group` | writes several fields as one change |
| `ib_write_all` | the same, with every field of the topic |

<!-- test: fragment -->
```c
sm_item_t items[] = {
    sm_item_int("level", 79),
    sm_item_float("voltage", 12.3),
};

err = ib_write_group(topic, items, 2);
```
A read takes an array of `sm_slot_t`, made in the same way with `sm_slot_int`, `sm_slot_float`...

## A numpy field without a copy
| Function | |
|---|---|
| `ib_borrow_numpy` | gives a read-only view of the shared memory itself |
| `ib_release` | gives it back, and tells whether a write happened meanwhile |
| `ib_process_numpy` | gives the array to a function, and calls it again if a write happened |

While a view is not released, a guest does not find a new host.

## The fields of a topic
| Function | |
|---|---|
| `ib_field_name` | the name of a field, by its position: to list them |
| `ib_field_kind` | its type |
| `ib_numpy_desc` | the dtype and the shape of a numpy field |
| `ib_list_desc` | the type of the elements of a list or tuple, and how many it can hold |

## Errors
| Function | |
|---|---|
| `ib_last_error_message` | why the last call that creates a node or a topic was refused, in a sentence |
| `ib_last_sm_error` | the code of SharedMemory behind the last `IB_ERR_SHAREDMEMORY` |

<!-- test: fragment -->
```c
err = ib_node_host(node, "battery", "battery.json");
if (err != IB_OK) fprintf(stderr, "0x%x: %s\n", (unsigned)err, ib_last_error_message());

err = ib_write_int(topic, "level", 80);
if (err == IB_ERR_SHAREDMEMORY) fprintf(stderr, "SharedMemory: 0x%x\n", (unsigned)ib_last_sm_error());
```

To stop the lines `sharedmemory warning ...`, call `sm_silence_warnings(true)`, a function of SharedMemory.

There is no function that reads with a default, and none that waits for a change: the program does both.
