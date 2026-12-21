"""The draft's Python layer for the examples in this folder, without an
installed package: python/gamut/_exchange.py of this checkout, loaded by
path. Each example gives Library the path of a build with
-DGAMUT_EXPERIMENTAL_EXCHANGE=ON from the same checkout. An installed
package offers the same calls as gamut.exchange.
"""

import importlib.util
import os
import sys

if sys.version_info < (3, 11):
    raise ImportError("these examples need Python 3.11 or later")

_SOURCE = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), os.pardir,
                                        os.pardir, os.pardir, "python", "gamut", "_exchange.py"))
_spec = importlib.util.spec_from_file_location(__name__, _SOURCE)
_layer = importlib.util.module_from_spec(_spec)
# An import of this module receives the layer itself.
sys.modules[__name__] = _layer
_spec.loader.exec_module(_layer)
