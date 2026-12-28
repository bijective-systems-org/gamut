# C++ and C

The library every language uses is a C++ core behind a C interface,
[`gamut/gamut.h`](https://github.com/bijective-systems-org/gamut/blob/main/include/gamut/gamut.h). C++ programs use
[`gamut/gamut.hpp`](https://github.com/bijective-systems-org/gamut/blob/main/include/gamut/gamut.hpp), a header over that
interface with the names of the Python package, exceptions for errors and
standard containers for data; C programs, and other languages that call C,
use `gamut.h` directly. Both are installed with the library
([installing](../install.md)). Use `find_package(gamut 3.0 REQUIRED)`
and link to `gamut::gamut`.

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

| Python | C++ |
|---|---|
| `gamut.create(path, writer=w, mesh="shared", per="fixed", ...)` | `gamut::create(path, w, "shared", "fixed")`, then `declare_...` calls |
| `study.add_run(values, fields=...)` | `study.add_run({{"gamma", 0.5}}, {{"cp", cp}})` |
| `gamut.open(path, mode="a")` | `gamut::open(path, "a")` |
| `study.get_field("p", rows=r, nodes=n)` | `study.get_field("p", r, n)` |
| `study.get_parameter("alpha")`, `study.get_constant("area")` | `study.get_parameter<double>("alpha")`, `study.get_constant<double>("area")`: the type the value is stored as, `int64_t` for one declared int64 |
| `study.get_array("wall", rows=r)` | `study.get_array<double>("wall", r)`: a `gamut::Array`, runs × length |
| `study.outside("alpha", rows=r)` | `study.outside("alpha", r)` |
| `study.related("cl")` | `study.related("cl")`: a `gamut::Related`, its std as `std_dev` |
| `study.select("mach > 0.7")`, `study.get_label(...)`, `study.describe(...)` | the same names |
| `gamut.append`, `extract`, `write_copy`, `validate` | `gamut::append`, `extract`, [`write_copy`](../guide/09-combining-files.md#write-copy), `validate` |
| `gamut.set_marking_notice(show)` | `gamut::set_marking_notice(function)`, empty for stderr |

Model files, notes and private records are written and read through
`gamut.h`; `study.handle()` gives the open file to pass to it.

`gamut.hpp` stores fields and scalars as float64. To store one as float32,
declare it with `gamut_declare_result(study.handle(), ...)` and
`GAMUT_FLOAT32`, in place of `declare_field` or `declare_scalar`. `add_run`
then takes doubles as before and stores float32, four bytes a value.
`get_field` returns doubles either way.

### Conventions

`create` takes the path, the writer, the mesh (`""` for a table of runs,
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

Declarations come first, then the mesh, then runs. A batch of one or more
runs is staged and committed all or nothing:

```c
CHECK(gamut_create("cylinder.gamut", "example sweep", "shared", "fixed", &f, &err));
CHECK(gamut_declare_coordinates(f, "m", GAMUT_FLOAT64, 2, "", "", &err));
CHECK(gamut_declare_parameter(f, "gamma", "design", "m2 s-1", GAMUT_FLOAT64, 0, 0, 0, "", &err));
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
  paths, as in every language; `gamut_append_marked` states the marking
  the result carries. Appending needs the same `evaluated_from` in both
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

The library installs two more headers for `gamut/2`
studies, model contracts and predictions:
[`gamut/exchange.h`](https://github.com/bijective-systems-org/gamut/blob/main/formats/gamut2/include/gamut/exchange.h)
for C and
[`gamut/exchange.hpp`](https://github.com/bijective-systems-org/gamut/blob/main/formats/gamut2/include/gamut/exchange.hpp),
namespace `gamut::exchange`, for C++17. They use the same library and
`gamut::gamut`. `gamut.h` and `gamut.hpp` keep `gamut/1`.

| Step | C | C++ |
|---|---|---|
| Choose a reader from the file's root | `gamut_exchange_identify` | `gamut::exchange::identify` |
| Open a study or prediction | `gamut_exchange_open` | `gamut::exchange::open` |
| Open a model contract | `gamut_exchange_open_contract` | `gamut::exchange::open_contract` |
| Build and publish a study | `gamut_exchange_new`, then `gamut_exchange_create` | `gamut::exchange::Study`, then `create` |
| Add rows as a new revision | `gamut_exchange_create_revision` | `study.create_revision` |
| Add results that arrived later | `gamut_exchange_add_results` | `study.add_results` |
| Build a study [larger than memory](../guide/large-studies.md) | `gamut_exchange_new_at`, then `gamut_exchange_begin_typed_quantity` | `gamut::exchange::Study::at`, then `add_quantity_in_parts` |
| Check and load a whole study as it opens | `gamut_exchange_open_with` and the option `check` | `gamut::exchange::open(path, options)` |
| Read the mesh of one run | `gamut_exchange_row_instances`, then `gamut_exchange_instance` | `study.row_geometry` |
| Declare a support whose positions are fields | `gamut_exchange_add_position_field_support` | `study.add_position_field_support` |
| Read the predicted shape of one run | `gamut_exchange_row_positions` | `study.row_geometry` |
| Write a file for Gamut 3.0 | the option `for_reader` of the calls ending in `_with` | `Options::for_reader` |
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
[model contracts and predictions](../guide/exchange.md#exchange-a-model-or-a-prediction).
[`exchange_migrate`](command-line.md#gamut2-files) checks and
converts `gamut/1` files.

Next: [Rust](rust.md).
