"""Put the C code of SharedMemory in dependencies/sharedmemory, for the Python package.

    python tools/fetch_sharedmemory.py

Run once in the repository before `pip install .`, when a source package is made, and again when
the commit changes. The repository and the commit are those of cmake/SharedMemory.cmake, the one
place where they are written (docs/DECISIONS.md D-27).

With the environment variable IB_SHAREDMEMORY_SOURCE set to a local git checkout of SharedMemory,
the same commit is taken from it, without the network.

Only what the package is built from is kept: the library (project/sm), the cleanup utility
(project/tools/sm_cleanup) and the licence.
"""

import io
import os
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PIN = ROOT / "cmake" / "SharedMemory.cmake"
TARGET = ROOT / "dependencies" / "sharedmemory"

#: What is kept of SharedMemory. The licence of its JSON parser is inside project/sm.
KEPT = ["LICENSE", "project/sm", "project/tools/sm_cleanup"]


def read_pin(text: str) -> tuple[str, str]:
    """Read where SharedMemory comes from.

    Args:
        text: The content of cmake/SharedMemory.cmake.

    Returns:
        A pair (repository, commit): the URL, and the 40 digits of the commit.

    Raises:
        SystemExit: If one of them is not found.
    """
    values = []
    for name, pattern in (
        ("IB_SHAREDMEMORY_REPOSITORY", r"[^\s)]+"),
        ("IB_SHAREDMEMORY_COMMIT", r"[0-9a-f]{40}"),
    ):
        found = re.search(rf"^set\({name}\s+({pattern})\s*\)", text, re.MULTILINE)
        if found is None:
            raise SystemExit(f"{PIN}: no line set({name} ...)")
        values.append(found[1])

    return values[0], values[1]


def export(checkout: str, commit: str, target: Path) -> None:
    """Replace the target folder by the files kept of a commit.

    Args:
        checkout: A git repository that has the commit.
        commit: The commit.
        target: The folder to make.

    Raises:
        subprocess.CalledProcessError: If git fails; it has said why.
    """
    archive = subprocess.run(
        ["git", "-C", checkout, "archive", "--format=tar", commit, *KEPT],
        check=True,
        stdout=subprocess.PIPE,
    ).stdout

    if target.exists():
        shutil.rmtree(target)
    target.mkdir(parents=True)
    with tarfile.open(fileobj=io.BytesIO(archive)) as files:
        # The filter is in Python 3.12, and in the later versions of 3.10 and 3.11.
        if hasattr(tarfile, "data_filter"):
            files.extractall(target, filter="data")
        else:
            files.extractall(target)


def main() -> None:
    """Fetch the commit of cmake/SharedMemory.cmake."""
    repository, commit = read_pin(PIN.read_text(encoding="utf-8"))
    source = os.environ.get("IB_SHAREDMEMORY_SOURCE")

    try:
        if source:
            export(source, commit, TARGET)
        else:
            with tempfile.TemporaryDirectory(prefix="ironbark-") as clone:
                subprocess.run(
                    ["git", "clone", "--quiet", "--no-checkout", repository, clone], check=True
                )
                export(clone, commit, TARGET)
    except subprocess.CalledProcessError:
        sys.exit(f"SharedMemory {commit} could not be taken from {source or repository}")

    print(f"{TARGET}: SharedMemory {commit}, from {source or repository}")


if __name__ == "__main__":
    main()
