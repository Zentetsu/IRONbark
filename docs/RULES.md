# IRONBark — Rules

The rules of this repository. They are the ones of SharedMemory-core, applied to IRONBark. A rule is changed here
first, then in the code.

## 1. Code

### C
- The library is written in C11 (D-03), formatted with the `.clang-format` of SharedMemory-core.
- Order in a file: enums and constants, then typedefs, then functions.
- Functions grouped under `/* ---- Section ---- */` headers.
- Comments: documentation comments, plus short notes that say why.

### Python
- PEP 8, lines of 99 characters at most.
- PEP 257 docstrings written the Google way (`Args`, `Returns`, `Raises`) on every public module, class and function.
- Checked with `ruff check` and `ruff format --check` at the top of the repository
  (rules `E`, `F`, `W`, `I`, `N`, `D`; target Python 3.10).
- Type hints on every public function.
- Comments: docstrings, plus short notes that say **why**. No comment that repeats what the code does, no history
  list at the top of a file (git keeps the history).
- Tests have their own layout: wide lines allowed, one docstring per test that says what the test catches.
- The binding holds no behaviour of its own: what it does is decided in the C library.

### Names
- The package is imported as `ironbark`, lower case.
- C: public names start with `ib_`, constants with `IB_`.
- Python errors are classes that end in `Error` and share one base class; each maps to one C error code.

## 2. Structure

```
IRONbark/
├── README.md
├── LICENSE
├── CMakeLists.txt
├── pyproject.toml          packaging, ruff and pytest settings
├── docs/
│   ├── RULES.md            this file
│   ├── DECISIONS.md        decisions, numbered D-nn
│   ├── ARCHITECTURE.md     the modules and what each one may call
│   ├── TEST_PLAN.md        every test: its ID and the bug it catches
│   ├── spec/               numbered specs, the reference for every expected value
│   └── wiki/               the pages for users
├── project/
│   ├── ib/                 the C library: include/ (public header) and src/ (one folder per module)
│   └── tests/              one C test program per module
└── bindings/
    └── python/             the package `ironbark` and its tests
```

- **Specs first.** A behaviour is written in `docs/spec/` before it is coded. When code and spec disagree, the spec
  is right, or the spec is corrected first.
- **Decisions are numbered.** An open question goes in `docs/DECISIONS.md` as `D-nn` with its choice on a `Decision:` line.
  Numbers are never reused.
- **One module, one responsibility.** `docs/ARCHITECTURE.md` says which module may call which; a module does not
  reach around that.
- **Each test has an ID** (three letters for the module, then a number) listed in `docs/TEST_PLAN.md` with what it
  catches. Each refused input is paired with the nearest accepted input.
- **Installation by `pip` or `conda` only.** A user never builds by hand.

## 3. Scope, compatibility and releases

- **Scope** (D-01, D-16, D-18): IRONBark 2.0 gives topics only, on one machine through SharedMemory 2 and across
  machines through its bridge. It is low level: when a function could be in IRONBark or in the program, it is in
  the program. No service, no action, no wake-up.
- **Compatibility with 1.x** (D-10): none. New names, new JSON, no alias. A program that is not ready stays on
  1.3.x, which works with SharedMemory 2.
- **Releases** (D-12): the PyPI project `IRONbark`, import `ironbark`, version 2.0.0 after release candidates,
  released from this repository, on the branch `main`. Version 1 stays on the branch `master`.
- **Order of the work** (2027-01-01): first the node library (C library, Python binding, tests, on one machine);
  then the bridge, whose remaining details of spec 4 are written at that moment.

## 4. Rules still to define

- Branches.
