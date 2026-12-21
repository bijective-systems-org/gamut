#!/usr/bin/env bash
# Builds and checks the opt-in exchange draft as its users get it: the core
# with the draft and every test CMake can enable, run with CTest and
# installed into a prefix; then an exchange-enabled wheel in a fresh
# environment outside the checkout, running the package's draft tests and
# received.py on a delivery from the C++ receiver. DEPS holds the static
# zlib and HDF5 of tools/build_deps.sh; RUNNER_TEMP names a scratch
# directory; PYTHON (default python) makes the environments.
#
#   bash .github/scripts/check_exchange.sh DEPS
set -euo pipefail

deps=${1:?usage: check_exchange.sh DEPS}
: "${RUNNER_TEMP:?set RUNNER_TEMP to a scratch directory}"
# Absolute paths; on Windows (Git Bash) in the C:/... form CMake expects.
top=$(cd "$(dirname "$0")/../.." && { pwd -W 2>/dev/null || pwd; })
deps=$(cd "$deps" && { pwd -W 2>/dev/null || pwd; })
tmp=$(cd "$RUNNER_TEMP" && { pwd -W 2>/dev/null || pwd; })
bin=bin exe=
case $(uname -s) in MINGW*|MSYS*|CYGWIN*) bin=Scripts exe=.exe ;; esac
fail() { echo "check_exchange: $*" >&2; exit 1; }

# CTest's Python, with the optional dependencies its tests need, and the
# wheel builder.
"${PYTHON:-python}" -m venv "$tmp/exchange-tools"
tools=$tmp/exchange-tools/$bin/python$exe
"$tools" -m pip install -q numpy h5py netCDF4 build

build=$tmp/exchange-build
cmake -S "$top" -B "$build" -DCMAKE_BUILD_TYPE=Release -DGAMUT_BUILD_TESTS=ON \
      -DGAMUT_EXPERIMENTAL_EXCHANGE=ON -DGAMUT_STATIC_HDF5=ON -DHDF5_ROOT="$deps" \
      -DZLIB_ROOT="$deps" -DCMAKE_INSTALL_LIBDIR=lib -DPython3_EXECUTABLE="$tools"
cmake --build "$build" --config Release -j2
programs=$build
if [ -d "$build/Release" ]; then programs=$build/Release; fi   # a multi-config generator

# CMake omits tests when a dependency is missing. Require a representative
# of each optional group before running the full suite.
listed=$(cd "$build" && ctest -C Release -N | tr -d '\r' | sed -n 's/^ *Test *#[0-9]*: //p')
for name in exchange_tests exchange_header_tests exchange_example_probes \
            exchange_example_coupled exchange_receivers exchange_migration \
            exchange_point_migration exchange_model_migration exchange_cell_migration \
            exchange_netcdf_interop; do
  grep -qxF "$name" <<<"$listed" || fail "CTest has no test $name"
done
(cd "$build" && ctest -C Release --output-on-failure)

prefix=$tmp/exchange-prefix
cmake --install "$build" --config Release --prefix "$prefix"
[ -f "$prefix/include/gamut/exchange.h" ] && [ -f "$prefix/bin/exchange_migrate$exe" ] \
  || fail "$prefix lacks include/gamut/exchange.h or bin/exchange_migrate$exe"

# CMAKE_ARGS splits on spaces. Let CMake read the dependency paths from the environment.
HDF5_ROOT=$deps ZLIB_ROOT=$deps CMAKE_ARGS="-DGAMUT_EXPERIMENTAL_EXCHANGE=ON -DGAMUT_STATIC_HDF5=ON" \
  "$tools" -m build --wheel --outdir "$tmp/exchange-wheel" "$top"
set -- "$tmp/exchange-wheel"/*.whl
[ $# -eq 1 ] && [ -f "$1" ] || fail "expected one wheel in $tmp/exchange-wheel"
wheel=$1

# From here the package and its core come from the fresh environment alone.
unset GAMUT_LIBRARY PYTHONPATH
"${PYTHON:-python}" -m venv "$tmp/exchange-venv"
py=$tmp/exchange-venv/$bin/python$exe
"$py" -m pip install -q "$wheel" pytest
cd "$tmp"
"$py" -I -c '
import sys
from pathlib import Path
import gamut
from gamut import exchange
env = Path(sys.prefix).resolve()
package = Path(gamut.__file__).resolve().parent
core = Path(gamut.library_path()).resolve()
if env not in package.parents or core.parent != package / "_native" or exchange.FORMAT != "gamut-draft/2":
    sys.exit(f"check_exchange: package {package}, core {core}, format {exchange.FORMAT!r}; "
             f"expected gamut-draft/2 from the wheel in {env}")
print(f"check_exchange: {exchange.FORMAT} from {core}")
'
"$py" -I -m pytest -q -p no:cacheprovider "$top/python/tests/test_exchange.py"

delivery=$tmp/exchange-delivery
"$programs/exchange_receiver$exe" "$delivery"
received() {   # FILE, a line its report must hold
  local report
  report=$("$py" -I "$top/experimental/exchange/examples/received.py" "$delivery/$1" | tr -d '\r')
  grep -qxF "$2" <<<"$report" || { printf '%s\n' "$report"; fail "received.py $1 does not report: $2"; }
}
received runs.nc "gamut-draft/2 study duct-runs revision 1"
received model.nc "gamut-draft/2 model contract duct-model revision 1"
received prediction.nc "gamut-draft/2 study duct-flux revision 1"
echo "check_exchange: CTest, the install in $prefix and the wheel $wheel pass"
