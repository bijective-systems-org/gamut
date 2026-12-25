# Changelog

## 3.0.1 (2026-12-24)

Nothing in either file format changes. Most entries refuse a value that
3.0.0 stored, read or reported wrongly without a word.

### Reading and writing

- Numbers written as text (bounds, quantiles, notes) and those in a
  `where` condition keep a decimal point whatever the process's locale. In a
  locale with a decimal comma, `related` failed in Python and `select`
  refused `x > 0.25`. Compile C++ programs again with the new header:
  built with the 3.0.0 header, `related` would read `0.975` as 0 in such a
  locale.
- A finite value that a result declared float32 could hold only as infinity
  is refused (E4).
- A model, mesh or private record that does not fit on the disk now says
  what became of the file.
- Threads that add runs to one open study take turns. A row could hold one
  run's inputs and another's results, and a C or Julia program could crash.
  In C and C++, take turns from the first call of a batch to its commit.
  `close` waits for the run another thread is adding.
- A closed file opens at once, also while a program started during the
  writing still runs; it was refused as "not an HDF5 file" until then. A
  file still being written is now said to be.
- A forked process can no longer add to, finish or damage a file its parent
  is writing. A worker forked during the writing reads the finished file; it
  saw the file as it was at the fork, and its append removed the runs added
  since.
- A file that the same program is still writing is refused by `open` and
  `append` (E1). It read as a file without runs, and appending to it lost
  the runs being written.
- An append keeps the file's group and owner where the system allows,
  and refuses a file the user may not write; it replaced both. Missing
  permissions are named.
- A note, a `method` or a model's text longer than an attribute holds (about
  65,490 bytes) is refused while appending too; `extract` and `write_copy`
  could not copy a file with one.
- A changing-mesh study closed before its first run takes runs with cells.
- `validate` finds values, constants and model arrays that were never
  written (E20), as another HDF5 tool can leave; they read as zeros. A
  damaged group, dataset or part of a model is named and refused (E23),
  where it was missing without a word. A role that is not text is found (E3). Rows and cells it names say
  that they count from 0.
- Notes written by another tool are read as they are: true was read as 0,
  small integers as true or cut. One that is not a single text or number is
  left out, and `validate` says so (W5).
- An append that finds a difference names it with both files' values, such
  as the units of a result.
- Text that is not UTF-8, in units, `writer`, `method` or a vector's name,
  is refused when given.
- A model's int8 array holds booleans, and any other value is refused (E18),
  also when a file is read; it came back as true. Give int32 or int64.
- A file whose numbers are stored in a type that is not one of HDF5's
  standard integers or IEEE floats is refused (E4, E3 or E18). It passed as
  valid, and appending to one could end the program. Files from h5py,
  netCDF4, MATLAB and Julia with standard types are read as before.
- A large batch is stored in time with its size. A call of `add_runs` with a
  few million rows, or one run of millions of nodes, took time with the
  square of it.
- A new file whose program was stopped before closing it says that it is not
  finished: delete it and run the job again. It was "not an HDF5 file" or
  had a member that could not be opened.
- A file that cannot be opened says why, such as "Permission denied" or "Too
  many open files", also from `validate`.
- A misspelt name is named; `add_run` said that the right one needs a value.
- A batch of 0 runs that holds values is refused (E5); its runs were lost.
- `validate` reads coordinates and mesh labels whole, to find damage in them,
  so it takes longer on a file with a large mesh. So do `extract`,
  `write_copy` and `append`, which validate their source first.
- On Windows, a program started while a file is open to read no longer keeps
  an append from replacing the file.
- A study with thousands of parameters and labels closes; it goes without
  the `coordinates` attribute that netCDF tools use.
- `gamut/2`: units that are not UTF-8 are refused when given (X9), not on
  publication. A file that does not fit on the disk says that the disk may
  be full.

### Python

- Masked arrays with a masked value are refused; the fill value under the
  mask was stored as data. A single `numpy.ma.masked` result stays NaN.
- Labels and other text given as bytes, as h5py reads them, are taken as
  UTF-8. They were stored as `b'x'`; runs appended to such a file with the
  label `x` make a second category.
- `pandas.NA` as a label is refused, as None and NaN are, and so are two
  DataFrame columns of one name; the last one was stored.
- Where a label's names are numbers, an integer that is another name's code
  is refused; give names as text.
- Cell types, offsets, connectivity, mesh labels and counts are refused
  when an integer cannot hold them; they were cut or wrapped. So are mesh
  labels of several columns, and `points`, `cells` or `mesh_labels` that are
  not one per run with a geometry per group.
- A model-data key holding "/" is refused, as one array could replace
  another; nest a dictionary instead.
- A label given to `add_run` as a one-row Series or DataArray is refused;
  its printed text was stored. Give the name itself; one value picked from
  a DataArray is taken.
- `cells` and `mesh_labels` given without `points` are refused, in MATLAB
  and Julia too; they were left out.
- pandas' nullable numbers are taken as numbers with pandas before 2.2, and
  float32 results stay float32 when nullable or big-endian.
- `get_mesh_label(name, row)` on a shared mesh returns one code per node or
  cell, in Julia too; it had one more axis, of length 1.
- One name given as text is one name: `trained_on`, a model's `inputs` and a
  label's `categories` took its letters one by one, so a model file named no
  study it was fitted on.
- `evaluate` takes a DataFrame, as `add_runs` does.
- A signal handler may close a study while it adds a run; the process
  crashed. The run being added is not stored.
- `GamutError` can be pickled, so it reaches the parent of a worker process.
- An interrupt as a study closes no longer ends the process.

### Command line and VTK

- `gamut append` refuses a document whose units, roles, constants, mesh or
  other declarations are not the file's; it stored the values as if in the
  file's units. Units are compared as text: write `m/s` as the file does.
- `gamut build` and `append` check each run's field files against its own
  mesh on a changing mesh, refuse a repeated name and an integer no float64
  equals, and store int64 parameters. Line numbers count blank lines.
- `gamut get` refuses coordinates, and mesh labels that are not one line per
  run, in a CSV; it applies `--zone` to them and writes int64 values exactly.
  `--where ""` and `--zone ""` are errors; an empty condition selected every
  run. Outputs have a new file's permissions, or those of the file replaced.
