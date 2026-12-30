# Exchange examples

Runnable examples of `gamut/2`. Start with
[one file](../README.md#quickstart) or [the duct receiver](#run-the-duct-receiver-in-five-languages).

| File | Shows |
|---|---|
| [quickstart.py](quickstart.py) | rows without a mesh, written and read back |
| [identify.c](identify.c) | choose a reader from the file's declarations before opening it |
| [notes.py](notes.py) | distinguish a file's distribution statement from a marking on a probe |
| [precision.py](precision.py) | read a solver’s precision declaration separately from the storage type |
| [runs.py](runs.py) | the last observation in a held-out run, using the split, group and time declarations |
| [limits.py](limits.py) | a quantile selected by its target, compared with a constant in the same units |
| [vibration.py](vibration.py) | fixed frequency and direction axes, a withheld value, and values read by row ID, coordinate and label |
| [probes.py](probes.py) | a line of pressure taps and a set of 3D temperature probes in one row |
| [cells.py](cells.py) | look up pressure at each corner of two cells that share an edge |
| [face_flux.py](face_flux.py) | distinguish a reading at a point from one on a face with the same ID |
| [regions.py](regions.py) | find inlet edges and their vertex IDs before the first run |
| [components.py](components.py) | find one component of a vector, where one study has both and the other one |
| [coupled.py](coupled.py) | two supports, a revision and a model contract for the C application |
| [received.py](received.py) | what a file you received declares, without running its model |
| [receiver.py](receiver.py) | the duct receiver in Python, through `gamut.exchange` |
| [receiver.cpp](receiver.cpp) | the duct receiver in C++, through `gamut/exchange.hpp` |
| [receiver.rs](../../../rust/gamut/examples/receiver.rs) | the duct receiver in Rust, through `gamut::exchange` |
| [receiver.jl](receiver.jl) | the duct receiver in Julia, through `GamutFile.Exchange` |
| [receiver.m](receiver.m) | the duct receiver in MATLAB, through the `gamutexchange` package |
| [moving_grid.py](moving_grid.py) | find temperatures at a beam tip across cases that share two shapes |
| [remeshing.py](remeshing.py) | find the outlet cell on two pipe grids and read its pressure in three cases |
| [moving.py](moving.py) | two supports that change from row to row, in the exchange interface, the samples of chosen rows by row ID, and a revision that adds an instance |
| [model_inputs.c](model_inputs.c) | read the length, units and bounds of a model input without running it |
| [boundary_model.c](boundary_model.c) | distinguish two boundary fields from a wall profile of the same length |
| [evaluate_model.c](evaluate_model.c) | the application that interprets `example.affine/1` and supplies predictions |
| [example.py](example.py) | what the short examples share: the package and a folder for the file |
| [exchange_ctypes.py](exchange_ctypes.py) | load the exchange interface of this checkout, for the programs that take its path |
| [glue_test.py](glue_test.py) | checks that the exchange interface refuses arrays it cannot pass faithfully, dense and packed |

The Python programs import the installed package, except `coupled.py`,
`moving.py` and `glue_test.py`, which load the exchange interface of this
checkout and take the path of a core as an argument. The short examples take
such a path too, to run with the package and a core from this checkout.

## Inspect a file you received

[received.py](received.py) reports what a `gamut/2` file declares. You
can inspect a model without its evaluator. HDF5 can hang on a damaged
file, so open files from others in a separate process
([security](../../../docs/security.md)). Gamut checks the whole file
before printing a report.

Use the script and the package installed from the same revision. From
the script's directory, give it the path to the file.

```bash
python received.py /path/to/prediction.nc
```

For the duct receiver's `prediction.nc` it prints the marking, the line
`gamut/2 study duct-flux revision 1`, the claim
`prediction claimed from model duct-model revision 1, query duct-runs revision 1`
and one line per quantity such as `heat_flux in W m-2, float64 [rows 2]`.
For a model contract it lists each operation with its type, ordered
inputs and result keys. The script exits with status 1 when it cannot
inspect the file. For a `gamut/1` file it directs you to `gamut.open`.
The script uses the root declarations to
[choose a reader](../SPEC.md#11-choosing-a-reader).

An unknown operator can still be inspected. Only evaluate types and
declarations your application understands. A contract has zero rows
because it describes the data a caller will supply.
See [interpreting model data](../SPEC.md#72-interpreting-model-data).

A prediction names its sources. A study without that claim can still
contain calculated values. The script omits observations and operator
data. Check the marking before sharing even the summary.

Use the declarations to interpret what you see.

- An input role and bounds give the producer's domain. A reader still
  returns values outside it ([inputs](../SPEC.md#251-inputs)).
- A relation says a result is the standard deviation or a quantile of
  another result, or its derivative with respect to a named input. Gamut
  checks the declarations. The producer supplies the values
  ([relationships](../SPEC.md#254-relationships-between-results)).
- A component places a field in a named vector along `x`, `y` or `z` of
  its support. Find components by this declaration, whatever the field
  is called ([vector components](../SPEC.md#255-vector-components)).
- A mesh label with categories stores each code as a position in its
  dictionary. Without one, each code is a signed identifier such as a
  region number, which several sites or cells can share
  ([labels on sites and cells](../SPEC.md#2101-labels-on-sites-and-cells)).

To find test rows, look for a [row label](../SPEC.md#252-row-labels-and-groups)
with the role `split`. The producer chooses its name. In [runs.py](runs.py)
the name is `fold`.

In Python, open the study with `gamut.open`, list its labels with
`study.names("labels")` and choose the one whose `study.describe(name).role` is
`split`. If its categories include `test`,
`study.row_ids[study.values(name) == "test"]` gives the test row IDs, and
`study.values(result, rows=study.values(name) == "test")` their values.

Use the role `group` to find rows in the same group and `correspondence` of
`gamut.exchange` to find [paired sites](../SPEC.md#1-what-a-file-holds) on different supports.
Site IDs are local to each support.

## Run the duct receiver in five languages

Each receiver is one program that plays both sides of an exchange. As the
producer it writes `runs.nc`, a study of three runs, and `model.nc`, a
model contract. As the receiver it reopens both, decides from the
declarations whether it evaluates the model, asks for two rows in its own
order, computes the heat flux and publishes `prediction.nc`. All three
files go into a new folder named on the command line.

The C interface has its own walk-through. [evaluate_model.c](evaluate_model.c)
evaluates the affine model that [coupled.py](coupled.py) writes, as
[the exchange guide](../README.md#two-coupled-supports) shows.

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
a C++17 compiler and the Python package installed as in the
[quickstart](../README.md#quickstart). Use stable Rust for the example.
Its development dependencies can require a newer compiler than the
library's Rust 1.70 minimum. The Julia example needs Julia 1.10 or later.
On Linux use
`libgamut3.so` in place of `libgamut3.dylib`.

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
cmake -S . -B build -DGAMUT_STATIC_HDF5=ON -DHDF5_ROOT="$deps" -DZLIB_ROOT="$deps"
cmake --build build -j2
lib="$PWD/build/libgamut3.dylib"
out=$(mktemp -d)
echo "$out"
```

If you already have the CMake build from the
[quickstart](../README.md#use-the-library-from-c-or-c), you can use it
for the first four receivers. Start with the line that sets `lib`. Each
receiver creates a new folder inside `$out`.

### Run each receiver

Python uses the installed package.

```bash
python formats/gamut2/examples/receiver.py "$out/python"
```

C++

```bash
build/exchange_receiver "$out/cpp"
```

Rust uses the crate in `rust/gamut` of this checkout. `gamut::exchange`
needs 3.0.0 or later. Cargo links the core in `GAMUT_LIB_DIR`. On Linux
and macOS the example records that folder as its library path. On
Windows put the folder containing `gamut3.dll` on `PATH` before running
it.

```bash
GAMUT_LIB_DIR="$PWD/build" cargo run --manifest-path rust/Cargo.toml \
  -p bijective-gamut --example receiver -- "$out/rust"
```

Julia uses the package in `julia/` of this checkout. `GamutFile.Exchange`
needs 3.0.0 or later.

```bash
GAMUT_LIBRARY="$lib" julia --project=julia \
  formats/gamut2/examples/receiver.jl "$out/julia"
```

For MATLAB, build the gateways, then run the example in a separate
MATLAB process. The `gamutexchange` package is in
`formats/gamut2/matlab`. List it after `matlab` in `addpath`.

```bash
matlab -batch "cd matlab; build_mex"
GAMUT_OUT="$out" matlab -batch "addpath('matlab','formats/gamut2/matlab','formats/gamut2/examples'); receiver(fullfile(getenv('GAMUT_OUT'),'matlab'))"
```

[build_mex](../../../matlab/build_mex.m) takes the core in `build/` and
needs a compiler that `mex -setup C++` accepts. It writes both gateways
and a copy of the core into `matlab`.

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
python formats/gamut2/tests/receivers.py "$lib" "$PWD/build/exchange_receiver" \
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

It runs [received.py](received.py) on the three files of the Python
receiver and checks the `gamut/2` header, marking, units,
`station` axis and prediction claim. It also checks that sample readings
and operator data stay out of the report. The script must exit 1 for a
`gamut/1` file and for a file that is not HDF5, leaving each file unchanged.

MATLAB can read one folder as a second client. This runs the MATLAB tests
and then reads `runs.nc`, `model.nc` and `prediction.nc` from the folder.

```bash
GAMUT_OUT="$out" matlab -batch "addpath('matlab','formats/gamut2/matlab/tests'); run_tests(fullfile(getenv('GAMUT_OUT'),'rust'))"
```

### Inspect a result

```bash
build/exchange_identify "$out/rust/prediction.nc"
python - "$out/rust/prediction.nc" <<'PY'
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
