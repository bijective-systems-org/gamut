"""The notice the core gives when a marked file opens (spec section 8),
shown on sys.stderr, so that it shows in Jupyter, where C's stderr does
not; or given to the caller's function; or not shown."""

from __future__ import annotations

import sys
import traceback
from typing import Any, Callable, Union

from . import _lib
from ._lib import GamutError

_show: Union[bool, Callable[[str, str], Any]] = True


def _deliver(path: bytes, text: bytes, _context: Any) -> None:
    # The core's text is valid UTF-8; nothing raised here may reach it.
    try:
        # Turned off is the marking alone. What a call has to say of its own
        # work, such as an input outside a model's bounds, is always shown.
        if _show is True or (_show is False and not text.endswith(b"---- end of portion marking ----")):
            print(text.decode("utf-8", "replace"), file=sys.stderr)
        elif _show is not False:
            _show(path.decode("utf-8", "replace"), text.decode("utf-8", "replace"))
    except Exception:
        traceback.print_exc()


_SINK = _lib.NOTICE_FN(_deliver)   # kept here, so the core's pointer stays valid

# The core composes a marking this way before it is shown (docs/security.md):
# line ends become line feeds, and each control character but the line feed
# and the tab, each C1 control and each bidirectional override or isolate
# becomes U+FFFD (as does a lone surrogate, which is not UTF-8). The command
# lines show every text that comes from a file or a document the same way,
# so it cannot move or clear a terminal or reorder what is shown.
_HIDDEN = {c: "\ufffd" for c in (*range(0x20), *range(0x7F, 0xA0), *range(0x202A, 0x202F),
                                  *range(0x2066, 0x206A), *range(0xD800, 0xE000))
           if c not in (0x09, 0x0A)}


def shown(text: str) -> str:
    """text as the core shows a marking: safe to print to a terminal."""
    return text.replace("\r\n", "\n").replace("\r", "\n").translate(_HIDDEN)


def set_marking_notice(show: Union[bool, Callable[[str, str], Any]] = True) -> None:
    """Where the notice on opening a marked file goes: True (the default)
    prints it on sys.stderr, False turns it off, and a function of (path,
    text) receives it. It comes once per file per process; setting it again
    shows every file anew. What a gamut/2 call says of its own work, such as an
    input outside a model's bounds, goes the same way and is not turned off. A program that turns it off takes on any duty to
    show the marking: the file carries it whatever reads it."""
    global _show
    if not isinstance(show, bool) and not callable(show):
        raise GamutError("", f"show is True, False or a function of (path, text), not {show!r}")
    _show = show
    _lib._lib.gamut_set_marking_notice(_SINK, None)


set_marking_notice(True)