- CSV and JSON are UTF-8 on every system, with or without a byte order mark.
- `gamut-vtk import` refuses integer arrays of several components, integers
  no float64 equals and files VTK could read only in part. With
  `--parameters`, a file name means the run in the folder given; it meant one
  beside the table, which could be another campaign's.
- `gamut-vtk export` gives each run its own file when names collide, keeps
  vector components on their axes, no longer overwrites a field named like a
  vector, and reports what it leaves out.
- `gamut-vtk import` takes point clouds that differ in their number of
  points, as a changing mesh, and a `time` column without a `group` as the
  steps of one run.
- `gamut-vtk export` stops and names the file when the disk is full. It could
  report success with a file cut short, or crash inside VTK.
- `gamut.vtk` takes `~` in a path as the home folder for every file; an export
  put its tables in a folder called `~`.
- `gamut get` says on stderr when no run meets the condition.
- `gamut-vtk` reports a missing folder, a multiblock file or an unusable
  output as a problem, also under `--json`.
- Ctrl-C during `gamut append` or `gamut get -o OUT.gamut` leaves the file
  as it was and no output; the runs had been added.
- `gamut info` lists notes, private records and label names that no run has,
  which a smaller study made by `gamut get` still holds; `--json` adds
  `notes` and `private_records`.
- A full disk or a closed pipe on the standard output no longer changes the
  exit status of an append that was done.
- `gamut build` and `append` name the run whose field file is missing or of
  another length, also on a shared mesh, and a column nobody declared.
- `gamut-vtk import .` names the study after the folder; it wrote `..gamut`.

### MATLAB, Julia, C++ and Rust

- MATLAB: `evaluate` checks every value of an int64 array input given as
  doubles, and refuses text for a number, whose character codes it took.
  Julia refuses characters too.
- Julia: a number or a name alone is taken as one run or one input row. A
  name was split into its letters.
- Julia: a Float32 column whose type admits `missing` stays float32.
- Rust: `evaluate` refuses an array whose shape does not hold its values.
  An input given twice is refused in Rust and C.
- MATLAB: `addModel` warns (`gamut:rowVector`) of a row vector, which comes
  back as a column: a loaded model could then answer wrong numbers or fail.
  Keep such numbers as columns.
- MATLAB: `addRun` and `addRuns` refuse a struct array, of which only the
  first run was stored. Give `addRuns(struct2table(r))` for one struct per
  run. `evaluate`, fields and declarations refuse one too, which also catches
  names written in single braces inside `struct()`.
- MATLAB: `addRuns` refuses an empty column; it added no runs when that
  column came first. A column with the wrong number of values is named.
- MATLAB: `addRuns` takes one run whose columns are arrays, and text as one
  label name. `evaluate` takes a table of inputs.
- MATLAB: a mesh label declared as text, `struct('zone', 'node')`, is on the
  nodes. The text was ignored and the label put on the cells.
- MATLAB: complex values are refused; their imaginary part was dropped.
  `getPoints` refuses several rows; it returned the first one's points.
- MATLAB: undefined categorical and missing string labels, char matrices
  and 2-D cells of model text are refused.
- MATLAB: `'precision'` applies to parameters and arrays, where it was
  ignored; one named int64 takes integer classes, and float32 is refused. A fractional `axes` or
  `nNodes` is refused, and `run_group`, `round_bits` and `with_respect_to`
  are refused with the MATLAB spelling.
- MATLAB, C++: text with a NUL inside it is refused; it was cut there.
- MATLAB, Julia: group geometries that are not one per run are refused.
- Julia: model-data keys holding "/", text matrices in model data and a
  missing label given to `evaluate` are refused. A text column whose type
  admits `missing` is accepted when none is.
- C++, Rust: `add_runs` refuses an array whose shape does not hold its
  values.
- Every language: `get_mesh_label` refuses a name that is not a mesh label,
  and `get_scalar` an integer that a float64 cannot hold.

## 3.0.0 (2026-12-21)

### Choose the file format

The original APIs still read and write `gamut/1`. Opening a file leaves its
format unchanged. Choose the exchange API to create `gamut/2` studies,
model contracts and predictions. Both ship in the same C, C++, Python,
Julia, Rust and MATLAB packages.

- Inspect either format with `gamut info` and check it with
  `gamut validate`. Both commands read a whole `gamut/2` file and stop
  at the first refusal. An unrecognized format or retired draft now
  gives X1 at identification. The other commands still use `gamut/1`.
- Put fields on different supports in the same row, or give arrays
  their own named axes. Keep site IDs, cell IDs, units, correspondence
  and reasons for missing values with the observations.
- Declare a model's field and row inputs and results. Your application
  supplies the evaluator. The resulting prediction records the model and
  query IDs and revisions the producer declares.
- Use `exchange_migrate inspect` from the native package to check what
  can move to a new file. Keep the original and the receipt. Files marked
  `gamut-draft/2` need a fresh export.
- The first 3.0 reader remains the compatibility baseline for `gamut/2`
  for at least two years after release. Incompatible changes require a
  new format marker. Review the storage limits before migrating.
  The reader loads a whole study and its values are uncompressed.

### Appending and copying gamut/1 files

Append preserves `evaluated_from`. To extend a prediction, write another
file with the same model file ID and append that file. An ordinary row
append cannot set the reference or add rows to an existing prediction.
Evaluation requires a model file ID. Evaluation and append refuse
malformed prediction references or distribution markings. Extract
refuses private records it cannot preserve.

Writers check the combined category table size before growing tables.
A name wider than the current table is written into a replacement before
the previous table is removed. Validation keeps checking other columns
when it encounters an unreadable one. Bounds in diagnostics retain the
precision needed to recover their values.

### Building against Gamut 3

- The core library is named for its major version: `libgamut3.so`,
  `libgamut3.dylib`, or `gamut3.dll` with the import library
  `gamut3.lib`. Software built for Gamut 2 that finds its core by name
  does not load this one. Link C and C++ programs with `-lgamut3`. The
  CMake package is still `gamut::gamut`: `find_package(gamut 3.0)` finds
  this core and `find_package(gamut 2.0)` does not.
