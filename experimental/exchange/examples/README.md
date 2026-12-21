# Draft examples

Runnable examples of the `gamut-draft/2` interfaces. Start with
[one file](../README.md#quickstart) or [the duct receiver](#run-the-duct-receiver-in-five-languages).

| File | Shows |
|---|---|
| [quickstart.py](quickstart.py) | scalar rows without a support, written and read back |
| [identify.c](identify.c) | choose a reader from the file's declarations before opening it |
| [notes.py](notes.py) | distinguish a file's distribution statement from a marking on a probe |
| [precision.py](precision.py) | read a solver’s precision declaration separately from the storage type |
| [runs.py](runs.py) | the last observation in a held-out run, using the split, group and time declarations |
| [limits.py](limits.py) | a quantile selected by its target, compared with a constant in the same units |
| [vibration.py](vibration.py) | fixed frequency and direction axes, a withheld value, and a block read by row ID, coordinate and label |
| [probes.py](probes.py) | a line of pressure taps and a set of 3D temperature probes in one row |
| [cells.py](cells.py) | look up pressure at each corner of two cells that share an edge |
| [face_flux.py](face_flux.py) | distinguish a site reading from a face reading with the same ID |
| [regions.py](regions.py) | find inlet edges and their vertex IDs before the first run |
| [components.py](components.py) | find the same vector component under two different field names |
| [coupled.py](coupled.py) | two supports, a revision and a model contract for the C application |
| [receiver.py](receiver.py) | the duct receiver in Python, through `gamut.exchange` |
| [receiver.cpp](receiver.cpp) | the duct receiver in C++, through `gamut/exchange.hpp` |
| [receiver.rs](../../../rust/gamut/examples/receiver.rs) | the duct receiver in Rust, through `gamut::exchange` |
| [receiver.jl](receiver.jl) | the duct receiver in Julia, through `GamutFile.Exchange` |
| [receiver.m](receiver.m) | the duct receiver in MATLAB, through the `gamutexchange` package |
| [moving_grid.py](moving_grid.py) | find temperatures at a beam tip across cases that share two shapes |
| [remeshing.py](remeshing.py) | find the outlet cell on two pipe grids and read its pressure in three cases |
| [moving.py](moving.py) | two changing supports, the samples of chosen rows by row ID, and a revision that adds an instance |
| [model_inputs.c](model_inputs.c) | read the length, units and bounds of a model input without running it |
| [boundary_model.c](boundary_model.c) | distinguish two boundary fields from a wall profile of the same length |
| [evaluate_model.c](evaluate_model.c) | the application that interprets `example.affine/1` and supplies predictions |
| [exchange_ctypes.py](exchange_ctypes.py) | load the Python layer from this source tree |
| [glue_test.py](glue_test.py) | checks that the glue refuses arrays it cannot pass faithfully, dense and packed |

The Python receiver imports the package. The other Python examples load
the same layer directly from this checkout and take the path to the
library as an argument.

## Inspect a file you received

With the draft enabled in the installed Python package, save this as
`received.py` and run `python3 received.py FILE` on a trusted local
file. You can inspect a model without installing its evaluator.

```python
import sys

from gamut import exchange
from gamut.exchange import safe

if len(sys.argv) != 2:
    sys.exit("usage: python3 received.py FILE")
path = sys.argv[1]
try:
    reader = exchange.identify(path)  # the root declarations alone
    if reader in (exchange.V1_DATA, exchange.V1_MODEL):
        sys.exit("A gamut/1 file. Open it with gamut.open.")
    if reader not in (exchange.STUDY, exchange.CONTRACT):
        sys.exit(f"This package has no reader for code {reader}.")
    opened = (exchange.open_study if reader == exchange.STUDY else exchange.open_contract)(path)
except exchange.ExchangeError as e:
    sys.exit(f"Stopped. {e}")

with opened:
    model = reader == exchange.CONTRACT
    layout = opened.layout() if model else opened
    marking = layout.text("marking")
    print(f"Marking: {safe(marking)}" if marking is not None else "No marking declared")
    if model:
        file_id, revision = opened.identity()
        print(f"{exchange.FORMAT} model contract {safe(file_id)} revision {revision}")
        for op in opened.operations():
            print(f"  {safe(op.name)} of type {safe(op.type)} takes {safe(', '.join(op.inputs))}")
            for result, key in op.results.items():
                print(f"    supplies {safe(result)} as output {safe(key)}")
    else:
        claim = opened.attribution()
        file_id = safe(opened.text("file_id") or "(no file_id)")
        revision, _ = opened.revision()
        version = f"revision {revision}" if revision is not None else "(no revision)"
        print(f"{exchange.FORMAT} study {file_id} {version}")
        print("  no prediction claimed" if claim is None else
              f"  prediction claimed from model {safe(claim.model[0])} revision {claim.model[1]}, "
              f"query {safe(claim.query[0])} revision {claim.query[1]}")
    for name in layout.names(exchange.QUANTITIES):
        units, _, dims = layout.describe(name)
        shape = ", ".join(f"{role} {safe(dim)} {n}" if role != "row" else f"rows {n}"
                          for role, dim, n in dims) or "constant"
        print(f"  {safe(name)} in {safe(units)}, {layout.dtype(name)} [{shape}]")
        for what, found in (("input", layout.input(name)), ("describes", layout.relation(name)),
                            ("component", layout.component(name)), ("round_bits", layout.round_bits(name))):
            if found is not None:
                print(f"    {what} {safe(repr(found))}")
    for name in layout.names(exchange.MESH_LABELS):
        label = layout.mesh_label(name)
        kind = f"{len(label.categories)} categories" if label.categories else "signed identifiers"
        print(f"  label {safe(name)} on {label.dimension} of {safe(label.support)}, {kind}")
```

`identify` reads the root declarations to choose a reader. Opening a
draft file checks its contents before the script reports its marking.
The script exits with status 1 for a rejected file or a `gamut/1` file.
For the latter it directs you to `gamut.open`.
See [choosing a reader](../SPEC.md#11-choosing-a-reader).

Look for the operation type, ordered inputs and result keys. An unknown
operator can still be inspected. Only evaluate types and declarations
your application understands. A contract has zero rows because it
describes the data a caller will supply.
See [interpreting model data](../SPEC.md#72-interpreting-model-data).

A prediction names its sources. A study without that claim can still
contain calculated values. The script omits observations and operator
data. Check the marking before sharing even the summary.

The typed declarations carry the producer's scientific meaning.

- An input role and bounds give the producer's domain. A reader still
  returns values outside it ([inputs](../SPEC.md#251-inputs)).
- A relation says a result is the standard deviation or a quantile of
  another result, or its derivative with respect to a named input. Gamut
  checks the declarations. The producer supplies the values
  ([relationships](../SPEC.md#254-relationships-between-results)).
- A component places a field in a named vector along `x`, `y` or `z` of
  its support. Find components by this declaration, whatever the field
  is called ([vector components](../SPEC.md#255-vector-components)).
- A `group` row label, read with `row_label`, marks rows that belong
  together, such as the steps of one run
  ([row labels and groups](../SPEC.md#252-row-labels-and-groups)).
- A correspondence, read with `correspondence`, pairs sites across
  supports. Site IDs are local to each support ([what a file holds](../SPEC.md#1-what-a-file-holds)).
- A mesh label with categories stores each code as a position in its
  dictionary. Without one, each code is a signed identifier such as a
  region number, which several sites or cells can share
  ([labels on sites and cells](../SPEC.md#2101-labels-on-sites-and-cells)).

## Run the duct receiver in five languages

Each receiver is one program that plays both sides of an exchange. As the
producer it writes `runs.nc`, a study of three runs, and `model.nc`, a
model contract. As the receiver it reopens both, decides from the
declarations whether it evaluates the model, asks for two rows in its own
order, computes the heat flux and publishes `prediction.nc`. All three
files go into a new folder named on the command line.

The C interface has its own walk-through. [evaluate_model.c](evaluate_model.c)
evaluates the affine model that [coupled.py](coupled.py) writes, as
[the draft guide](../README.md#two-coupled-supports) shows.

### The numbers

| Row ID | `speed` (m/s) | `wall` at stations 0, 1, 2 (K) |
|---|---|---|
| 7 | 2.5 | 310, 312, 315 |
| 9007199254740993 | 4.0 | 305, 306, 308 |
| 12 | 3.0 | 320, 318, 316 |

The second row ID is 2⁵³ + 1, which a float64 cannot hold. Every receiver
keeps it as an int64.

The operation `cooling` has type `example.duct/1`. It takes `speed` then
`wall` and supplies `heat_flux` in W m⁻² (`W m-2` in the file) under the
output key `flux`. It stores the conductances 2.0, 1.5 and 1.0, one per
station. Only the receiver gives them meaning.

heat_flux = speed × Σ conductance × (wall − 300 K)

Every receiver asks for row 12 then row 9007199254740993 and publishes

| Row ID | `heat_flux` (W m⁻²) |
|---|---|
| 12 | 3.0 × (2.0 × 20 + 1.5 × 18 + 1.0 × 16) = 249 |
| 9007199254740993 | 4.0 × (2.0 × 5 + 1.5 × 6 + 1.0 × 8) = 108 |

The receivers in Python, C++, Rust and MATLAB end with these lines. Julia
prints `249.0` and `108.0`.

```text
prediction duct-flux revision 1, rows in the requested order
  row 12: heat_flux 249 W m-2
  row 9007199254740993: heat_flux 108 W m-2
  claims model duct-model revision 1, query duct-runs revision 1
```

### Build the core

These commands use one shell at the repository root on macOS. You need
a C++17 compiler and Python 3.11 or later with NumPy. The Rust example
needs Rust 1.70 or later, the Julia example Julia 1.10 or later.
On Linux use `libgamut3.so` in place of `libgamut3.dylib`.

For all five receivers, use a build with its own copy of HDF5 so it
can run inside MATLAB. If you already have the static dependencies,
set `deps` to their prefix and skip the first block. Otherwise the
[dependency script](../../../tools/build_deps.sh) downloads, checks and
builds HDF5 and zlib. It needs CMake 3.26 or later.

```bash
deps="$PWD/build-deps"
bash tools/build_deps.sh "$deps"
```

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DGAMUT_EXPERIMENTAL_EXCHANGE=ON \
  -DGAMUT_STATIC_HDF5=ON -DHDF5_ROOT="$deps" -DZLIB_ROOT="$deps"
cmake --build build -j2
lib="$PWD/build/libgamut3.dylib"
out=$(mktemp -d)
echo "$out"
```

If you already built the [quickstart](../README.md#quickstart), you
can use that build for the first four receivers. Start with the line
that sets `lib`. Each receiver creates a new folder inside `$out`.

### Run each receiver

Python uses the package in `python/` of this checkout.

```bash
GAMUT_LIBRARY="$lib" PYTHONPATH="$PWD/python" \
  python3 experimental/exchange/examples/receiver.py "$out/python"
```

C++

```bash
build/exchange_receiver "$out/cpp"
```

Rust links the core in `GAMUT_LIB_DIR` and records that folder as the
program's library path.

```bash
GAMUT_LIB_DIR="$PWD/build" cargo run --manifest-path rust/Cargo.toml \
  -p bijective-gamut --features exchange --example receiver -- "$out/rust"
```

Julia

```bash
GAMUT_LIBRARY="$lib" julia --project=julia \
  experimental/exchange/examples/receiver.jl "$out/julia"
```

For MATLAB, install the static build under the temporary directory.
Run the gateway build and the example in separate MATLAB processes.

```bash
cmake --install build --prefix "$out/prefix"
GAMUT_OUT="$out" matlab -batch "addpath('experimental/exchange/matlab'); build_exchange(fullfile(getenv('GAMUT_OUT'),'prefix'))"
GAMUT_OUT="$out" matlab -batch "addpath('experimental/exchange/matlab','experimental/exchange/examples'); receiver(fullfile(getenv('GAMUT_OUT'),'matlab'))"
```

[build_exchange](../matlab/build_exchange.m) needs a compiler that
`mex -setup C++` accepts. It writes the gateway and a copy of the core
into `experimental/exchange/matlab`. On Windows it takes `bin/gamut3.dll`
and `lib/gamut3.lib` from the prefix.

Python, C++, Rust and Julia exit 0 after verifying the prediction.
Exit 1 means no prediction was published. The study and model may
already exist. Exit 2 signals a usage error such as an existing folder.
Exit 3 means publication succeeded and readback failed. MATLAB raises
`receiver:usage`, `receiver:unpublished` or `receiver:unverified`,
and `matlab -batch` then exits with a nonzero status.

### Compare the delivered files

[tests/receivers.py](../tests/receivers.py) reads each folder with the
Python binding. Give it the core, the C++ receiver and the folders you made.
Leave out any folder you did not make.

```bash
python3 experimental/exchange/tests/receivers.py "$lib" "$PWD/build/exchange_receiver" \
  "$out/python" "$out/cpp" "$out/rust" "$out/julia" "$out/matlab"
```

It prints nothing and exits 0 when every check passes. A failed comparison prints
`receivers: check failed:` and the check. For each folder it checks

- that `runs.nc` and `prediction.nc` are studies and `model.nc` is a contract
- `runs.nc` with its identity, marking, exact row IDs, units, the `station` axis and every value
- `model.nc` with its identity, the `cooling` binding, input bounds of 0.5 to 50 m/s and 280 to 500 K, and the conductances
- `prediction.nc` with rows 12 and 9007199254740993 in that order, `heat_flux` in `W m-2`, the values above bit for bit and an attribution naming `duct-model` and `duct-runs` at revision 1

It never writes into those folders. It also runs the Python and C++
receivers itself in a temporary folder. There it checks that both refuse
an existing folder and leave it unchanged. It then applies the C++ model
to the Python study for rows 9007199254740993 and 7. An answer in
`kW m-2` is refused by rule P9 and leaves no file. An attempt to replace
an existing prediction is refused. The corrected answer, 108 and
132.5 W m⁻², is published.

MATLAB can read one folder as a second client. This runs the MATLAB tests
and then reads `runs.nc`, `model.nc` and `prediction.nc` from the folder.

```bash
GAMUT_OUT="$out" matlab -batch "addpath('experimental/exchange/matlab/tests'); run_tests(fullfile(getenv('GAMUT_OUT'),'rust'))"
```

### Inspect a result

```bash
build/exchange_identify "$out/rust/prediction.nc"
GAMUT_LIBRARY="$lib" PYTHONPATH="$PWD/python" python3 - "$out/rust/prediction.nc" <<'PY'
import sys
from gamut import exchange

with exchange.open_study(sys.argv[1]) as result:
    rows = result.rows()
    values, reasons = result.block("heat_flux", rows)
    claim = result.attribution()
    print(exchange.safe(result.describe("heat_flux")[0]))
    for row, value, reason in zip(rows, values, reasons):
        print(row, value, reason)
    print(exchange.safe(f"model {claim.model}, study {claim.query}"))
PY
```

`exchange_identify` reports a study or prediction from the root
declarations. The script prints the units, then each row ID, its value
and its reason code, where 0 means present. The attribution names the
model and study the receiver declared.

### What Gamut checks

The core checks the requested identities, matching distribution markings,
input declarations, units, row selection and completeness. It compares
unit strings exactly. The request keeps the inputs and expected result
layout even after both files close.

The application chooses the operator types it understands and interprets
the stored numbers. It handles any unit conversion and decides what to do
outside the declared bounds. Gamut checks the answer against the contract
before writing a new study. Check the values separately against
[the calculation above](#the-numbers).

Use a fresh output folder for another run. The core refuses an existing
destination. See [predictions](../SPEC.md#8-predictions) and
[publication](../SPEC.md#63-publication) for the rules.
