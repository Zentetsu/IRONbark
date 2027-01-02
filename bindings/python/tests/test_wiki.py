"""DOC-01 to DOC-11 — the pages of docs/wiki and README.md: what they show is run, so that it stays true.

How a page says what to do with a block of code
-----------------------------------------------
An HTML comment on the line before the block. GitHub does not show it. Every `python`, `json` and `c` block has one
(DOC-01); a block of another language (`console`, `text`, `mermaid`) is not run.

    <!-- test: run tutorial/monitor -->     python. Runs the block in the session `monitor` of the scenario `tutorial`.
    <!-- test: prints tutorial/monitor -->  text. What the last block of this session has printed.
    <!-- test: file tutorial/topic.json --> json. Writes the block in the folder of the scenario, where its sessions run.
    <!-- test: definition -->               json. The complete definition of a topic: a node hosts it.
    <!-- test: fields -->                   json. Fields of a definition, one per line: a node hosts a topic that has them.
    <!-- test: bridge.json -->              json. A complete ~/.ironbark/bridge.json: a node accepts it. No bridge is started.
    <!-- test: signature Node.host -->      python. The arguments of a method, or the type of a property, as in the package.
    <!-- test: program monitor -->          c. A complete program: compiled, and run with the others of its page.
    <!-- test: fragment -->                 c. Lines of a function that has a `node`, a `topic` and `err`: compiled.
    <!-- test: same path/of/a/file -->      any. To the letter a file of the repository, which a test of the C library uses.
    <!-- not tested: why -->                nothing is done with it.

A scenario is run from its first block to its last, in the order of the page. Each session is a Python process of its own,
so a host and its guest are two processes, as in the page. All of them end with the scenario.

- A block with the prompts of IPython (`In [1]:`) is compared with what it shows: what is printed, `Out[1]:`, or the last line
  of an exception. `...` stands for any text, and the spaces and ends of lines are not compared.
- A block without prompts runs whole, and raises nothing.
- `input()` waits until its session is used again, or until the end of the scenario: a host stays there for its guests.
- `time.sleep()` is short, and the fourth one in a block waits in the same way, then is a Ctrl-C: `while True` ends.

The names of the topics (TOPICS) are replaced by names of this test, in the code and in what it shows.
"""

import ast
import doctest
import inspect
import json
import os
import re
import select
import shutil
import subprocess
import sys
from pathlib import Path
from urllib.parse import unquote

import ironbark
import pytest

ROOT = Path(__file__).resolve().parents[3]
WIKI = ROOT / "docs" / "wiki"
PAGES = {page.name: page for page in [*sorted(WIKI.glob("*.md")), ROOT / "README.md"]}

if not WIKI.is_dir():  # a source package has the tests and not the pages
    pytest.skip("the pages are in the repository only", allow_module_level=True)

#: The names of topics that the pages use.
TOPICS = ("battery", "camera", "goal", "path")
TESTED_LANGUAGES = ("python", "json", "c")
ACTIONS = ("run", "prints", "file", "definition", "fields", "bridge.json", "signature", "program", "fragment", "same")

FENCE = re.compile(r"^```(\w*)\n(.*?)^```$", re.MULTILINE | re.DOTALL)
MARKER = re.compile(r"<!-- (test|not tested): (.+?) -->\n\Z")
PROMPT = re.compile(r"In \[(\d+)\]: ?(.*)")
CONTINUED = re.compile(r" *\.\.\.: ?(.*)")


class Block:
    """A block of code of a page, and what its comment says to do."""

    def __init__(self, page, text, match):
        self.language, self.code = match.groups()
        self.where = f"{page}:{text.count(chr(10), 0, match.start()) + 1}"
        marker = MARKER.search(text, 0, match.start())
        kind, said = marker.groups() if marker else (None, "")
        self.is_marked = marker is not None
        self.action, _, self.target = said.partition(" ") if kind == "test" else (None, "", "")
        self.scenario, _, self.name = self.target.partition("/")


def blocks_of(page):
    text = PAGES[page].read_text(encoding="utf-8")
    return [Block(page, text, match) for match in FENCE.finditer(text)]


BLOCKS = {page: blocks_of(page) for page in PAGES}