- Python and Julia read the core's version before any other call,
  including for a core named by `GAMUT_LIBRARY`. A core of another major
  version, a library that is not a Gamut core, or a missing file stops
  with a message that names the file and says what to set. Python stops
  on `import gamut`, Julia at the first call.
- Python also stops on import when the core lacks any function it calls,
  among them `gamut_evaluation_begin_external`, instead of when
  `gamut.evaluate` is called.
- MATLAB's `build_mex` takes only a core named for Gamut 3, and the Rust
  crates link `gamut3`.

### Rewriting an original study

`write_copy` (`writeCopy` in MATLAB) now refuses a rewrite that would
drop information while keeping the file's identity. Earlier versions
could report success after omitting an unfamiliar record. A file may
still open and pass validation. If the writer cannot reproduce a
declaration, the error names the object and the destination stays
absent. See section 17 of the specification.

### Unsigned byte arrays

`gamut_tree_set_array` now accepts `GAMUT_UINT8` for `gamut/2` model
operations. In `gamut/1`, `gamut_add_model` rejects these arrays.
Check the return value of both calls.

### Breaking change to model evaluation

Applications now supply the evaluator for every model type. The
`gamut/1` layout is unchanged. Existing nearest-run models still open,
validate and copy, and their saved predictions read as ordinary studies.

- Python, MATLAB and Julia no longer supply a `Nearest` class. Register
  the software for each type you evaluate. In Julia, use
  `GamutFile.register_model_type(name, loader)`.
- Rust's `gamut::evaluate` takes the evaluator as its fourth argument.
  Return a `gamut::Answer` with the shape you computed. Use `.into()`
  on a vector for a scalar per row or on a `gamut::Array` for a field.
  Use `Study::model_array` and `Study::model_strings` to read stored data.
- C callers start with `gamut_evaluation_begin_external` in place of
  `gamut_evaluate_begin` or `gamut_evaluation_begin`. Answer every model
  returned by `gamut_evaluation_ready`, including nearest tables. The
  table inspection functions remain available. The library no longer
  exports `gamut_nearest_call`.

Validation now catches empty input declarations and legacy tables
whose stored data or requested outputs violate section 7.5. Some
malformed files that previously passed validation now report E17.

### Corrections to model exchange

- A position derivative now takes one rows × nodes × axes answer and
  writes each field from its own axis. Earlier versions could repeat
  the same values for different axes. Recompute affected predictions
  from their original model and inputs.
- Python, Julia and MATLAB pass the dimensions of evaluation coordinates
  to the core. Give the values in row × node × axis order. C programs
  can use `gamut_evaluation_coordinates_array` to check all three
  dimensions or keep the flat buffer interface.
- Every reply now includes its array dimensions. Reversed dimensions
  or a flattened field can fail with E5 even if the element count
  matches. Replace `gamut_evaluation_answer` with
  `gamut_evaluation_answer_array` and supply the rank and extents.
- MATLAB preserves extra application data alongside legacy tables.
  For a scalar output return an N-by-1 column, including `zeros(0,1)`
  for zero rows. A row vector with multiple values or `[]` fails with E5.

### Exact validation of integer inputs

Validation now reports W4 when an int64 parameter or array entry lies
outside the declared limits even by one count above 2^53. Earlier
versions could round the value to the limit during validation. The duplicate-time
check (W9) also keeps distinct integer ticks separate. Stored values
are unchanged.

### Label widths in copies and predictions

Selecting rows, copying a study or writing predictions now keeps the
stored width of row and mesh labels. Earlier versions could narrow int64
codes to int32 or refuse a mesh with larger identifiers. New labels still
default to int32.

### Rounding declarations on results

Copying a study or extracting rows now keeps the stored result bits and
the original int32 or int64 BitRound count. Earlier versions could round
values again or report a large count as a smaller one.

Python, Julia and MATLAB refuse requests that cannot reach the core as
an exact integer. A stored count outside 1 to 22 for float32 or 1 to 51
for float64 remains readable. Appending to that file or evaluating a
model with that count now fails before adding values.

### MATLAB row ids are int64

`Study.addRun` and `Study.addRuns` now return `int64` row ids, matching
`getRowIds`. The shapes stay the same. A single run returns a scalar
and a batch returns a row vector, 1 × 0 for an empty batch. If existing
code expects `double`, convert explicitly with `double(ids)` only when
all ids are at most 2^53. Above that limit, distinct ids can round to
the same value.

### Python returns values in their stored units

Python now leaves conversion to the caller, as the other bindings do.
The file format and unit declarations are unchanged.

- Remove the `units` argument from reads, whether passed by name or
  position. Check `study.describe(name)["units"]` before converting.
- Pass numbers or arrays in the declared units to `add_run`. A pair
  such as `(35000, "ft")` is refused even when the file declares feet.
  Keep `(number, "units")` when declaring constants in `create`.
- Install `bijective-gamut` without the retired `units` extra. The
  package no longer uses Pint.

## 2.3.2 (2026-11-26)

The file format (`gamut/1`) and the C interface are unchanged.

