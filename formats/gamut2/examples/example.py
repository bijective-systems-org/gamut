"""What the short examples in this folder share: the package and a folder for
the file.

    python quickstart.py [LIBRARY] [--out NEW_DIR]

Without LIBRARY they use the installed package. With the path of a core built
from this checkout they use that core and the package beside it.
"""

from __future__ import annotations

import argparse
import contextlib
import os
import sys
import tempfile
from collections.abc import Iterator
from pathlib import Path

_parser = argparse.ArgumentParser(description=sys.modules["__main__"].__doc__)
_parser.add_argument("library", nargs="?", help="a core built from this checkout, such as build/libgamut3.dylib")
_parser.add_argument("--out", help="a new directory to keep the files in")
_args = _parser.parse_args()
if _args.library:
    os.environ["GAMUT_LIBRARY"] = os.path.abspath(_args.library)
    sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "python"))

import gamut  # noqa: E402  (once its place is known)

safe = gamut.exchange.safe                        # text from a file, safe to print


@contextlib.contextmanager
def folder() -> Iterator[Path]:
    """Works in a new directory: the one that --out names, which is kept, or a
    temporary one. A directory that exists is refused."""
    if _args.out is None:
        with tempfile.TemporaryDirectory(prefix="gamut-") as path, contextlib.chdir(path):
            yield Path()
        return
    os.mkdir(_args.out)
    kept = os.path.abspath(_args.out)
    with contextlib.chdir(kept):
        yield Path()
    print(f"kept in {safe(kept)}")


def expect(ok: bool, what: str) -> None:
    """Stops where a result is another than the example describes, also under
    python -O."""
    if not ok:
        raise SystemExit(f"{Path(sys.argv[0]).stem}: check failed: {what}")
