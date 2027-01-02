"""Only what pyproject.toml can't say: the three things compiled from C.

ironbark._core
    The C code of IRONBark and of SharedMemory, and its Python wrapper, by cffi
    (bindings/python/build_ffi.py).

ironbark/bin/sm_cleanup
    The cleanup utility of SharedMemory, which the first host of a machine starts, so that a Python
    user has it without building anything: ironbark/_runtime.py tells SharedMemory where it is.

ironbark/bin/ib_bridge
    The bridge, which the first node of a machine starts when the machine is in a group. For the
    same reason, and found the same way.
"""

import os
import sys

from setuptools import setup
from setuptools.command.build_ext import build_ext

HERE = os.path.dirname(os.path.abspath(__file__))

#: The programs of the package.
PROGRAMS = ("sm_cleanup", "ib_bridge")


class BuildExtAndPrograms(build_ext):
    """Build the extension module, then the programs next to it, in the package."""

    def _programs_dir(self):
        """Return the directory of the programs: `bin`, next to the extension module."""
        return os.path.join(os.path.dirname(self.get_ext_fullpath("ironbark._core")), "bin")

    def _build_program(self, name, sources, include_dirs, macros):
        """Compile and link one program."""
        # The list of C files and the options come from build_ffi: the same as for the module.
        import build_ffi

        objects = self.compiler.compile(
            sources,
            output_dir=os.path.join(self.build_temp, name),
            macros=[*build_ffi.DEFINE_MACROS, *macros],
            include_dirs=include_dirs,
            extra_postargs=build_ffi.COMPILE_ARGS,
        )
        self.compiler.link_executable(
            objects,
            name,
            output_dir=self._programs_dir(),
            libraries=build_ffi.LIBRARIES,
        )

    def run(self):
        """Build the extension module, then sm_cleanup and ib_bridge."""
        super().run()

        sys.path.insert(0, os.path.join(HERE, "bindings", "python"))
        try:
            import build_ffi
        finally:
            del sys.path[0]

        os.makedirs(self._programs_dir(), exist_ok=True)
        self._build_program(
            "sm_cleanup",
            [build_ffi.CLEANUP_MAIN, *build_ffi.SM_SOURCES],
            build_ffi.SM_INCLUDE_DIRS,
            [],
        )
        # The version it prints is the one of the package it is in.
        self._build_program(
            "ib_bridge",
            build_ffi.BRIDGE_SOURCES,
            build_ffi.BRIDGE_INCLUDE_DIRS,
            [("IB_BRIDGE_VERSION", f'"{self.distribution.get_version()}"')],
        )

    def get_outputs(self):
        """Return the files that the command makes: the programs too, to be installed."""
        programs = [os.path.join(self._programs_dir(), name) for name in PROGRAMS]
        return [*super().get_outputs(), *programs]


setup(
    cffi_modules=["bindings/python/build_ffi.py:ffi"],
    cmdclass={"build_ext": BuildExtAndPrograms},
)