- A write that the disk has no room for no longer crashes the process
  (#175). `close()` raised its error and the process then died with SIGSEGV
  while the file's HDF5 ids were released. Each id is now closed with the
  close call of its type. When HDF5 cannot close a dataset or flush or
  close the file, adding runs, flushing and closing stop with "cannot write
  the file (no space left on the device?)" and say what became of it: a new
  file is removed, and a file being appended to is unchanged, with the copy
  the runs were written to removed. The writer lets go of the file at
  that point, and every later call on it repeats the error. HDF5 does not
  free a file whose last close failed: the metadata its cache held then
  stays allocated until the process ends, once for each file that fails
  this way. That is about 0.7 MB for a small file and more for a file
  with many objects; HDF5's cache holds up to 32 MB by default.
- A new file that cannot be written at all (a disk with nothing free) is
  reported as that, with the system's reason or "no space left on the
  device?", and no empty file is left at its path. It was reported as "an
  existing file is never replaced", and the empty file left behind made the
  same create fail again once there was room.
- A new file that is given up, by `abandon` or because it could not be
  written, is removed at the path it was created at. A file created by a
  relative name was removed relative to the program's current folder at
  that later moment, which could remove another file of the same name. The
  error says so when the file could not be removed.

## 2.3.1 (2026-11-26)

The file format (`gamut/1`) and the C interface are unchanged.

- The packages (the Python wheels, the MATLAB toolbox and the release's
  cores) link HDF5 2.2.0 in place of 1.14.6. It has the fixes for the 27
  security flaws that the HDF Group's CVE list names in 1.14.6, among them
  CVE-2025-2308, CVE-2025-2309, CVE-2025-6269 and CVE-2025-44904. Files are
  written as before, because Gamut sets HDF5's format bounds itself: Gamut
  2.3.0 and other readers on HDF5 1.14 read them, and this release reads
  theirs. Building HDF5 with `tools/build_deps.sh` now needs CMake 3.26 or
  later. `licenses/hdf5.txt` is HDF5 2.2.0's license, which carries the
  Lawrence Berkeley and Lawrence Livermore notices itself, so
  `licenses/hdf5-lbnl.txt` is gone.
- Julia: GamutFile is not yet in Julia's General registry, as the 2.3.0
  notes said it would be. Add it from the release's tag:
  `Pkg.add(url="https://github.com/bijective-systems-org/gamut", subdir="julia", rev="v2.3.1")`.
- The core builds and runs against HDF5 2 as well as 1.14 (HDF5 2 reads a
  stored chunk with `H5Dread_chunk2`; a chunk whose stored size differs from
  its index is E23).
- HDF5's own error printing stays off on every thread that calls the core,
  not only the one that loaded it, so a thread-safe HDF5 (such as Julia's
  `HDF5_jll`) prints nothing when a call fails.

## 2.3.0 (2026-11-18)

The file format (`gamut/1`) is unchanged: arrays are an addition within
it (specification §17). The C interface only adds calls.

- Arrays: an input with a fixed number of values per run, such as a wall
  temperature at 200 stations or 40 shape coefficients, with no mesh
  (specification §3.9). One unit, a role (design or condition) and, in a
  model file, one pair of bounds hold for all its values. Declared with
  `arrays={"wall_t": {"units": "K", "length": 200}}` in Python (and the
  same in MATLAB, Julia, C++, Rust and C, `gamut_declare_array`), given as
  runs × length and read with `get_array`. A model's `inputs` may name
  one, and reads it as rows × length; the built-in nearest model takes
  arrays, each input's number of values given in its new `widths`.
  Evaluation takes an array rows first (`gamut_evaluation_array` refuses
  one given length × rows) and writes it into the answer; `outside`, the
  W4 findings and `gamut info` go value by value. The format stays
  `gamut/1`: an array is stored as a dataset whose role is
  `design_array` or `condition_array`, which earlier readers ignore.
  Earlier releases still read a data file that has arrays, without them
  (their validator reports W5); they cannot validate a model file whose
  models read one (E17) or evaluate it, and appending to or copying a file
  that has arrays needs this release: an earlier one leaves the array
  short of the new rows, or out of the copy. This release refuses to read
  or append to an array left short that way (E5), and says why.
- `append` takes several source files at once (a list in Python, a cell
  or string array in MATLAB, a vector in Julia, `append_files` in C++ and
  Rust, `gamut_append_files` in C, several files on the command line).
  The result is that of appending them one by one, made in one session:
  the destination is copied once rather than once per file, and gets
  every file's runs or none. An error names the file it is about.
- The writer refuses a derivative with respect to coordinates along an
  axis the coordinates do not have (E13). It used to write the file, which
  the validator then refused with the same rule.
- The conformance corpus has a case for every rule of the specification:
  E24 and W11 had none, and five more clauses of E8, E15 and E20 are
  covered.
- Appending is safe against a crash: the runs go to a copy beside the
  file (`<file>.appending-…`, a clone where the filesystem makes one) that
  replaces the file when it closes. A process killed while it appends, or
  a write that fails, now loses only that session's runs; it used to be
  able to leave the whole file unreadable (#92). `append` adds all of a
  source's runs or none. A second process opening a file to append while
  one does is refused by name (a lock on `<file>.appending`), and readers
  keep reading the file meanwhile; both used to fail with "cannot open as
  an HDF5 file". Appending needs write access to the file's folder.
  Julia's `do` block, like Python's `with`, gives a file up when its
  close fails; it used to close a second time and could publish runs
  while reporting the failure.
- The Julia package is named `GamutFile`, after the General registry's
  convention for file-format packages, and is added from the registry:
  `Pkg.add(name="GamutFile")`, then `using GamutFile`. Calls are spelled
  `GamutFile.open` and so on; nothing else changes. The format, the files
  and the other languages keep the name `gamut`.
- `Nearest` takes `x` as points × columns as given, in Python, MATLAB and
  Julia, and the core refuses another shape (E17). It used to be reshaped
  to fit first, so columns × points passed and stored pairs of one
  column's values. One column may still be a plain list of points.
- A field read refuses `cells` on a node field and `nodes` on a cell
  field, naming the one to use; either used to select by position
  whatever the field's location. Julia also refuses `nodes` and `cells`
  together, as Python and MATLAB do. The command line's `--zone` reads
  through the field's own keyword.
- The specification (§17), the validation page and CONTRIBUTING say that a
  reader ignores an attribute, group, role or statistic word it does not
  know and goes on, and that the validator reports it (W5). They said a
  reader reports W5; no reader does.

## 2.2.0 (2026-11-04)

The file format (`gamut/1`) is unchanged; the C interface only adds calls.

- Appending runs from a file whose portion marking is not the
  destination's is refused (E27, a refusal and never a finding of
  validation, as E25), so runs no longer lose their marking unseen. Runs
  from an unmarked file take the destination's; an empty marking is none.
  The caller may state the marking the result carries, which the
  destination then carries whatever the two files did: `marking=` in
  Python and Julia, `'Marking'` in MATLAB, a third argument in C++,
  `gamut::append_marked` in Rust, `gamut_append_marked` in C, and
  `--marking` on the command line, where a document's `portion_marking`
  meets the same rule (`gamut_check_marking`) and E27 exits 2, as E25
  does. Specification sections 8, 11.5 and 16 say so.
- Opening a marked file shows its marking, once per file in a process
  (and once for a model file and the answers evaluated from it): a block
  the core composes the same way in every language, with the marking
  whole and control characters, invalid UTF-8 and bidirectional overrides
  shown as U+FFFD. Python prints it on `sys.stderr`, Julia logs it with
  `@info`, MATLAB issues the warning `gamut:marking`, and C, C++, Rust and
  the command line print it on stderr. `set_marking_notice` in Python,
  Julia, C++, Rust and C (`gamut_set_marking_notice`) routes it or turns
  it off, as do `warning('off', 'gamut:marking')` in MATLAB and
  `gamut --no-marking-notice` and `gamut-vtk --no-marking-notice`.
  `gamut info` shows the marking as that
  block in its output, where it printed the raw text before.
- A root text attribute holds at most what HDF5 writes in a header that
  opens again: 65504 bytes less its name padded to 8 (65496 for `title`,
  `license` and `source`; 65488 for `references`, `portion_marking`,
  `evaluated_from` and `trained_on`), refused before anything is written.
  HDF5 1.14.6 accepted a few bytes more and wrote a root it could not open
  again. A stated marking for `append`, or for `gamut append` with a
  document, is checked before the destination is opened, so a refusal
  leaves its bytes as they were. Specification section 8 and
  `help(gamut.create)` give the limit.
- The specification and guide said a batch refused for its data leaves
  the file as it was. It adds nothing and changes no run, but opening a
  file to append and closing it can change its bytes and the metadata a
  writer sets on close, as it always has; they now say so.
- `gamut-format` stays at 2.0.0. Its 2.1.0, which only installed
  `bijective-gamut`, is yanked: both names install the same `gamut`
  module, so upgrading `gamut-format` to it removed that module. To move
  an environment, `pip uninstall gamut-format`, then
  `pip install bijective-gamut`; one broken by the upgrade is repaired by
  `pip install --force-reinstall --no-deps bijective-gamut`.

## 2.1.0 (2026-10-30)

**Upgrading from 2.0.** The file format (`gamut/1`) is unchanged, and the
C interface only adds calls, so programs written for 2.0 build and run
against 2.1; what `evaluate` now does differently is listed below. To
move from `gamut-format`, uninstall it, then install `bijective-gamut`
(see 2.2.0).

- The Python package is now `bijective-gamut` on PyPI, and the Rust crates
  are `bijective-gamut` and `bijective-gamut-sys`; the code still says
  `import gamut` and `gamut::`. `gamut-format`, the name through 2.0.0,
  was published at 2.1.0 to install `bijective-gamut`; that release is
  yanked (see 2.2.0).
- Rust: the `bijective-gamut` crate (`gamut` in code), over
  `bijective-gamut-sys`, the declarations of `gamut.h` that
  `rust/gamut-sys/generate.py` writes from it. It writes and reads
  data files with the calls of the other languages, evaluates model files
  whose models are the built-in nearest neighbor, and is held to the
  corpus. Every example has a Rust tab, and the reference a Rust page.
  The crates are added from this repository's release tag (not yet from
  crates.io).
