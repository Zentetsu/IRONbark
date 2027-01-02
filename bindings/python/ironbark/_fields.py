"""What topic["name"] gives for a dict or a list field: a dict or a list that remembers its field.

It is a copy of the field's value and a real dict or list. One thing is added: assigning a key or
an element also writes it to the topic, so that the line a Python user expects to work does:

    topic["pose"]["xy"] = (1.0, 2.0)      # writes this key, keeps the others
                                       # (it calls topic.update("pose", {"xy": (1.0, 2.0)}))
    topic["ids"][0] = 99                  # writes this element
                                       # (it calls topic.update("ids", [99], first=0))

Every other change made in place (del, pop, append, sort...) has no partial write in the library:
it changes the copy only, and says so with an IBCopyWarning. Nothing else of the package is
concerned: topic["name"] = value, write(), read(), update() are what they were, and read() gives
plain dicts and lists.

One level only: topic["pose"]["limits"][0] = 5 changes a plain list inside the copy, without a
warning. Write the key
instead: topic["pose"]["limits"] = [5, 10].
"""

import operator
import warnings

from ironbark.errors import IBCopyWarning

# The methods of dict and list that change the object in place and that the library cannot write in
# part.
_DICT_COPY_ONLY = ("__delitem__", "pop", "popitem", "clear")
_LIST_COPY_ONLY = (
    "__delitem__",
    "append",
    "extend",
    "insert",
    "pop",
    "remove",
    "clear",
    "sort",
    "reverse",
    "__iadd__",
    "__imul__",
)


class FieldDict(dict):
    """The value of a dict field. Assigning a key writes it to the topic, the other keys stay."""

    __slots__ = ("_topic", "_field")

    def __init__(self, topic, field, value):
        """Make the copy of a dict field.

        Args:
            topic: The Topic that the value was read from.
            field: The name of the field.
            value: The value read: a dict.
        """
        super().__init__(value)
        self._topic = topic
        self._field = field

    def __reduce__(self):
        """Pickle and deep-copy as a plain dict: the topic does not travel with the value."""
        return (dict, (dict(self),))

    def __setitem__(self, key, value):
        """Set a key in the topic, then in this copy.

        Args:
            key: The key.
            value: Its new value.

        Raises:
            IBError: If the field cannot hold the pair; the copy is then left as it was.
        """
        self._topic.update(self._field, {key: value})
        super().__setitem__(key, value)

    def update(self, *args, **kwargs):
        """Set several keys in the topic, in one write, then in this copy.

        Args:
            *args: As for dict.update: a dict, or pairs.
            **kwargs: As for dict.update: keys given by name.

        Raises:
            IBError: If the field cannot hold the pairs; the copy is then left as it was.
        """
        pairs = dict(*args, **kwargs)
        self._topic.update(self._field, pairs)
        super().update(pairs)

    def __ior__(self, other):
        """Do `value |= other` as update(other).

        Args:
            other: A dict, or pairs.

        Returns:
            This object.
        """
        self.update(other)
        return self

    def setdefault(self, key, default=None):
        """Set a key, in the topic too, only if the dict does not have it.

        Args:
            key: The key.
            default: The value to set if the key is missing.

        Returns:
            The value of the key.
        """
        if key not in self:
            self[key] = default
        return self[key]


class FieldList(list):
    """The value of a list field. Assigning an element writes it to the topic."""

    __slots__ = ("_topic", "_field", "_partial")

    def __init__(self, topic, field, value, partial):
        """Make the copy of a list field.

        Args:
            topic: The Topic that the value was read from.
            field: The name of the field.
            value: The value read: a list.
            partial: Whether the field declares its elements: the library can then write some of
                them. A list without declared elements is written whole.
        """
        super().__init__(value)
        self._topic = topic
        self._field = field
        self._partial = partial

    def __reduce__(self):
        """Pickle and deep-copy as a plain list: the topic does not travel with the value."""
        return (list, (list(self),))

    def __setitem__(self, index, value):
        """Set an element, or a slice of elements, in the topic, then in this copy.

        Args:
            index: A position, negative ones counted from the end; or a slice with a step of 1.
            value: The new element; for a slice, as many elements as the slice has.

        Raises:
            IndexError: If the position is out of range.
            ValueError: If a slice has another step than 1, or would change the length of the list.
            IBError: If the field cannot hold the elements; the copy is then left as it was.
        """
        if isinstance(index, slice):
            start, stop, step = index.indices(len(self))
            values = list(value)
            if step != 1 or len(values) != max(stop - start, 0):
                raise ValueError(
                    f"topic[{self._field!r}]: a slice is replaced by as many elements; "
                    f"to change the length, write the field: topic[{self._field!r}] = value"
                )
        else:
            start = operator.index(index)
            if start < 0:
                start += len(self)
            if not 0 <= start < len(self):
                raise IndexError("list assignment index out of range")
            values = [value]

        if self._partial:
            self._topic.update(self._field, values, first=start)
        else:
            whole = list(self)
            whole[start : start + len(values)] = values
            self._topic[self._field] = whole
        # `values`, not `value`: an iterator given for a slice is used up by now.
        super().__setitem__(index, values if isinstance(index, slice) else value)


def _copy_only(base, name):
    """Return a method of dict or list that warns: it changes the copy, not the topic.

    Args:
        base: dict or list.
        name: The name of the method: "pop", "append"...

    Returns:
        A method that does what the original does, then raises an IBCopyWarning. A change that
        Python refuses (a missing key, a wrong index) raises its error, and no warning.
    """
    original = getattr(base, name)

    def method(self, *args, **kwargs):
        result = original(self, *args, **kwargs)
        text = (
            f"topic[{self._field!r}]: {name}() changed this copy only, not the topic; "
            f"to change the topic, write the field: topic[{self._field!r}] = value"
        )
        warnings.warn(IBCopyWarning(text), stacklevel=2)
        return result

    method.__name__ = name
    method.__doc__ = f"Do {base.__name__}.{name}() on this copy only, and warn about it."
    return method


for _name in _DICT_COPY_ONLY:
    setattr(FieldDict, _name, _copy_only(dict, _name))
for _name in _LIST_COPY_ONLY:
    setattr(FieldList, _name, _copy_only(list, _name))
del _name
