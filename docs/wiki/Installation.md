<!-- To check at the release: this section says what pip installs, and depends on what is on PyPI that day. -->
## Installing the library
Version 2 is a release candidate (`2.0.0rc1`). Once it is on PyPI:
```console
> pip install --pre IRONbark
```
For fields of type `numpy`:
```console
> pip install --pre "IRONbark[numpy]"
```
Without `--pre`, pip leaves release candidates aside and installs version 1. Until version 2 is on PyPI, install it
[from the sources](#from-the-sources).

The package is named `IRONbark` for pip, and `ironbark`, in lower case, in Python:
<!-- test: run check/shell -->
```python
import ironbark

print(ironbark.__version__)
```

## Requirements
- Linux or macOS. Windows is not supported.
- Python 3.10 or later.
- `cffi`: installed automatically.
- `numpy`: only for fields of type `numpy`.
- A C compiler, when pip has to compile the package (on macOS: `xcode-select --install`).

## Nothing else to install
SharedMemory does not have to be installed: its C code is compiled inside the package. If you also use the package
`sharedmemory` in your programs, the two do not disturb each other.

The package also holds two small programs. IRONBark starts them when they are needed:

| Program | What it does | When it is started |
|---|---|---|
| `sm_cleanup` | removes the shared memories left by programs that died | with the first hosted topic |
| `ib_bridge` | copies topics between machines | with a node, on a machine that has a file `~/.ironbark/bridge.json`: see [Several machines](Several-machines.md) |

Two environment variables change that. Set before the program starts, each gives the path of another copy of the
program. Set to an empty value, it says to start none:
```console
> export SM_CLEANUP_PATH=
> export IB_BRIDGE_PATH=
```

## Version 1 and version 2
Both versions have the same name for pip, so an environment holds one of them. `pip install "IRONbark<2"` keeps
version 1. See [Coming from version 1](Migration.md).

## From the sources
```console
> git clone -b main https://github.com/Zentetsu/IRONbark.git
> cd IRONbark
> python tools/fetch_sharedmemory.py
> pip install .
```
The third line downloads the C code of SharedMemory into the folder. It is needed once, and only for a copy made with
git.

## The C library alone
With CMake, 3.18 or later:
```console
> cmake -S . -B build
> cmake --build build
> cmake --install build --prefix ~/.local
```
Without `--prefix` the files go to `/usr/local`, and the last command needs `sudo`.

CMake uses the SharedMemory 2 that is installed on the machine. If there is none, it downloads it, builds it inside
`build`, and installs it with IRONBark. What is installed, under `~/.local` here:

| File | |
|---|---|
| `lib/libironbark.so` (`.dylib` on macOS) | the library |
| `include/ironbark/` | its header |
| `bin/ib_bridge` | the bridge |
| `lib/cmake/IRONBark/` | what `find_package(IRONBark)` reads |
| `lib/libsharedmemory.so`, `include/sharedmemory/`, `bin/sm_cleanup`, `lib/cmake/SharedMemory/` | SharedMemory, when it was downloaded |

On some systems the folder `lib` is `lib64`. A SharedMemory of another version that is already in the folder is not
replaced: nothing is installed, and the message says what to do.

How to use the library in a program: [C API](C-API.md).