- `related` in every language, read in the core: what describes a result
  (its standard deviation, quantiles and derivatives, and the parts of its
  vector) comes from `gamut_related` in the C interface. MATLAB
  (`study.related(name)`) and C++ (`study.related(name)`, a
  `gamut::Related`) gain it, and Python's and Julia's now read it from the
  core, so the four agree.
- `evaluate` is one implementation, in the core: the `gamut_evaluation_*`
  calls check the inputs (E2, E5, E9, and the W4 finding, with one
  message in every language), run the built-in models and write the data
  file. Python, MATLAB and Julia only call the registered model types, and
  a C program can evaluate a model file itself. `gamut_evaluate_begin`
  stays for 2.0 callers. Along the way:
  - coordinates given to `evaluate` are the data file's, per run, as
    section 7.4 says; they were dropped for a model file whose mesh is
    fixed;
  - an int64 input past 2^53 is compared with its bounds exactly and
    evaluated, where it was refused (E4);
  - W4 says in how many rows an input lies outside, the same in every
    language;
  - a model file whose results read one model output at two widths (a
    scalar and a field) is refused (E17) before any model runs;
  - in Python, a complex, boolean or text input or coordinate is refused
    (E4), where it was cast.

## 2.0.0 (2026-10-29)

**Upgrading from 1.3.** The file format is unchanged (`gamut/1`), so
files move between 1.3 and 2.0, short of the new limits below. Code
written for 1.3 can stop at, or behave differently after, these changes;
the fixes further down also correct results that were wrong, such as a
`select` on int64 values past 2⁵³.

- Creating a file never replaces an existing one: `create`,
  `create_model`, `extract`, `write_copy`, `evaluate` with a path,
  `gamut build`, `gamut-vtk import`, and `gamut get` without `--force`.
- A parameter is float64 unless declared int64; integers given to it no
  longer make it int64.
- In MATLAB, `[]` as rows, nodes or cells selects none; `':'`, or leaving
  them out, selects every one.
- Input that was stored wrongly is refused: a field given sites × runs (a
  square array cannot be told apart, and is taken as runs × sites), a
  label given `None` or NaN, a fractional, out-of-range, text or boolean
  value for an int64 model input, an integer that float64 would round, a
  group member given two different geometries in one batch, and a
  negative `--rows` position on the command line.
- A file whose category tables together, or a model whose arrays
  together, pass the cap one table or array had is refused (E26) when it
  is opened or read; 1.3 allocated for them without limit.
- In C, every array argument comes with its length, and every array the
  core fills with its capacity: `gamut_batch_values` takes `first_axis`;
  `gamut_geometry_points`, `gamut_geometry_cells`, `gamut_tree_set_array`
  and `gamut_nearest_call` take counts; `gamut_shape` and
  `gamut_tree_array_info` take `rank, shape, capacity`.
  `gamut_units_parse` is `gamut_units_valid`.
- On the command line, every failure under `--json` is
  `{"problems": [{"rule", "path", "message"}]}`; it was `{"error": {...}}`
  or `{"problems": [{"key", "message"}]}` by command, and argparse's own
  mistakes printed text (`validate` still prints its findings). Success
  documents no longer carry an empty `problems`. A misused `gamut get`
  exits 2 before creating its output.
