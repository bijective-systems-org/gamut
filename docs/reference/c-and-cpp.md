# C++ and C

The library every language uses is a C++ core behind a C interface. Its headers:

| Header | For |
|---|---|
| [`gamut/study.hpp`](https://github.com/bijective-systems-org/gamut/blob/main/include/gamut/study.hpp), C++17 | studies of both formats, with the names of the Python package |
| [`gamut/study.h`](https://github.com/bijective-systems-org/gamut/blob/main/include/gamut/study.h), C | the same |
| [`gamut/gamut.hpp`](https://github.com/bijective-systems-org/gamut/blob/main/include/gamut/gamut.hpp) and [`gamut/gamut.h`](https://github.com/bijective-systems-org/gamut/blob/main/include/gamut/gamut.h) | append for both formats, plus extract, select, model files and the earlier calls for `gamut/1` |
| [`gamut/exchange.hpp`](https://github.com/bijective-systems-org/gamut/blob/main/formats/gamut2/include/gamut/exchange.hpp) and [`gamut/exchange.h`](https://github.com/bijective-systems-org/gamut/blob/main/formats/gamut2/include/gamut/exchange.h) | what only `gamut/2` has: model contracts, predictions, revisions |

The C++ headers are header-only, with exceptions for errors and standard
containers for data. All are installed with the library
([installing](../install.md)). For the study headers use
`find_package(gamut 3.1 REQUIRED)`. For a program that uses only calls
available in 3.0, `find_package(gamut 3.0 REQUIRED)` is enough. Link to
`gamut::gamut` in either case.

An example written in C++ has a C++ tab, quoted from a program in
`examples/cpp`; the [examples](../guide/README.md) say which are.
[`models.cpp`](https://github.com/bijective-systems-org/gamut/blob/main/examples/cpp/models.cpp)
evaluates a model fitted in Python. Run
[`07_models.py`](https://github.com/bijective-systems-org/gamut/blob/main/examples/07_models.py)
first in the same folder to write `lift_model.gamut`. Without CMake, one builds as
`c++ -std=c++17 run_table.cpp -I<prefix>/include -L<prefix>/lib -lgamut3
-o run_table`, `<prefix>` being where the library is installed. The
library is named for its major version (`libgamut3.so`,
`libgamut3.dylib`, `gamut3.dll`). A program linked against Gamut 3
does not find a 2.x core by that name.

## C++

### The same calls

`#include <gamut/study.hpp>` for studies of both formats.

| Python | C++ |
|---|---|
| `gamut.create(path, format=f, inputs=..., results=..., meshes=...)` | `auto study = gamut::create_study(path, f)`, then `study.input(name, entries)`, `result`, `mesh`, `label`, `mesh_label`, `axis`, and `study.start()` to check them together |
| `constants={"area": (12.5, "m2")}` | `study.constant("area", 12.5, "m2")` |
| `notes={"solver": "OpenFOAM"}` | `study.note("solver", "OpenFOAM")` |
| `source="my sweep"`, `title="Polar"` | `study.set("source", "my sweep")`, `study.set("title", "Polar")` |
| `meshes={"mesh": {"units": "m", "varies": "points", "group": "wing"}}`, one shape for the runs of each wing | `study.label("wing", {{"role", "group"}})`, `study.mesh("mesh", {{"units", "m"}, {"varies", "points"}, {"group", "wing"}})` |
| `frames={"body": "x aft, z up"}` | `study.frame("body", "x aft, z up")` |
| `frames={"wind": {"parent": "body", "origin": "same", "axes": {"x": "drag_direction", "z": "lift_direction"}}}` | `study.frame("wind", {{"parent", "body"}, {"origin", "same"}, {"axes", {{"x", "drag_direction"}, {"z", "lift_direction"}}}})` |
| `"origin": ([6.0, 0.0, 0.5], "m")`, and `"x": [1.0, 0.0, 0.0]` in `"axes"` | `{"origin", {{6.0, 0.0, 0.5}, "m"}}`, `{"x", {1.0, 0.0, 0.0}}` |
| `"reference_values": {"area": "sref"}` | `{"reference_values", {{"area", "sref"}}}` |
| `constants={"center": {"value": [-0.5, 0.0, 0.0], "units": "m", "vector": ["x", "y", "z"], "frame": "body"}}` | `study.constant("center", {-0.5, 0.0, 0.0}, {{"units", "m"}, {"vector", {"x", "y", "z"}}, {"frame", "body"}})` |
| `study.add_run(values, mesh=m)` | `study.add_run({{"gamma", 0.5}, {"cp", cp}}, m)` |
| `study.add_run(values, meshes={"wing": m}, row_id=7)` | `study.add_run(values, std::map<std::string, gamut::Mesh>{{"wing", m}}, gamut::RunIds{7, {}})` |
| `study.add_run(values, mesh=m, reasons={"cp": "failed"})` | `study.add_run(values, m, {}, {{"cp", "failed"}})` |
| `study.add_run(values, mesh="failed")`, `meshes={"wing": "failed"}` | `study.add_run(values, "failed")`, `study.add_run(values, {{"wing", "failed"}})` |
| `create(..., n_rows=n)`, then `add_mesh`, `add_quantity`, `add_label` | `study.n_rows(n)`, or `study.row_ids(ids)`, then `study.add_mesh`, `add_quantity`, `add_label` |
| `study.add_frame("wind", parent="body", ...)` | `study.add_frame("wind", {{"parent", "body"}, ...})` |
| `gamut.open(path, "a")`, then `add_run` | `auto study = gamut::add_to_study(path)`, then `study.add_run` |
| `gamut.open(path)`, either format | `gamut::open_study(path)` |
| `gamut.open(path, check="all")`, for `gamut/2` | `gamut::open_study(path, options)`, a `gamut::exchange::Options` whose `check` is `"all"` |
| `print(study)` | `std::cout << study`, or `study.summary()` |
| `study.names("results")`, `study.describe("cl").units` | the same |
| `study.describe("cl_std").relation.of` | `study.describe("cl_std").relation->of`; `relation` is a `std::optional` |
| `study.describe("wind").axes["z"]` | `study.describe("wind").frame_axes.at("z")` |
| `study.describe("cl").reference_values["area"]` | `study.describe("cl").reference_values.at("area")` |
| `study.describe().title`, `study.notes` | `study.describe().title`, `study.notes()` |
| `study.values("cl")` | `study.values("cl")`: a `gamut::Array<double>` |
| `study.values("p", rows=1, nodes=[0, 4])` | `study.values("p", gamut::row(1).nodes({0, 4}))` |
| `study.values("status")` | `study.values<std::string>("status")` |
| `study.reasons("cl")` | `study.reasons("cl")`: codes, whose words `gamut::reason_word` gives |
| `study.reasons("wing")`, one reason per row for a changing mesh | `study.reasons("wing")` |
| `study.reasons("position")`, one per coordinate for [positions stored as fields](../guide/03-geometry-families.md#when-a-design-has-no-mesh) in the vector `position` | `study.reasons("position")` |
| `study.mesh("wing", row=1)` | `study.mesh("wing", gamut::row(1))`, or `""` for the one mesh of a study |
| `gamut.Mesh(points, cells)` | a `gamut::Mesh`, whose fields have the names of the Python ones, and `dimensions` |
| `mesh.frame`, `mesh.coordinates` | the same; a vector on a mesh from a study has its own, `mesh.point_data.at("v").frame` and `.directions` |
| `gamut.validate(path)` | `gamut::validate(path)`, in `gamut.hpp` |

`entries` are the words of a Python declaration, as
`{{"units", "Pa"}, {"at", "cell"}}`, or the units alone where nothing else is said. An input says its
role, `"design"`, `"condition"` or `"time"`. `create_study` writes
`gamut/2` by default. In C, pass `NULL` as the format to `gamut_writer_new`
to use that default. `study.start()` ends the declarations, so that a wrong one
is refused before the first simulation. Without it the first `add_run` does so.
`study.values<T>` reads any number that `T` holds exactly. `study.data(name)`
gives the values in their stored type. `study.remarks()` of a new study lists
what a call remarked on, such as arrays that were left out, which stderr shows
too.

A missing value is NaN. In `gamut/2` a run gives the reason, such as `"failed"`,
in place of a whole result. For an array that misses some values, `reasons` has one
word for all that are NaN, or a word or code for each value, as
`{"", "failed", ""}`. `add_quantity` takes the same after the values. A NaN
without a reason is stored as `"unspecified"`, and a notice on stderr says how many
there are.

Numbers are stored as float64, or as float32 or int64 where the declaration
says `{"dtype", "float32"}` or `{"dtype", "int64"}`, and a result also as float32
where its values are all given as `float`. A constant has the type of the value given.
The points of a `gamut::Mesh` are doubles.
`{"dtype", "float32"}` on a `gamut/1` mesh stores them as float32.

Call `close()` to finish the file. A writer destroyed before that saves its
completed runs. A study written by column needs an explicit `close()`.
For `gamut/2`, `gamut::add_to_study(path)` also recovers completed runs from
a stopped program. Check `study.row_ids()` before adding more. When the
path of a `gamut/2` study was taken meanwhile, `study.move_to(path)` names
another before `close()`. Several threads can read one study or add runs to one,
and a study that is closed refuses every call.

These are for `gamut/1`, in `gamut.hpp`.

| Python | C++ |
|---|---|
| `gamut.open(path, "a")`, `study.add_run(values, fields=...)` | `gamut::open(path, "a")`, `study.add_run({{"gamma", 0.5}}, {{"cp", cp}})` |
| `study.select("mach > 0.7")` | `gamut::open(path).select("mach > 0.7")` |
| `study.add_runs(columns)` | `study.add_runs({{"alpha", alpha}, {"cl", cl}})` |
| `study.outside("alpha", rows=r)` | `study.outside("alpha", r)` |
| `study.related("cl")` | `study.related("cl")`: a `gamut::Related`, its std as `std_dev` |
| `gamut.append`, `extract`, `write_copy` | `gamut::append`, `extract`, [`write_copy`](../guide/09-combining-files.md#write-copy) |
| `gamut.set_marking_notice(show)` | `gamut::set_marking_notice(function)`, empty for stderr |

`gamut::OpenStudy(study.handle())` gives the calls of the first table to a study
that is open already in one of the other two headers.

Model files and private records of `gamut/1` are written and read through
`gamut.h`; `study.handle()` gives the open file to pass to it.

`gamut::create` stores fields and scalars as float64. For float32, four bytes a
value, declare one with `gamut_declare_result(study.handle(), ...)` and
`GAMUT_FLOAT32`, in place of `declare_field` or `declare_scalar`. `add_run`
takes doubles and `get_field` returns them either way.

### Conventions of the gamut/1 calls

`gamut::create` and `gamut::open` are the [earlier calls](earlier-calls.md) of
`gamut/1`. `create` takes the path, the writer, the mesh (`""` for a table of runs,
`"shared"` or `"changing"`) and how often the geometry changes (`"fixed"`,
`"run"` or `"group:<label>"`). Declarations come next, then the mesh, then
runs. `points` are nodes × axes in C order and `cells` a `gamut::Cells` in
VTK's convention, node numbers from 0. `points` carries no shape, so the
number of nodes is its length divided by the axes you declared. With 2
axes, leave z out: `x, y, z` triples would be stored as other points, and
nothing reports it unless a node field shows the wrong length. Each run gives its parameters and
scalars as numbers (a parameter is a double unless declared with
`declare_parameter<int64_t>`) and its labels by name, then its fields;
`add_run` writes it all or nothing and returns its id, and takes a
`gamut::Geometry` when the run brings its own points. An array, declared
with `declare_array`, gives a run its values as a `std::vector`. `add_runs`
writes many runs at once from a column per name, an array's as a
`gamut::Array` of runs × length.

`select` returns positions counted from 0, which every `get_` call takes
as rows: `gamut::all`, positions such as `{12}`, or
`gamut::Selection::range(start, stop)`. A field comes back as a
`gamut::Array<double>`: the values in C order and their shape. If you read
it into `cp`, `cp(run, k)` is one value. `gamut::open(path, "r", 4)`
decompresses large reads in four threads. On a changing mesh a field is read
one row at a time and has one axis, that row's nodes or cells.

`related` gives one standard deviation, and one result for each quantile
and derivative. If the file has two, it gives the last by name. To find
them all, look for the result's name under `"of"` in `describe` of each
result.

A call that is refused throws `gamut::Error`, whose `rule()` names the rule
of the specification (`"E7"`) when one applies and `path()` what it
concerns. A study closes when it goes out of scope. Call `close()` to
finish a file you write: it throws if the file cannot be finished (a
shared mesh never set), whereas leaving the scope then discards the file
silently. `abandon()` gives up on a file on purpose.

### A model file

The [example](../guide/07-models.md) uses a quadratic fitted in Python.
Check its declared type and its input before interpreting the numbers.
The application knows that this fit has three coefficients, highest
power first.

```cpp
const gamut::Study model = gamut::open("lift_model.gamut");
const auto fit = model.describe("models/fit");
if (fit.at("type") != "example.polynomial" || fit.at("inputs") != "alpha")
  throw std::runtime_error("expected a polynomial in alpha");

gamut_error err;
gamut_tree* tree = nullptr;
if (gamut_model_numbers(model.handle(), "fit", &tree, &err) != 0) throw gamut::Error(err);
const std::unique_ptr<gamut_tree, void (*)(gamut_tree*)> numbers(tree, gamut_tree_free);

int dtype, rank;
int64_t shape[8];
if (gamut_tree_array_info(tree, "coefficients", &dtype, &rank, shape, 8, &err) != 0)
  throw gamut::Error(err);
if (dtype != GAMUT_FLOAT64 || rank != 1 || shape[0] != 3)
  throw std::runtime_error("expected three float64 coefficients");

double c[3];
if (gamut_tree_array(tree, "coefficients", c, sizeof c, &err) != 0) throw gamut::Error(err);
auto lift = [&](double alpha) { return (c[0] * alpha + c[1]) * alpha + c[2]; };
std::printf("the model's lift at 2.2 and 7.9 degrees: %.2f %.2f\n", lift(2.2), lift(7.9));
```

```text
the model's lift at 2.2 and 7.9 degrees: 0.24 0.87
```

`gamut_model_numbers` returns a tree for any model type. Inspect each
array's rank, dimensions and element type before reading into a buffer.
`gamut_tree_keys` lists the keys in alphabetical order (`layer10` before
`layer2`), not in the order the model was saved with: look each number up
by its name. In a `gamut/1` model, `GAMUT_INT8` represents booleans. The
[`gamut/2` exchange](#gamut2-exchange) also accepts `GAMUT_UINT8` for
raw bytes in an operation's data. A tree containing those bytes cannot be saved with
`gamut_add_model`.

To save predictions as a study, start with `gamut_evaluation_begin_external`,
supply input columns and call `gamut_evaluation_ready`. For each model
it returns, read the requests and inputs, run the evaluator you trust
and submit each array in C order with `gamut_evaluation_answer_array`.
Give the number of elements, the rank (1 to 3) and the ordered extents,
rows first. For a scalar per row, pass rank 1 and the row count as the
single extent. Finish with `gamut_evaluation_finish`.
Freeing an unfinished evaluation removes its output.

For old files, `gamut_nearest_check` and `gamut_nearest_output_size`
inspect the stored tables. To evaluate one, use the same external
evaluator interface as for any other type.

## C

[`examples/c/one_mesh.c`](https://github.com/bijective-systems-org/gamut/blob/main/examples/c/one_mesh.c) writes the same
runs in C, with no wall label, and prints the last line.

### The conventions

- A function that returns `int` returns 0 on success and nonzero on failure.
  The exception is `gamut_units_valid`, which returns 1 for valid units and
  0 otherwise.
- A failed call fills the `gamut_error` it was given with a message and, when
  they apply, the rule of the specification and the path of what it concerns.
- The library keeps no pointer it was given after a call returns, with two
  exceptions. `gamut_set_marking_notice` keeps its function and context
  ([notes](#notes)), and an evaluation uses its model file until
  `gamut_evaluation_free`, so keep that file open.
- Handles are opaque: `gamut_file` for an open file, `gamut_strings` for a
  list of names.
- Arrays are the caller's, in C order. Positions count from 0. Each array
  comes with its length, and each array the core fills with its capacity,
  so the core can check them: `gamut_geometry_points` takes the count of
  coordinates as well as the nodes and axes they make.

```c
static gamut_error err;

/* Stops at the first failure and says what it was. */
#define CHECK(call)                                                                \
  do {                                                                             \
    if ((call) != 0) {                                                             \
      fprintf(stderr, "%s%s%s\n", err.rule, *err.rule ? ": " : "", err.message);   \
      exit(1);                                                                     \
    }                                                                              \
  } while (0)
```

### Writing

[`study.h`](https://github.com/bijective-systems-org/gamut/blob/main/include/gamut/study.h)
declares a new study with `gamut_writer_new` and `gamut_writer_declare`, takes
runs with `gamut_writer_run`, `_value`, `_text`, `_mesh` and `_add`, and finishes
with `gamut_writer_finish`. For a run without a mesh, `gamut_writer_no_mesh` takes
the reason in place of `gamut_writer_mesh`. `gamut_writer_reasons` and
`gamut_writer_reason` say why values that are NaN are missing. `gamut_writer_add_to`
opens either format to add runs with the same calls. Check `gamut_writer_row_ids`
for completed runs, including any recovered from a stopped program.
A piece of a run that is refused ends that run. Where your
own code fails between `gamut_writer_run` and `gamut_writer_add`, call
`gamut_writer_drop`, since a study with a run begun cannot be finished. The header
comments each call and lists the words
of a declaration. The example uses the earlier calls of `gamut.h`:

Declarations come first, then the mesh, then runs. A batch of one or more
runs is staged and committed all or nothing:

```c
CHECK(gamut_create("cylinder.gamut", "example sweep", "shared", "fixed", &f, &err));
CHECK(gamut_declare_coordinates(f, "m", GAMUT_FLOAT64, 2, "", "", &err));
CHECK(gamut_declare_parameter(f, "gamma", "condition", "m2 s-1", GAMUT_FLOAT64, 0, 0, 0, "", &err));
CHECK(gamut_declare_result(f, "cp", "node", "1", GAMUT_FLOAT64, "", "", 0, 0, "", "", "", "", -1,
                         "", "", &err));
CHECK(gamut_geometry_begin(f, &err));
CHECK(gamut_geometry_points(f, GAMUT_FLOAT64, points, 2 * N_NODES, N_NODES, 2, &err));
CHECK(gamut_geometry_cells(f, types, N_CELLS, offsets, N_CELLS + 1, connectivity, 4 * N_CELLS,
                           &err));
CHECK(gamut_set_mesh(f, &err));
```

```c
static void add_run(gamut_file* f, double gamma) {
  static double cp[N_NODES];
  solve(gamma, cp);
  CHECK(gamut_batch_begin(f, 1, &err));
  CHECK(gamut_batch_values(f, "gamma", GAMUT_FLOAT64, &gamma, 0, 1, &err));
  CHECK(gamut_batch_values(f, "cp", GAMUT_FLOAT64, cp, 0, N_NODES, &err));
  CHECK(gamut_batch_commit(f, NULL, &err));
}
```

`gamut_open_append` opens an existing file, and runs are added to it the
same way. Runs staged but not committed are dropped by the next
`gamut_batch_begin` and by `gamut_close`. A mesh label staged twice for one
geometry keeps the last values.

`gamut_declare_result` takes every attribute a result can have; an empty
string leaves a text attribute out, `has_q = 0` the quantile and
`round_bits = -1` the rounding. The header comments each argument.

### Reading

For either format, `gamut_study_open` in `study.h` opens a file,
`gamut_study_shape` gives the shape of what a read returns, and
`gamut_study_values`, `gamut_study_texts` and `gamut_study_mesh` fill your
arrays. With `gamut.h`, for `gamut/1`:

```c
CHECK(gamut_open("cylinder.gamut", &f, &err));
int64_t node = 12;
const gamut_sel one_node = {GAMUT_SEL_INDEX, 0, 0, &node, 1};
double cp[9];                                          /* runs x nodes */
CHECK(gamut_read(f, "cp", NULL, &one_node, GAMUT_FLOAT64, cp, sizeof cp, &err));
CHECK(gamut_close(f, &err));
```

A selection is everything (`GAMUT_SEL_ALL`, or `NULL`), a range
(`GAMUT_SEL_RANGE`, from `start` up to `stop`), or a strictly increasing list
of positions (`GAMUT_SEL_INDEX`). `gamut_shape` gives the shape a read will
have; `gamut_read` converts to the type asked for and fills the buffer from
the start. Ask for the type `gamut_describe` gives: a value that another type
does not hold is changed without an error, as when an integer type drops a
fraction or makes a number of NaN. This read prints the same values Python
reads for that node in every run:

```text
cp at the top of the cylinder, run by run: -3.00 -2.69 -2.39 -2.10 -1.83 -1.57 -1.32 -1.08 -0.86
```

### Notes

- `gamut_close` finishes a file. If it refuses (a shared mesh never set),
  the handle stays open to fix and close again; `gamut_abandon` gives up,
  and can delete a file the handle created. When another program replaced a
  file open to append to, only `gamut_abandon` is left, and the error names
  the copy that has the added runs.
- `gamut_validate`, `gamut_append`, `gamut_extract` and `gamut_write_copy` work on
  paths. [Appending `gamut/2` studies](../guide/09-combining-files.md#join-runs-from-parallel-jobs)
  preserves row IDs. `gamut_append_marked` states the marking the result
  carries in either format. For `gamut/2`, `gamut_append_files_with`
  also accepts `marking_from` through the exchange options. Its C++
  counterpart is `gamut::exchange::append_files_with`.
  The C functions `gamut_append_files_with`, `gamut_exchange_create_revision_with`
  and `gamut_exchange_add_results` can return a report. Pass `NULL` for
  `remarks` to omit it, or collect a `gamut_strings*` and release it
  with `gamut_strings_free`.
  In C++ pass a pointer to `gamut::exchange::Remarks` after the options,
  then read `lines()`. Set [`strict`](../guide/09-combining-files.md#check-the-join)
  to refuse unresolved comparisons before writing.
  Appending `gamut/1` needs the same `evaluated_from` in both
  files, a missing one counting as empty
  ([`gamut append`](command-line.md#building-a-file)).
- `gamut_set_marking_notice` gives the notice on opening a marked file to
  a function of yours, called after the call's work, outside its lock; it
  must not throw or unwind. NULL restores the default, stderr. The library
  keeps the function and its context until another call replaces them. A
  call underway on another thread may still use the replaced pair, so keep
  both valid until every call underway at the replacement has returned.
- Only the `gamut_` functions leave the library. A build with
  `GAMUT_STATIC_HDF5` carries its own HDF5, so a program that also links
  HDF5 never meets a second copy.

Build it: `cc one_mesh.c -I<prefix>/include -L<prefix>/lib -lgamut3 -lm -o one_mesh`.
Run `./one_mesh` in a folder without a `cylinder.gamut` file. The system's
loader must be able to find the library in `<prefix>/lib`.
The full program is [`examples/c/one_mesh.c`](https://github.com/bijective-systems-org/gamut/blob/main/examples/c/one_mesh.c).

## gamut/2 exchange

[`gamut/exchange.h`](https://github.com/bijective-systems-org/gamut/blob/main/formats/gamut2/include/gamut/exchange.h)
for C and
[`gamut/exchange.hpp`](https://github.com/bijective-systems-org/gamut/blob/main/formats/gamut2/include/gamut/exchange.hpp),
namespace `gamut::exchange`, for C++17 have what only `gamut/2` needs. Rows are
IDs there, not positions. To write and read a study, use `study.h` or
`study.hpp`.

| Step | C | C++ |
|---|---|---|
| Choose a reader from the file's root | `gamut_exchange_identify` | `gamut::exchange::identify` |
| Open a study or prediction | `gamut_exchange_open` | `gamut::exchange::open` |
| Open a model contract | `gamut_exchange_open_contract` | `gamut::exchange::open_contract` |
| Build and publish a study | `gamut_exchange_new`, then `gamut_exchange_create` | `gamut::exchange::Study`, then `create` |
| Add rows as a new revision | `gamut_exchange_create_revision` | `study.create_revision` |
| Add results that arrived later | `gamut_exchange_add_results` | `study.add_results` |
| Add a mesh or quantity to a study being built, by the words of `study.h` | `gamut_writer_of` | `gamut::NewStudy(study.handle())` |
| Read such a study, or the inputs of a request, by position | `gamut_study_of` | `gamut::OpenStudy(study.handle())` |
| Add or read a frame | `gamut_exchange_add_frame`, `gamut_exchange_frame` | `study.add_frame`, `study.frame` |
| Say or read the frame of a support, the direction of a quantity, and what it was made with | `gamut_exchange_set_support_frame`, `_set_frame_component`, `_set_reference_values`, and `gamut_exchange_support_frame`, `_quantity_frame_component`, `_reference_value` | `study.set_support_frame`, `set_frame_component`, `set_reference_values`, and `support_frame`, `frame_component`, `reference_values` |
| Give the notes of the file that either of the two writes | `gamut_exchange_options_set_notes` | `Options::notes` |
| Check and load a whole study as it opens | `gamut_exchange_open_with` and the option `check` | `gamut::exchange::open(path, options)` |
| Write a file for Gamut 3.0 | `gamut_exchange_repack` with the option `for_reader` | `gamut::exchange::repack` with `Options::for_reader` |
| Restore a file that another program saved | `gamut_exchange_repack` | `gamut::exchange::repack` |
| Write a model contract | `gamut_exchange_create_contract` | `study.create_contract` |
| Ask a model for chosen rows | `gamut_exchange_prepare_request`, then `gamut_exchange_request_view` | `contract.prepare_request`, then `request.inputs()` |
| Publish the answers as a prediction | `gamut_exchange_publish_prediction` | `request.publish` |

The core checks the request and the answers. Your application computes
every answer, in the units the contract declares. C calls that return
`int` return 0 on success, or nonzero and fill a `gamut_error`. C++ throws
`gamut::Error`. Both give the rule when one applies. After a C call that
publishes a file, read the error's `message` even on success, since it can
carry a cleanup notice. Each header comments its calls.

- [`receiver.cpp`](https://github.com/bijective-systems-org/gamut/blob/main/formats/gamut2/examples/receiver.cpp)
  writes a study and a contract, computes a prediction and reads it back
  ([build and run](https://github.com/bijective-systems-org/gamut/blob/main/formats/gamut2/README.md#use-the-library-from-c-or-c)).
- [`identify.c`](https://github.com/bijective-systems-org/gamut/blob/main/formats/gamut2/examples/identify.c)
  chooses a reader
  ([run](https://github.com/bijective-systems-org/gamut/blob/main/formats/gamut2/README.md#which-reader-opens-this-file)).
- [`evaluate_model.c`](https://github.com/bijective-systems-org/gamut/blob/main/formats/gamut2/examples/evaluate_model.c)
  evaluates a contract for chosen rows
  ([run](https://github.com/bijective-systems-org/gamut/blob/main/formats/gamut2/README.md#two-coupled-supports)).

The guide describes
[model contracts and predictions](../guide/exchange.md#ask-a-model-for-a-prediction).
[`exchange_migrate`](command-line.md#gamut2-files) checks and
converts `gamut/1` files.

Next: [Rust](rust.md).
