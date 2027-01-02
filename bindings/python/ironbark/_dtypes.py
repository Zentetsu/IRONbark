"""numpy dtypes ↔ the library's dtype tags.

See SharedMemory's docs/spec/2 - JSON Format.md (numpy), and sm_dtype_tag_t in its types.h.

This module imports numpy, and `ironbark` itself does not: import it inside the functions that
handle numpy fields, so that a program without numpy fields does not need numpy installed.

    numpy_dtype(tag, param)   the numpy dtype of a field
                              (SM_DTYPE_UINT8, 0) → uint8        (SM_DTYPE_UNICODE, 5) → <U5
    dtype_tag(dtype)          the reverse, for a write
                              float32 → (SM_DTYPE_FLOAT32, 0)    S4 → (SM_DTYPE_BYTES, 4)

`param` is the n of U{n} (characters) and S{n} (bytes); 0 for every other dtype.
"""

import numpy

from ironbark._core import lib
from ironbark.errors import sharedmemory_error

# The dtypes of a fixed size: the tag of each, and its name for numpy.
_NAMES = {
    lib.SM_DTYPE_UINT8: "uint8",
    lib.SM_DTYPE_UINT16: "uint16",
    lib.SM_DTYPE_UINT32: "uint32",
    lib.SM_DTYPE_UINT64: "uint64",
    lib.SM_DTYPE_INT8: "int8",
    lib.SM_DTYPE_INT16: "int16",
    lib.SM_DTYPE_INT32: "int32",
    lib.SM_DTYPE_INT64: "int64",
    lib.SM_DTYPE_FLOAT32: "float32",
    lib.SM_DTYPE_FLOAT64: "float64",
    lib.SM_DTYPE_COMPLEX64: "complex64",
    lib.SM_DTYPE_COMPLEX128: "complex128",
}
_TAGS = {numpy.dtype(name): tag for tag, name in _NAMES.items()}


def numpy_dtype(tag, param=0):
    """Return the numpy dtype of a dtype tag of the library.

    Args:
        tag: One of lib.SM_DTYPE_*.
        param: The n of U{n} or S{n}; not used for the other dtypes.

    Returns:
        A numpy.dtype.

    Raises:
        IBSharedMemoryError: If this version does not know the tag.
    """
    if tag == lib.SM_DTYPE_UNICODE:
        return numpy.dtype(f"U{param}")
    if tag == lib.SM_DTYPE_BYTES:
        return numpy.dtype(f"S{param}")
    if tag not in _NAMES:
        detail = f"The dtype tag {tag} is not one this version knows"
        raise sharedmemory_error(lib.SM_ERR_INVALID_DTYPE, detail)

    return numpy.dtype(_NAMES[tag])


def dtype_tag(dtype):
    """Return the dtype tag of the library for a numpy dtype.

    Args:
        dtype: A numpy dtype, or anything numpy.dtype accepts.

    Returns:
        A pair (tag, param): one of lib.SM_DTYPE_*, and the n of U{n} or S{n}, 0 for the other
        dtypes.

    Raises:
        IBSharedMemoryError: If a field cannot have the dtype: object, datetime64, float16, a
            structured dtype, or a byte order that is not the machine's.
    """
    dtype = numpy.dtype(dtype)
    if not dtype.isnative:
        detail = f"The dtype {dtype.str} is not in the machine's byte order"
        raise sharedmemory_error(lib.SM_ERR_INVALID_DTYPE, detail)
    if dtype.kind == "U" and dtype.itemsize > 0:
        return lib.SM_DTYPE_UNICODE, dtype.itemsize // 4
    if dtype.kind == "S" and dtype.itemsize > 0:
        return lib.SM_DTYPE_BYTES, dtype.itemsize
    if dtype not in _TAGS:
        detail = f"The dtype {dtype} is not one a numpy field can have"
        raise sharedmemory_error(lib.SM_ERR_INVALID_DTYPE, detail)

    return _TAGS[dtype], 0