- In Python, `related(name)["vector"]` lists the vector's parts only, as
  Julia did; a statistic or derivative of a part that carries the same
  `vector` was listed among them.
- Python 3.11 or later is required (3.10 reaches its end of life this
  month), NumPy 1.26 or later (it was 1.24, never tested) and Julia 1.10
  or later (it was 1.9, never tested). MATLAB R2023b or later is
  unchanged. Each minimum is now tested, with Python 3.14 too, and **none
  of them rises within 2.x**.
- In C++, `get_parameter<T>` and `get_constant<T>` name the type: `double`,
  or `int64_t` for a value declared int64. Another type is refused rather
  than rounded or truncated.
- Two rules each split in two: appending to a file whose growable
  dimensions are fixed is E25 (it was E20, which keeps storage the format
  forbids), and a limit reached is E26 (it was E23, which keeps storage a
  reader cannot read). Code that tests for E20 or E23 checks the new
  codes too.

The rest of this section says what changed and why.

Creating a Gamut file never replaces an existing one. `create`,
`create_model`, `evaluate`, `extract` and `write_copy`, in every language
and in C, `gamut build` and `gamut-vtk import` refuse a destination that
exists and leave it as it was; 1.3.0 and earlier replaced it. A script that
writes the same name on each run now stops at that refusal on its second
run: choose a new name, or remove the previous output yourself first. To
add runs to an existing file in Python, open it with
`gamut.open(path, mode="a")`. A `gamut build` that failed part way used to
delete the file it had replaced.

A parameter is float64 unless declared int64 (`"dtype": "int64"`; in C++,
`declare_parameter<int64_t>`). 1.3.0 and earlier stored an undeclared
parameter as int64 when its first values were integers, so a Python sweep
begun with `range(0, 11, 2)` refused 2.5 when appended to, and the same
program wrote int64 from Python and float64 from MATLAB. Files are
unchanged: an int64 parameter stays valid and reads as before. Code that
gives integers to an undeclared parameter now writes float64; declare
int64 where whole numbers are meant.

A refused replacement of an attribute (a value of about 64 KiB or more)
keeps the attribute's previous value. Before, the previous value was
deleted first, so the refusal lost it.

A field given the wrong way round, sites × runs instead of runs × sites,
is refused. It was stored scrambled, each run holding a mix of every run's
values. The C interface's `gamut_batch_values` takes a new `first_axis`
argument, the length of the caller's first axis or 0 for a flat array,
and the core refuses a first axis that is not the batch's runs. A square
array cannot be told apart and is taken as runs × sites.

A label given as `None` or NaN in Python is refused (E5); it used to
become a category named "None" or "nan". A category name that is not valid
UTF-8 is refused when the file opens (E4), in every language, where Python
raised `UnicodeDecodeError`. A position above 2⁶³ − 1 is reported as given
rather than wrapped to a negative number. `get_points` on a file with no
mesh says so, in every language, instead of asking for a row.

A group member given two different geometries in one batch is refused by
the core, in every language. MATLAB kept the first geometry silently.

`open` with a refused `threads` value closes the file it opened, in Python
and MATLAB; the file stayed open, and a later append to it failed. MATLAB's
`'compression', false` works; it always failed with an unknown command.

Appending two files in which one name is a parameter in one and a label
in the other is refused; it crashed the process. A `where` text with
parentheses nested deeper than 64 levels is refused; deep enough nesting
overflowed the stack and crashed. Appending to a file whose label codes
are int64, as §10.1 allows another writer to store them, works; it failed
with an internal error and left the file's columns of different lengths.

Values read from the file that locate others (a changing mesh's run
starts and instance numbers, cell offsets) are range-checked before any
arithmetic on them, so a damaged file is refused or reported (E21, E10)
instead of overflowing into wrong answers. `select` compares an int64
parameter or scalar exactly with an integer literal, one outside int64's
range included; as doubles, values above 2⁵³ that differ compared equal.
Appending a changing mesh's geometry to int64 mesh labels takes codes
beyond int32. BitRound no longer rounds a value near the largest finite float up
to infinity. Names are checked against ASCII letters and digits whatever
locale the host program has set.

E20 and E23 each meant two things a caller handles differently. E20 is
now storage the format forbids, and appending to a valid file whose
growable dimensions are fixed is E25: the file is read-only, and
`write_copy` makes one that grows. E23 is now an object a reader cannot
read (a chunk index it cannot use, a chunk of the wrong size, a filter
that fails), and E26 is a count past one of the caps in
`docs/security.md`. SPEC.md, the corpus and every language follow.

The C interface states the length of every array it reads and the
capacity of every array it fills, so the core checks what a binding passes
instead of trusting it: the points' count, the offsets' count (one more
than the cells), a model array's count against its shape, and each
nearest-model column's length. `gamut_shape` and `gamut_tree_array_info`
take the rank, the shape and the shape's capacity, in that order, and
refuse a capacity below the rank. `gamut_units_parse` is renamed
`gamut_units_valid`, which says what its 1 means; it is the one function
that does not return 0 on success.

A group reachable by more than one hard link is walked once; a chain of
such groups made validation, append, extract and `write_copy` take time
that doubled with every level. `/private` may hold them, as §8 lets it
hold any structure; model data, a tree, refuses them (E18). The category
tables read when a file opens share one budget, the cap one table had, and
so does validation; a model's arrays read together share one budget, the
cap one array had (E26). Many tables, or many arrays, each under its own
cap could make opening a file, or reading or validating a model,
allocate gigabytes.

The command line reports malformed input as `error: …` with the exit
status the guide gives instead of a Python traceback: a build or append
document that is not JSON exits 1, and `--zone` without `=`, a zone name
not in the label's table, or a `--rows` position outside the file exits 2.
`--rows` positions are checked by the core for every output type; for a
`.gamut` output, `-1` meant the last row.

The validator checks what SPEC.md says and it did not: a model-data
array without its dimension scale (E19); an integer that is not int64 or
a number that is not float64 in model data (E18, which reading model data
now refuses too); a string attribute stored wider than its UTF-8 bytes
(E3); a derivative with respect to `coordinates` along an axis the
coordinates do not have (E13); and the vector and axis of a result whose
statistic this version does not define. A required object or attribute
that is absent is E2, whatever rule its contents would break: a label's
`category`, the mesh's `kind` and `support_id`, a changing mesh's
`instance_nodes`, the cell arrays. A table's repeated entry is reported
once.

