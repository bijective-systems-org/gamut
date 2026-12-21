#!/usr/bin/env bash
# Builds and checks the core as its users get it: every test CMake can
# enable, run with CTest, and the core installed into a prefix; then WHEEL
# in a fresh environment outside the checkout, its own core serving
# gamut/2, running received.py on a delivery from the C++ receiver. DEPS
# holds the static zlib and HDF5 of tools/build_deps.sh; RUNNER_TEMP names
# a scratch directory; PYTHON (default python) makes the environments.
#
#   bash .github/scripts/check_exchange.sh DEPS WHEEL
set -euo pipefail

usage="usage: check_exchange.sh DEPS WHEEL"
deps=${1:?$usage}
wheel=${2:?$usage}
: "${RUNNER_TEMP:?set RUNNER_TEMP to a scratch directory}"
[ -f "$wheel" ] || { echo "check_exchange: no wheel $wheel" >&2; exit 1; }
# Absolute paths; on Windows (Git Bash) in the C:/... form CMake expects.
top=$(cd "$(dirname "$0")/../.." && { pwd -W 2>/dev/null || pwd; })
deps=$(cd "$deps" && { pwd -W 2>/dev/null || pwd; })
tmp=$(cd "$RUNNER_TEMP" && { pwd -W 2>/dev/null || pwd; })
wheel=$(cd "$(dirname "$wheel")" && { pwd -W 2>/dev/null || pwd; })/$(basename "$wheel")
bin=bin exe=
case $(uname -s) in MINGW*|MSYS*|CYGWIN*) bin=Scripts exe=.exe ;; esac
fail() { echo "check_exchange: $*" >&2; exit 1; }

# CTest's Python, with the optional dependencies its tests need.
"${PYTHON:-python}" -m venv "$tmp/check-tools"
tools=$tmp/check-tools/$bin/python$exe
"$tools" -m pip install -q numpy h5py netCDF4

build=$tmp/check-build
cmake -S "$top" -B "$build" -DCMAKE_BUILD_TYPE=Release -DGAMUT_BUILD_TESTS=ON \
      -DGAMUT_STATIC_HDF5=ON -DHDF5_ROOT="$deps" -DZLIB_ROOT="$deps" \
      -DCMAKE_INSTALL_LIBDIR=lib -DPython3_EXECUTABLE="$tools"
cmake --build "$build" --config Release -j2
programs=$build
if [ -d "$build/Release" ]; then programs=$build/Release; fi   # a multi-config generator

# CMake omits tests when a dependency is missing. Require a representative
# of each group before running the full suite.
listed=$(cd "$build" && ctest -C Release -N | tr -d '\r' | sed -n 's/^ *Test *#[0-9]*: //p')
for name in core_unit_tests core_writer_reader_tests header_tests \
            exchange_tests exchange_header_tests exchange_example_probes \
            exchange_example_coupled exchange_receivers exchange_migration \
            exchange_point_migration exchange_model_migration exchange_cell_migration \
            exchange_netcdf_interop; do
  grep -qxF "$name" <<<"$listed" || fail "CTest has no test $name"
done
(cd "$build" && ctest -C Release --output-on-failure)

prefix=$tmp/check-prefix
cmake --install "$build" --config Release --prefix "$prefix"
[ -f "$prefix/include/gamut/exchange.h" ] && [ -f "$prefix/bin/exchange_migrate$exe" ] \
  || fail "$prefix lacks include/gamut/exchange.h or bin/exchange_migrate$exe"

# From here the package and its core come from the fresh environment alone.
unset GAMUT_LIBRARY PYTHONPATH
"${PYTHON:-python}" -m venv "$tmp/check-venv"
py=$tmp/check-venv/$bin/python$exe
"$py" -m pip install -q "$wheel"
cd "$tmp"
"$py" -I -c '
import sys
from pathlib import Path
import gamut
from gamut import exchange
env = Path(sys.prefix).resolve()
package = Path(gamut.__file__).resolve().parent
core = Path(gamut.library_path()).resolve()
if env not in package.parents or core.parent != package / "_native" or (gamut.FORMAT, exchange.FORMAT) != ("gamut/1", "gamut/2"):
    sys.exit(f"check_exchange: package {package}, core {core}, format {exchange.FORMAT!r}; "
             f"expected gamut/1 and gamut/2 from the wheel in {env}")
print(f"check_exchange: {exchange.FORMAT} from {core}")
'

delivery=$tmp/check-delivery
"$programs/exchange_receiver$exe" "$delivery"
received() {   # FILE, a line its report must hold
  local report
  report=$("$py" -I "$top/experimental/exchange/examples/received.py" "$delivery/$1" | tr -d '\r')
  grep -qxF "$2" <<<"$report" || { printf '%s\n' "$report"; fail "received.py $1 does not report: $2"; }
}
received runs.nc "gamut/2 study duct-runs revision 1"
received model.nc "gamut/2 model contract duct-model revision 1"
received prediction.nc "gamut/2 study duct-flux revision 1"
echo "check_exchange: CTest, the install in $prefix and the wheel $wheel pass"
