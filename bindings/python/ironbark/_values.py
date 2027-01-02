"""Python values as the C library wants them, and back: the conversions that the modules share.

numpy is imported inside the functions that need it, never at the top of the module: a program
without numpy fields runs without numpy installed.
"""

import operator

from ironbark._core import ffi, lib
from ironbark.errors import IBUnknownFieldError


def field_name(field):
    """Return a field's name as C wants it.

    Args:
        field: The name of a field.

    Returns:
        The name as bytes.

    Raises:
        TypeError: If the name is not a str.
        IBUnknownFieldError: If the name has a NUL character: C would read the name up to it, and
            find another field.
    """
    if not isinstance(field, str):
        raise TypeError(f"a field name is a str, not {type(field).__name__}")
    if "\0" in field:
        raise IBUnknownFieldError(f"No topic has a field {field!r}")

    return field.encode(errors="surrogatepass")


def is_numpy(value):
    """Tell whether a value is a numpy array or number, without importing numpy.

    Args:
        value: Any Python value.

    Returns:
        True if the type of the value comes from numpy.
    """
    return type(value).__module__ == "numpy"


def as_int(value):
    """Return the int to store in an int field.

    cffi alone would cut numpy.float32(1.5) to 1 without a word: here it is refused, as 1.5 is.

    Args:
        value: A Python int or a numpy integer.

    Returns:
        The value as a Python int.

    Raises:
        TypeError: If the value is not an integer.
    """
    return operator.index(value)


def as_bool(value):
    """Return the value to store in a bool field.

    Args:
        value: True, False, a numpy bool, or the int 0 or 1.

    Returns:
        A bool, or an int that cffi accepts only if it is 0 or 1.

    Raises:
        TypeError: If the value is neither a bool nor an integer.
    """
    if isinstance(value, bool) or (is_numpy(value) and type(value).__name__ in ("bool", "bool_")):
        return bool(value)

    return operator.index(value)


def element_ctype(desc):
    """Return the C type of the elements of a list or tuple field.

    Args:
        desc: The field's sm_list_desc_t.

    Returns:
        The name of the type: "int16_t", "uint8_t", "float", "double" or "bool".
    """
    if desc.type == lib.SM_TYPE_BOOL:
        return "bool"
    if desc.type == lib.SM_TYPE_FLOAT:
        return "float" if desc.width == 32 else "double"

    return f"int{desc.width}_t" if desc.is_signed else f"uint{desc.width}_t"


def numpy_block(value, field=None):
    """Return an array as C wants it: its description and one block of memory.

    Args:
        value: A numpy array, or anything numpy.asarray accepts.
        field: What is remembered of the numpy field that the array is written to, if it is known
            (its desc, dtype and shape): an array of the field's dtype and shape is described by
            the field's own description, and no new one is made.

    Returns:
        A pair (desc, array): the sm_numpy_desc_t of the array, and the array laid out row after
        row (a transposed array is not, and is copied).

    Raises:
        IBSharedMemoryError: If a numpy field cannot have the dtype of the array.
    """
    import numpy

    from ironbark._dtypes import dtype_tag

    array = numpy.asarray(value, order="C")
    if field is not None and array.dtype == field.dtype and array.shape == field.shape:
        return field.desc, array

    desc = ffi.new("sm_numpy_desc_t*")
    desc.dtype, desc.dtype_param = dtype_tag(array.dtype)
    desc.ndim = array.ndim
    desc.shape[0 : array.ndim] = array.shape

    return desc, array


def numpy_layout(desc):
    """Return the dtype and the shape that a description gives.

    Args:
        desc: An sm_numpy_desc_t.

    Returns:
        A pair (dtype, shape): the numpy dtype, and the shape as a tuple: the first `ndim` entries
        of desc.shape, the only ones that count.
    """
    from ironbark._dtypes import numpy_dtype

    return numpy_dtype(desc.dtype, desc.dtype_param), tuple(desc.shape[0 : desc.ndim])


def numpy_empty(dtype, shape):
    """Return a new array for C to fill.

    Args:
        dtype: The numpy dtype of the array.
        shape: Its shape.

    Returns:
        An array whose content is not set.
    """
    import numpy

    return numpy.empty(shape, dtype)


def numpy_view(dtype, shape, data):
    """Return an array that uses the bytes it is given: no copy is made.

    Args:
        dtype: The numpy dtype of the array.
        shape: Its shape.
        data: A buffer that holds the bytes of the array.

    Returns:
        An array over the buffer: it is valid as long as the buffer is.
    """
    import numpy

    return numpy.frombuffer(data, dtype).reshape(shape)


def numpy_array(desc, data):
    """Return a new array from a description and a copy of the bytes it describes.

    Args:
        desc: The sm_numpy_desc_t of the array.
        data: A buffer that holds the bytes of the array.

    Returns:
        An array of its own: the buffer may go away.
    """
    dtype, shape = numpy_layout(desc)

    return numpy_view(dtype, shape, data).copy()