SPEC.md settles where an independent reader could diverge. A units string
holding a space outside ASCII, such as a no-break space pasted from a web
page, does not parse (E7). Names use ASCII letters and digits. A scale's
encoding is what a writer produces, not a rule. A root dataset without a
`role` is ignored (W5). A file whose growable dimensions are fixed, as
some netCDF writers leave them, is valid and read-only: appending says so
and points to `write_copy`, which makes a copy that grows.

The corpus requires each rule case to break exactly its rules, in Python,
Julia and MATLAB; it accepted any extra finding. Its rule cases no longer
break rules by accident, every valid data file is appended to itself, and
it gains a valid file of int64 columns and hostile files of several large
tables and a deeply nested `where`.

MATLAB takes `"double-quoted"` strings wherever it takes text, notes and
model numbers included, refuses sparse arrays, and takes cell arrays given
as any integer class, read by their class; integer arrays
that were not double were read as int64, past the end of their buffer.
An open study keeps the MATLAB gateway loaded, so `clear mex` no longer
orphans it, and MATLAB finishes open files when it exits. A refused call
frees what it built before MATLAB reports the error. In Julia, the
library's symbols are looked up under a lock from any thread, and a study
left to the garbage collector removes its temporary file as `close` does.

The guide and SPEC.md say what an append costs when it is interrupted: a
batch refused for its own data leaves the file as it was, every such
check being made before the first write, but a write that fails or a
process killed while it appends can leave the whole file unreadable. Keep a copy of a file you cannot regenerate, or append each
job's own file at the end.

In MATLAB, `[]` as rows, nodes or cells selects none and `':'` (or leaving
them out) every one; `[]` meant every row, so the rows of a `select` that
matched nothing read the whole file. MATLAB passes integer arrays to the
core in their own class, so int64 codes above 2⁵³ are not rounded through
double. An int64 model input given fractional or out-of-range values is
refused in Python and MATLAB, as in Julia, instead of being truncated; an
unsigned array above int64's range is refused instead of wrapping. Julia's
`open` closes the file when its `threads` value is refused. An integer
written to a float64 parameter, scalar, field or coordinate, or given to a
float64 model input, that a float64 cannot hold exactly (past 2⁵³) is
refused (E4) in every language; it was rounded silently. Opening a file that does not exist says so, rather than
that it is not HDF5. A column with the wrong number of values names it and
both counts. A Python `Study` prints its path, kind, type and row count.

A group member repeated with the same values in another shape (4 × 2 and
2 × 4 points) is refused as a different geometry. Replacing an attribute
works however many one-character names the object already holds. The
validator checks a model-data scale's extent and attribute creation order
as it checks every scale. A `where` nested past the cap is E26, as the
limits in `docs/security.md` are. `gamut get` refuses to write over an
existing `.csv`, `.npy` or `.npz` output unless given `--force`, and
checks `--rows` without reading the rows.

A file whose `DIMENSION_LIST` attribute is not HDF5's list of dimension
scales (an integer, a string) is reported (E19) instead of crashing
`validate` and `open`: HDF5's scale calls follow the attribute as
references, and Gamut now checks its type before they read it.

## 1.3.0 (2026-10-25)

A file may carry a portion marking: a new optional root attribute,
`portion_marking`, holding free text the model's author set, which the
format does not interpret (specification sections 8 and 10.1). `evaluate`
copies it into every file evaluated from a model file that has one
(section 7.4), and `extract` and `write_copy` keep it. It is set with
`create` and `create_model` in Python (`portion_marking`), MATLAB
(`'portionMarking'`) and Julia (`portion_marking`), with `set_attribute`
in C and C++, and with the `portion_marking` key of a `gamut build`
document; `gamut info` shows it. Readers of earlier versions report it as
an attribute this version does not define (W5) and go on; they do not copy
it into an evaluation or a copy, and their writers refuse it.

## 1.2.0 (2026-10-23)

A file can no longer make a reader or a writer touch another path. A
dataset whose values HDF5 keeps outside the file, through external storage
or as a virtual dataset, passed validation and was read from that other
file (a constant as soon as the file opened), and appending wrote to it,
creating it if need be. Such a dataset is now an error (E22): the
validator reports it, opening refuses the file, and appending refuses it
before the file is opened to write. Appending also refuses a run-table
column that cannot grow (E20), before writing anything.

A read is refused (E23) before any buffer is sized when it would return
more than 2³⁰ values (8 GiB at 8 bytes a value); a file declaring billions
of rows made the Python, Julia and MATLAB layers allocate for them first.
The threaded reader no longer reads past its arrays when a field has fewer
axes than its selections.

The core reads compressed datasets itself, a chunk at a time, with one
path for one thread or many, and HDF5 is never handed a chunk it has not
checked. A chunk that is not stored whole, or that gzip does not inflate
to its full size, is refused (E23) on reading and before appending
rewrites it; HDF5 trusts these sizes, and a crafted chunk made it read past
its memory and return what lay there, or write past it when appending. A
filter other than gzip and shuffle is not read (E20). Reading a few
scattered rows or nodes is several times faster, up to twenty times on a
million-row table, and other reads and writes take the time they did.
Building the core needs HDF5 1.14 or later (every package carries 1.14.6).

MATLAB installs from a toolbox, `Gamut.mltbx`, attached to each release:
MATLAB R2023b or later on Linux, Windows or an Apple silicon Mac, and no
compiler. Each release also carries the core on its own for each platform
(`gamut-core-<version>-<platform>`, with its headers and CMake package) for
Julia, C and C++. Every package now includes the licenses of HDF5 and zlib,
which the core links in.

Evaluating a damaged model file is refused in every language when the file
lacks what evaluation reads: a nearest model's numbers (`columns`, `lower`,
`upper`, `x`, `outputs`; E17), or a declaration such as a parameter's
bounds, a result's model or output, or a model's type or inputs. Python
and Julia raised a key error and MATLAB a field error instead. In Python
and Julia, `related` likewise refuses a quantile without its `q`.