def those(action):
    """The blocks of an action, as parameters of a test: its name says the page and the line."""
    found = [block for blocks in BLOCKS.values() for block in blocks if block.action == action]
    return [pytest.param(block, id=block.where) for block in found]


SCENARIOS = {}
for _page, _blocks in BLOCKS.items():
    for _block in _blocks:
        if _block.action in ("run", "prints", "file"):
            SCENARIOS.setdefault(f"{_page}-{_block.scenario}", []).append(_block)


@pytest.fixture
def rename(new_name):
    """rename(text) replaces the names of the topics of the pages by names that nothing else uses."""
    names = {name: new_name() for name in TOPICS}
    pattern = re.compile(rf"\b({'|'.join(TOPICS)})\b")
    return lambda text: pattern.sub(lambda match: names[match.group()], text)


# ---- A session: one Python process that runs the blocks it is given ----

SESSION = r"""
import ast, builtins, json, os, sys, time, warnings

commands, answers = os.fdopen(os.dup(0)), os.fdopen(os.dup(1), "w")
printed = os.open("printed by " + sys.argv[1], os.O_RDWR | os.O_CREAT)
os.dup2(printed, 1)  # what the C library prints too
os.dup2(printed, 2)
sys.stdout.reconfigure(line_buffering=True)
seen = naps = 0
real_sleep = time.sleep


def answer(**what):
    global seen
    text = os.pread(printed, 1 << 20, seen)
    seen += len(text)
    answers.write(json.dumps({"printed": text.decode(), **what}) + "\n")
    answers.flush()


def wait(prompt=""):
    answer(waits=True)
    commands.readline()
    return ""


def sleep(seconds):
    global naps
    naps += 1
    if naps < 4:
        real_sleep(min(seconds, 0.05))
        return
    wait()
    raise KeyboardInterrupt


def show_warning(message, category, *_):
    print(f"{category.__name__}: {message}", file=sys.stderr)


builtins.input, time.sleep, warnings.showwarning = wait, sleep, show_warning
space = {"__name__": "__main__"}
for line in commands:
    naps, value, error, command = 0, None, None, json.loads(line)
    try:
        tree, last = ast.parse(command["code"]), None
        if command["shows_value"] and isinstance(tree.body[-1], ast.Expr):
            last = ast.Expression(tree.body.pop().value)
        exec(compile(tree, "<page>", "exec"), space)
        value = last and eval(compile(last, "<page>", "eval"), space)
    except BaseException as caught:
        error = f"{type(caught).__name__}: {caught}"
    answer(value=None if value is None else repr(value), error=error)
"""


