"""The exceptions of IRONBark.

See docs/spec/5 - Error Definition.md. Each error code of the C library has one exception, and all
derive from IBError. Two codes are not here: IB_ERR_NO_MEMORY is Python's own MemoryError, and
IB_ERR_INVALID_ARGUMENT does not happen, because the binding always gives its arguments.

    IBError                   every error of IRONBark
    ├── IBHostAbsentError     the host of the topic is not there
    ├── IBAlreadyHostedError  a running node hosts the topic already
    ├── IBUnknownTopicError   the node has no topic of this name
    ├── IBUnknownFieldError   the topic has no field of this name
    ├── IBNameMismatchError   the name in a definition is not the name of its topic
    ├── IBInvalidFileError    a JSON file that is missing, unreadable or badly formed
    ├── IBTopicExistsError    the node has a topic of this name already
    ├── IBInvalidNameError    not a valid name of a node or of a topic
    └── IBSharedMemoryError   an error of SharedMemory that is none of these: its code is sm_code

    IBCopyWarning             a change made to the copy that topic["name"] gave, not to the topic
"""

from ironbark._core import lib

__all__ = [
    "IBError",
    "IBHostAbsentError",
    "IBAlreadyHostedError",
    "IBUnknownTopicError",
    "IBUnknownFieldError",
    "IBNameMismatchError",
    "IBInvalidFileError",
    "IBTopicExistsError",
    "IBInvalidNameError",
    "IBSharedMemoryError",
    "IBCopyWarning",
]


class IBError(Exception):
    """An error of IRONBark."""


class IBHostAbsentError(IBError):
    """The host of the topic is not there: never started, stopped, killed or restarting."""


class IBAlreadyHostedError(IBError):
    """A node hosts a topic that a running node hosts already."""


class IBUnknownTopicError(IBError):
    """A topic is asked from a node that neither hosts it nor is a guest of it."""


class IBUnknownFieldError(IBError):
    """The topic has no field of this name."""


class IBNameMismatchError(IBError):
    """The name in the definition of a topic is not the name the topic is given."""


class IBInvalidFileError(IBError):
    """A JSON file that is missing, unreadable or badly formed."""


class IBTopicExistsError(IBError):
    """A topic is added to a node that has a topic of this name already."""


class IBInvalidNameError(IBError):
    """A name that is not a valid name of a node or of a topic."""


class IBSharedMemoryError(IBError):
    """An error of SharedMemory that has no exception of its own in IRONBark.

    Attributes:
        sm_code: The code of SharedMemory (its docs/spec/3 - Error Definition.md). Its name is in
            the text of the exception.
    """

    def __init__(self, text: str, sm_code: int) -> None:
        """Make the error of a code of SharedMemory.

        Args:
            text: The text of the exception.
            sm_code: The code of SharedMemory.
        """
        super().__init__(text)
        self.sm_code = sm_code

    def __reduce__(self) -> tuple:
        """Pickle and copy with the code: an error can cross to another process."""
        return (type(self), (self.args[0], self.sm_code))


class IBCopyWarning(UserWarning):
    """A change made in place to the copy that topic["name"] gave, which the topic did not get.

    See ironbark._fields.
    """


# The class of each code. IB_ERR_SHAREDMEMORY is not here: its exception takes a second code.
_CLASSES = {
    lib.IB_ERR_HOST_ABSENT: IBHostAbsentError,
    lib.IB_ERR_ALREADY_HOSTED: IBAlreadyHostedError,
    lib.IB_ERR_UNKNOWN_TOPIC: IBUnknownTopicError,
    lib.IB_ERR_UNKNOWN_FIELD: IBUnknownFieldError,
    lib.IB_ERR_NAME_MISMATCH: IBNameMismatchError,
    lib.IB_ERR_INVALID_FILE: IBInvalidFileError,
    lib.IB_ERR_TOPIC_EXISTS: IBTopicExistsError,
    lib.IB_ERR_INVALID_NAME: IBInvalidNameError,
    lib.IB_ERR_NO_MEMORY: MemoryError,
}

# What is added to the text for the two codes that say all by themselves: the library gives a
# sentence only for the calls that create a node or a topic.
_REASONS = {
    lib.IB_ERR_HOST_ABSENT: "the host of the topic is not there",
    lib.IB_ERR_UNKNOWN_FIELD: "the topic has no such field",
}

# The name of each code of SharedMemory: {0x0205: "SM_ERR_TYPE_MISMATCH", ...}, from its header.
_SM_NAMES = {getattr(lib, name): name for name in dir(lib) if name.startswith("SM_ERR_")}


def exception_for(code: int, text: str) -> Exception:
    """Return the exception of a code that the C library just gave.

    Args:
        code: The code of IRONBark.
        text: The sentence of the library when it gave one; otherwise what the call was about: the
            topic and the field.

    Returns:
        An instance of the class of the code; an IBError for a code without a class.
    """
    if code == lib.IB_ERR_SHAREDMEMORY:
        return sharedmemory_error(lib.ib_last_sm_error(), text)
    if code in _REASONS:
        text = f"{text}: {_REASONS[code]}"
    if code in _CLASSES:
        return _CLASSES[code](text)

    return IBError(f"{text}: error 0x{code:04X}")


def sharedmemory_error(sm_code: int, text: str) -> IBSharedMemoryError:
    """Return the exception of a code of SharedMemory that has none of its own in IRONBark.

    Args:
        sm_code: The code of SharedMemory.
        text: What happened, in a sentence.

    Returns:
        The error; its text is the one given, followed by the name and the number of the code.
    """
    name = _SM_NAMES.get(sm_code, "unknown code")

    return IBSharedMemoryError(f"{text} [{name}, 0x{sm_code:04X}]", sm_code)