Calls from several threads no longer crash. HDF5 keeps state for the whole
process and is built without its thread-safety option, so two threads each
reading its own file could bring it down; every call that reaches a file
now takes its turn. `threads=` remains the way to read one large field
faster.

Appending from C, C++ or MATLAB refuses a file of another major format
version, as reading already did, and does so before opening the file to
write, which leaves it byte for byte as it was.

Messages say more about what to fix. A number left as text (`"4.0"` from
a spreadsheet) is named as such, rather than reported as a missing value;
an illegal name is refused with what a legal one is; W2 counts the rows
of each status and says when no status is named `converged`, the one
name that marks a run as usable; W1 names the group a split divides.

The languages agree in more places. `gamut_create` from C, or
`gamut::create` from C++, with a mesh and no `per` is refused (E6), as
Python, MATLAB and Julia already refused it, where it took `fixed`. Cell
offsets of the wrong length are refused (E5) in Python, MATLAB and Julia
before the core reads them, as the C++ layer already did, and so are a
nearest model's inputs of unequal length. A parameter given only one of
`lower` and `upper` is refused (E16) in Python, MATLAB and Julia, where the
other was taken as 0 or the one given was dropped. An evaluation that
fails leaves no file behind, in every language. In Julia, a `true` note is stored as the integer 1,
and `related` keys a derivative along each coordinate axis separately, as
in Python.

A run table from a spreadsheet goes straight in: Python's `add_runs`
takes a pandas DataFrame and `add_run` one of its rows, and MATLAB's
`addRuns` takes a table, as `readtable` gives, with labels as text or
categorical.

The README and the guide start from the simplest study, a table of runs,
shown in Python, MATLAB, Julia and C++, and step up to a mesh from there;
the guide opens on the pattern every file follows and lists its pages by
what a study has. It shows how to publish a train and test split, says
that only `converged` marks a run as usable, that a new category name
extends a label's categories, and that unit names are checked only when a
read converts them. MATLAB can read a file with `ncread` and nothing
installed. Installing covers xarray, Xcode for MATLAB on macOS, and adds
the Julia package at the release tag that matches the wheel.

`help(gamut)` opens on the whole pattern, `help(gamut.create)` documents
every declaration, and `llms.txt` gives coding agents what Gamut is for,
the pattern, the mistakes that are easy to make, and every page.

A model in a file has its own step in the README and leads the models
page: a quadratic, of a model type defined in a few lines, is fitted in
Python to the README's sweep, saved, and evaluated in MATLAB by a MATLAB
class of the same type, with no Python involved; the built-in nearest
model is evaluated from Julia and C++. `help(gamut.create_model)` and
`llms.txt` show the whole model pattern and its easy mistakes, and
`help gamut.registerModelType` in MATLAB says what `call` receives and
returns. A model's `save` that returns an object which is not model data
is refused with the object named, where Python reported a
zero-dimensional array; so are a list mixing text with other values and
text with more than one axis, which Python flattened into strings (E18).
`gamut info` names the studies a model was trained on, and a model's
one-line description. `bench/scaling.py` times writes and reads as run
tables, one mesh and a mesh per run grow.

An answer from `evaluate` says, row by row, which inputs lie outside the
range the model was fitted on, and how far. The answer already kept the
model's bounds on its parameters; `outside(name)` measures each row's
value against them, in the parameter's units: 0 inside or on a bound,
negative below, positive above, NaN for a missing value. A parameter with
no bounds is refused rather than reported as inside. The core computes it
once (`gamut_outside` in C) for any data file, and it is `study.outside`
in Python, MATLAB and C++ and `Gamut.outside` in Julia. `evaluate` still
warns as well (W4). The models page and the MATLAB, Julia and C++ pages
show the call.

The validator holds a mesh's computed coordinates to the writer's rules: a
computing model only in a model file whose mesh is per run, which must
name one (E16), and that model existing with its output named (E17). The
writer now also refuses a computing model without an output. An array
holding more values than the validator reads, 2²⁶, is now reported as
unchecked (W11) rather than passed over in silence.

Opening a file takes about a third less time (0.81 to 0.51 ms on the
benchmarks' capsule study): the reader opens each object once, for its
attributes, type and shape together, and leaves the storage settings to the
validator.

## 1.1.0 (2026-10-19)

A model file whose coordinates are computed by a model now evaluates. The
reader looked for the model's name only where coordinates are a group,
and section 10.3 stores them as a zero-length dataset, so evaluation asked
the caller for coordinates instead, and a copy of the file lost which
model computes them. The format is unchanged.

`study.model_numbers(id)` reads a model's stored numbers back as the
dictionary its `save` gave, whether or not its type is registered:
`modelNumbers` in MATLAB and `Gamut.model_numbers` in Julia. C programs
already had `gamut_model_numbers`.

## 1.0.0 (2026-10-18)

Version 1 of the format, `gamut/1`, and a new implementation. Before
version 1 the format and its libraries were called mestra (the 0.1 series
on PyPI).

The format ([SPEC.md](https://bijective-systems-org.github.io/gamut/reference/specification.html)) is redesigned around the study: a run
table with roles, statuses and splits; a shared mesh whose geometry is
fixed, per run or per member of a family, or a mesh per run; fields as one
block of runs × nodes; uncertainty and derivatives as relations; and model
files of the same shape as data. Files of the earlier `mestra/0` are
refused with a message naming their version.

A C++ core with a C interface implements the format, and Python, MATLAB
and Julia are layers over it, so every language gives the same answers.
The Python wheels link HDF5 statically, so the core never meets another
HDF5 in the same process.

Python has `create`, `open`, `append`, `extract`, `write_copy`,
`validate`, `create_model` and `evaluate`; the `gamut` command line
(`info`, `validate`, `build`, `append`, `get`); and `gamut-vtk`, which
turns a folder of VTK runs into a study and back. MATLAB, Julia and C++
(the header-only `gamut/gamut.hpp`) have the same calls in each language's
spelling, and C programs use the C interface, `gamut/gamut.h`.

Readers check sizes before using memory, never follow links and load no
HDF5 plugins ([security](https://bijective-systems-org.github.io/gamut/security.html)). The guide has fourteen pages,
each held to a runnable example by the tests, and the
[benchmarks](https://bijective-systems-org.github.io/gamut/benchmarks.html) cover two studies.