class Session:
    """A session of a scenario."""

    def __init__(self, name, folder):
        environment = {**os.environ, "HOME": str(folder), "PYTHONWARNINGS": "always"}
        self.process = subprocess.Popen([sys.executable, "-c", SESSION, name], cwd=folder, env=environment, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        self.waits = False
        self.prompt = 0
        self.printed = ""

    def _ask(self, line):
        self.process.stdin.write(line + "\n")
        self.process.stdin.flush()
        ready, _, _ = select.select([self.process.stdout], [], [], 60)
        assert ready, "the block does not end"
        answer = json.loads(self.process.stdout.readline())
        self.waits = answer.get("waits", False)
        self.printed = answer["printed"]
        return answer

    def go_on(self):
        """Ends a block that waits in input() or in time.sleep()."""
        while self.waits:
            assert self._ask("").get("error") in (None, "KeyboardInterrupt: ")

    def run(self, code, shows_value=False):
        self.go_on()
        return self._ask(json.dumps({"code": code, "shows_value": shows_value}))

    def end(self):
        self.process.stdin.close()
        try:
            self.process.wait(timeout=30)
        finally:
            self.process.kill()
            self.process.stdout.close()


def same(expected, got):
    return doctest.OutputChecker().check_output(expected.strip() + "\n", got.strip() + "\n", doctest.ELLIPSIS | doctest.NORMALIZE_WHITESPACE)


def read_prompts(text):
    """Gives (number, code, what is shown) for each prompt of a block."""
    entries = []
    for line in text.splitlines():
        prompt, continued = PROMPT.fullmatch(line), CONTINUED.fullmatch(line)
        if prompt:
            entries.append((int(prompt[1]), [prompt[2]], []))
        elif continued and not entries[-1][2]:
            entries[-1][1].append(continued[1])
        else:
            entries[-1][2].append(line)
    return [(number, "\n".join(code), "\n".join(shown)) for number, code, shown in entries]


def run_block(session, code, where):
    if not code.startswith("In ["):
        answer = session.run(code)
        assert answer.get("error") is None, f"{where}: {answer}"
        return

    for number, line, shown in read_prompts(code):
        session.prompt += 1
        assert number == session.prompt, f"{where}: the number of a prompt"
        answer = session.run(line, shows_value=True)
        got = answer["printed"]
        if answer["value"] is not None:
            got += f"Out[{number}]: {answer['value']}"
        if answer["error"] is not None:
            got += answer["error"]
        assert same(shown, got), f"{where}: In [{number}]: {line}\n--- the page shows\n{shown}\n--- this run shows\n{got}"


# ---- The tests ----


@pytest.mark.parametrize("page", PAGES)
def test_doc01_every_block_says_how_it_is_tested(page):
    """Catches: a block added without a test, and without a reason; a comment with a wrong word."""
    for block in BLOCKS[page]:
        assert block.is_marked or block.language not in TESTED_LANGUAGES, f"{block.where}: no comment before this block"
        assert block.action is None or block.action in ACTIONS, f"{block.where}: {block.action}"
    text = PAGES[page].read_text(encoding="utf-8")
    assert text.count("<!-- test:") == sum(block.action is not None for block in BLOCKS[page]), "a comment that is before no block"


@pytest.mark.parametrize("blocks", SCENARIOS.values(), ids=SCENARIOS)
def test_doc02_the_examples(blocks, tmp_path, rename):
    """Catches: an example that does not run, or does not show what the page says."""
    sessions = {}
    try:
        for block in blocks:
            code = rename(block.code)
            if block.action == "file":
                path = tmp_path / rename(block.name)
                path.parent.mkdir(exist_ok=True)
                path.write_text(code)
            elif block.action == "prints":
                assert same(code, sessions[block.name].printed), f"{block.where}: this run prints\n{sessions[block.name].printed}"
            else:
                if block.name not in sessions:
                    sessions[block.name] = Session(block.name, tmp_path)
                run_block(sessions[block.name], code, block.where)
        for session in sessions.values():
            session.go_on()
    finally:
        for session in sessions.values():
            session.end()


@pytest.mark.parametrize("block", those("definition"))
def test_doc03_the_definitions(block, rename):
    """Catches: a definition that SharedMemory refuses."""
    definition = json.loads(rename(block.code))
    with ironbark.Node(name="host") as node:
        node.host(definition["name"], definition)
        assert node[definition["name"]].keys() == [field["name"] for field in definition["fields"]]


@pytest.mark.parametrize("block", those("fields"))
def test_doc04_the_fields(block, name):
    """Catches: a field that SharedMemory refuses."""
    fields = [json.loads(line) for line in block.code.splitlines()]
    with ironbark.Node(name="host") as node:
        node.host(name, {"version": 2, "name": name, "fields": fields})
        assert node[name].keys() == [field["name"] for field in fields]


@pytest.mark.parametrize("block", those("bridge.json"))
def test_doc05_the_file_of_the_machine(block, tmp_path):
    """Catches: a key that is refused. The program of the bridge is not there: a node that goes as far as looking for it has
    accepted the file."""
    folder = tmp_path / ".ironbark"
    folder.mkdir()
    (folder / "robot.key").write_text("a key\n")
    environment = {**os.environ, "HOME": str(tmp_path), "IB_BRIDGE_PATH": str(tmp_path / "nothing"), "IB_NODES_LOCK": str(tmp_path / "nodes")}

    def warning_with(text):
        (folder / "bridge.json").write_text(text)
        code = "import ironbark; ironbark.Node(name='a').close()"
        return subprocess.run([sys.executable, "-c", code], env=environment, capture_output=True, text=True, timeout=60).stderr

    if not warning_with("{}"):
        pytest.skip("a bridge runs on this machine: a node does not read the file")
    warning = warning_with(block.code)
    assert "The program" in warning and "can't be started" in warning, warning


@pytest.mark.parametrize("block", those("signature"))
def test_doc06_the_signatures(block):
    """Catches: an argument renamed, added or given another default in the package and not in the page."""
    public = ironbark
    for part in block.target.split("."):
        public = inspect.getattr_static(public, part)

    if isinstance(public, property):
        result = inspect.signature(public.fget).return_annotation
        assert block.code.strip() == f"topic.{public.fget.__name__} -> {result.__name__}"
        return

    (written,) = ast.parse(f"{block.code.strip()}: ...").body
    space = {}
    exec(f"def written({ast.unparse(written.args)}): ...", space)
    plain = [parameter.replace(annotation=inspect.Parameter.empty) for parameter in inspect.signature(public).parameters.values() if parameter.name != "self"]
    assert list(inspect.signature(space["written"]).parameters.values()) == plain
    assert written.name == public.__name__


def test_doc07_nothing_public_is_missing():
    """Catches: a method, an exception, a function of C, a key or an option that no page describes."""
    node, error, c_api, machines = (PAGES[page].read_text(encoding="utf-8") for page in ("Node.md", "IBError.md", "C-API.md", "Several-machines.md"))
    for owner in (ironbark.Node, ironbark.Topic):
        for name in vars(owner):
            assert name.startswith("_") or f"\n## {name}\n" in node, name
    for name in ironbark.errors.__all__:
        assert f"`{name}`" in error, name
    header = (ROOT / "project/ib/include/ironbark/ironbark.h").read_text()
    for name in re.findall(r"^IB_API .*?\b(ib_\w+)\(", header, re.MULTILINE):
        assert f"`{name}`" in c_api, name
    for name in re.findall(r"^#define (IB_\w+) 0x", (ROOT / "project/ib/include/ironbark/error.h").read_text(), re.MULTILINE):
        assert f"`{name}`" in error, name
    for key in ("group", "key_file", "port", "peers", "discovery", "stop_after"):
        assert f"`{key}`" in machines, key
    bridge = Path(ironbark.__file__).parent / "bin" / "ib_bridge"
    for option in set(re.findall(r"--[a-z-]+", subprocess.run([bridge, "--help"], capture_output=True, text=True, timeout=30).stdout)):
        assert f"`{option}" in machines, option


def anchors_of(path):
    """The anchors that GitHub gives to the titles of a page."""
    text = FENCE.sub("", path.read_text(encoding="utf-8"))
    titles = re.findall(r"^#+ (.+)$", text, re.MULTILINE)
    return {re.sub(r"[^\w\- ]", "", title.lower()).replace(" ", "-") for title in titles}


@pytest.mark.parametrize("page", PAGES)
def test_doc08_the_links(page):
    """Catches: a link to a page, a file or a title that is not there; a page that the side bar forgets."""
    text = FENCE.sub("", PAGES[page].read_text(encoding="utf-8"))
    for link in re.findall(r"\]\(<?([^)>]+)>?\)", text):
        ours = re.match(r"https://github\.com/Zentetsu/IRONbark/blob/main/(.+)", link)
        if ours:  # the wiki is a repository of its own: a page names the files of this one by their address
            assert (ROOT / unquote(ours[1])).is_file(), link
        if "://" in link:
            continue
        path, _, anchor = link.partition("#")
        assert page == "README.md" or "/" not in path, f"{link}: not a page of the wiki"
        target = (PAGES[page].parent / unquote(path)) if path else PAGES[page]
        assert target.is_file(), link
        assert not anchor or anchor in anchors_of(target), link
    if page == "_Sidebar.md":
        for name in PAGES:
            assert name in ("_Sidebar.md", "README.md") or f"({name})" in text, name


# ---- The C programs ----


@pytest.fixture(scope="session")
def build_options():
    """What the Python package is compiled from, and how: bindings/python/build_ffi.py says it."""
    compiler = os.environ.get("CC") or shutil.which("cc")
    if not compiler or not (ROOT / "dependencies" / "sharedmemory").is_dir():
        pytest.skip("no C compiler, or no sources of SharedMemory (tools/fetch_sharedmemory.py)")
    show = "import json, build_ffi as b; print(json.dumps([b.SOURCES, b.DEFINE_MACROS, b.LIBRARIES, b.SM_INCLUDE_DIRS[0], b.INCLUDE_DIRS]))"
    environment = {**os.environ, "PYTHONPATH": str(ROOT / "bindings" / "python")}
    done = subprocess.run([sys.executable, "-c", show], cwd=ROOT, env=environment, capture_output=True, text=True, check=True)
    sources, macros, libraries, sm_include, includes = json.loads(done.stdout)
    return {
        "compiler": compiler,
        "public": ["-std=c11", "-Wall", "-Wextra", "-Werror", "-Iproject/ib/include", f"-I{sm_include}"],
        "library": ["-std=c11", "-w", "-O1", *(f"-D{name}" + ("" if value is None else f"={value}") for name, value in macros), *(f"-I{folder}" for folder in includes)],
        "sources": sources,
        "libraries": [f"-l{name}" for name in libraries],
    }


def compile_c(options, *arguments):
    done = subprocess.run([options["compiler"], *map(str, arguments)], cwd=ROOT, capture_output=True, text=True, timeout=300)
    assert done.returncode == 0, done.stderr


def test_doc09_the_c_programs(build_options, tmp_path, rename):
    """Catches: a program of C-API.md that does not compile, or does not print what the page says. The first one is the host: it
    waits for Enter, and the others run meanwhile."""
    blocks = BLOCKS["C-API.md"]
    objects = tmp_path / "objects"
    objects.mkdir()
    sources = [ROOT / source for source in build_options["sources"]]
    done = subprocess.run([build_options["compiler"], *build_options["library"], *(f"-I{ROOT / flag[2:]}" for flag in build_options["library"] if flag.startswith("-I")), "-c", *sources], cwd=objects, capture_output=True, text=True, timeout=300)
    assert done.returncode == 0, done.stderr

    (tmp_path / rename("battery.json")).write_text(rename(next(block.code for block in blocks if block.action == "definition")))
    programs = [block for block in blocks if block.action == "program"]
    for block in programs:
        (tmp_path / f"{block.target}.c").write_text(rename(block.code))
        compile_c(build_options, *build_options["public"], tmp_path / f"{block.target}.c", *objects.glob("*.o"), *build_options["libraries"], "-o", tmp_path / block.target)

    host, *guests = (block.target for block in programs)
    with subprocess.Popen([tmp_path / host], cwd=tmp_path, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True) as process:
        ready, _, _ = select.select([process.stderr], [], [], 30)
        try:
            assert ready and process.stderr.readline() == "Enter to stop\n"
            for guest in guests:
                done = subprocess.run([tmp_path / guest], cwd=tmp_path, capture_output=True, text=True, timeout=30)
                assert done.returncode == 0, done.stderr
                shown = next(block.code for block in blocks if block.language == "text" and f"./{guest}\n" in block.code)
                assert same(rename(shown), f"$ ./{guest}\n{done.stdout}{done.stderr}"), done.stdout + done.stderr
            process.communicate("\n", timeout=30)
        finally:
            process.kill()
    assert process.returncode == 0


@pytest.mark.parametrize("block", those("fragment"))
def test_doc10_the_c_fragments(block, build_options, tmp_path):
    """Catches: a function or a type that does not exist; a wrong argument."""
    file = tmp_path / "fragment.c"
    file.write_text(f"#include <ironbark/ironbark.h>\n#include <stdio.h>\nvoid page(ib_node_t* node, ib_topic_t* topic, ib_err_t err) {{\n(void)node; (void)topic; (void)err;\n{block.code}}}\n")
    compile_c(build_options, *build_options["public"], "-Wno-unused-but-set-variable", "-fsyntax-only", file)


@pytest.mark.parametrize("block", those("same"))
def test_doc11_the_same_as_a_file(block):
    """Catches: a page that shows a file which a test builds (INS-02), and one of the two was changed alone."""
    assert block.code == (ROOT / block.target).read_text(encoding="utf-8"), f"{block.where}: not the same as {block.target}"
