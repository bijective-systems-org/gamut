# Changelog

## 3.1.0 (unreleased)

One set of calls now writes and reads studies of both formats. `gamut/2` files
are compressed, carry checksums and can hold a study
larger than the computer's memory. Results that arrive later can be added to a
study. New study calls such as `gamut.create(path, inputs=..., results=...)`
write `gamut/2` by default. Use `format="gamut/1"` for an older reader.
The earlier calls still write their original format. Opening an existing
file leaves its format unchanged.

Calls released in 3.0 remain available through 3.x. Some programs need changes.
For example, a batch that omits the study's source can now stop a revision.
See [What changed for existing programs](#what-changed-for-existing-programs).

### One set of calls for both formats

- `gamut get` exports values from `gamut/2` studies and predictions to
  CSV or NumPy. Select runs by their stored IDs with `--row-ids` or by
  position with `--rows`. Use `--reasons` to see why values are missing.
- `gamut append` joins `gamut/2` studies in one revision. Each job must
  use distinct row IDs. A repeated ID stops the whole join. Use
  `--fill-missing-results` to combine runs with different floating-point
  result columns. Their missing entries have reason `unspecified`.
  Without that choice all files must declare the same quantities.
- Use `gamut append --strict` to stop a `gamut/2` join when a comparison
  needs your judgment. The JSON report now lists the remarks. Programs
  can collect the same remarks for append, revisions and late results.
- When markings differ, give the output marking or select a marked
  input. This applies to append, revisions, late results and prediction
  requests in `gamut/2`. On the command line use `--marking` or
  `--marking-from`.
- `gamut.open(path, "a")` also adds runs to a `gamut/2` study. It picks up
  completed runs after an interruption. Check `study.row_ids` before
  continuing. Closing the study writes one revision for the new runs.
- For late results, an entry in `added_version_ids` identifies a contributing
  version. Verify its rows before confirming they belong to the study.
  Gamut refuses rows outside an ancestor's recorded row count.
- `gamut.open` opens a study of either format, and `print(study)` says what it
  holds, with the labels of its axes, its source and its notes.
- `study.values(name)` reads any quantity, label or axis, for all rows or some, and
  all nodes or cells or some. `study.reasons(name)` says why values are missing.
- `study.mesh(row=...)` gives the mesh of a run with the values on it, as a
  `gamut.Mesh` with PyVista's names. `to_pyvista()` makes a PyVista mesh of it.
- `study.describe(name)` gives entries that also read as fields, such as
  `study.describe("cl").units`.
- `gamut.create` takes `inputs`, `results` and `meshes` for both formats.
  Each input says its role, `"design"`, `"condition"` or
  `"time"`. `add_run` takes the values by name and
  the mesh as a `gamut.Mesh` or a PyVista mesh.
- A result that a run does not have is NaN in both formats. `gamut/2` keeps the
  reason, given in place of the value, as `"failed"`, or beside an array that misses
  some values, as `reasons={"cp": "failed"}`. A NaN without a reason is stored as
  `"unspecified"`, and one line says how many there are and how to give the reason.
- `gamut/2` has one more reason, `"not applicable"`: the run has nothing that
  could have a value, such as the force in a bolt of a design without bolts.
  [Missing values](https://bijective-systems-org.github.io/gamut/guide/12-missing-values.html)
  explains the five reasons.
- A `gamut/2` study keeps a run whose mesh failed: `add_run(..., mesh="failed")`,
  where each run has a mesh of its own. `study.reasons("wing")` says why a run has none.
  By column, a row that has nothing of a field gives the reason in place of its values.
- `"group": "member"` in `meshes` stores one shape, or one mesh, for all runs of a member of
  that label, in both formats. In 3.0 this took `per="group:member"` in `gamut/1`.
- `study.create_revision` and `study.add_results` are there on a `gamut/2` study from
  `gamut.open`, and take such studies. `gamut.create` takes the `file_id`, `revision`
  and origin of a `gamut/2` study.
- `source` names your program or where the numbers come from, in both formats.
  `writer`, which the earlier form of `create` needs, is optional.
- `gamut.open(path, "a")` adds runs to a `gamut/1` study with the same `add_run`, mesh and
  fields included.
- A `gamut/1` file has each run on the disk when `add_run` returns, so a program that is
  killed, or a disk that is full, leaves the runs it had. [Two formats](https://bijective-systems-org.github.io/gamut/concepts/formats.html)
  names the one short moment in which a kill still costs the file.
- `create_revision` and `add_results` take `title`, `license`, `references` and `source`
  for the new file. They are needed where the two files say different things, and `source` also where
  the file that is added has none.
- Both also take `notes`, which adds a note to those of the study or brings one up to date.
  While runs are added to a `gamut/1` file, `study.notes["setup"] = "..."` does so.
- Joining files says what nobody checked or wrote down: late results whose rows no input confirms,
  results that neither file describes, runs that share a name, and notes that now cover both.
- Where the study and late results both lack a value, `add_results` keeps the reason that says more,
  whichever file has it, and names what it does not take. It refuses `"not applicable"` against a value, and a standard deviation that
  comes without the value of the study that it describes.
- `study.names("inputs")` has the labels that are inputs too, such as a turbulence model.
- Runs that bring shapes of their own give them the row IDs as shape IDs, unless
  `shape_id` says otherwise, so that two such files can be joined.
- A call that is refused leaves the study as it was, and a run that `add_run` accepts can
  be saved: what the file would refuse is refused with the run that brings it.
- The units of a mesh that came from a study are compared with those declared.
- `create(n_rows=...)` writes a `gamut/2` study a column at a time, with `add_mesh`,
  `add_quantity` and `add_label`. Each takes one array or parts of it.
- MATLAB, Julia, C++, C and Rust have the same calls, in `gamut/study.h`,
  `gamut/study.hpp` and `gamut::study` for the last three.
- [Two formats](https://bijective-systems-org.github.io/gamut/concepts/formats.html)
  says when to choose which.

**When you move code from `gamut.exchange` to these calls, check every use of
`rows` first.** There, `rows` are the producer's row IDs. In `values`, `reasons` and
`mesh`, `rows` and `row` are positions counted from 0, and the IDs go in `row_ids`
and `row_id`. An ID given as a position can return another run without an error. On a study
of `exchange.open_study` they take the IDs alone and refuse a position.
[Earlier calls](https://bijective-systems-org.github.io/gamut/reference/earlier-calls.html)
has a table of each call and what it is now. The calls of `gamut.exchange` that
3.0 had still take IDs.

### What changed for existing programs

- `create_revision` refuses a batch without a `source` where the study has one, since its runs would stand
  under a source that nobody stated for them. Give the source of the new file with the call, as
  `create_revision(batch, 2, path, source="solver A")`, which can be the study's own. From C that is
  `gamut_exchange_create_revision_with`. In 3.0 the study's source covered them without a word. A program for
  both versions has to look at `gamut.__version__`, since 3.0 refuses a batch with a source and does not know `source=`.
- `gamut append` says once the runs are in the file which `source`, title, license, references and notes of the
  other file or document it does not take, and whose source the runs now stand under.
- A label with listed `categories` says when a run brings another one, which is stored as before.
- When joining runs on a fixed mesh, `create_revision` keeps all the category
  names of a mesh label, even names that no node or cell uses.
- A `gamut/1` file whose program was stopped opens with the runs it has and says so. 3.0 refused it.
- Gamut 3.1.0 includes `bijective-gamut` 4.0.0 and `bijective-gamut-sys` 3.1.0.
  The Rust API now has three new cases, `Reason::NotApplicable`,
  `Collection::Frames` and `SupportKind::PositionFields`. A `match` on any
  of these enums needs a fallback arm, even when it names every current case.
  See [Upgrading from Gamut 3.0](https://bijective-systems-org.github.io/gamut/reference/rust.html#upgrading-from-gamut-30).
- Adding runs to a `gamut/1` file with `gamut.open(path, "a")` says once when a result is left out, infinity or
  a negative standard deviation is stored, or float64 values are rounded to the float32 of the file. A
  whole number that float32 cannot hold is refused.
- `compression` takes a gzip level from 0 to 9, where 3.0 took any true value as level 1. A
  value that is neither a level nor true or false is taken as before, with a warning.
- A run is refused when the disk has no room for it. The file keeps the runs before.
- Each run of a new `gamut/1` file is written to the disk when it is added. A small run takes about three to
  five times as long as in 3.0, some tenths of a millisecond for a few numbers. A run of large fields takes
  as long as before.
- `gamut.open` opens a `gamut/2` study, where 3.0 refused it. A program that relied
  on the refusal should look at `study.format`.
- `gamut.exchange.ExchangeError` is a kind of `GamutError`. An `except GamutError`
  before `except ExchangeError` now takes both, so put `ExchangeError` first.
- `gamut info` lists the inputs of a `gamut/1` model in the order in which the model reads them, where
  3.0 listed them by name. A tool that takes them as one array needs that order.
- `gamut info` prints the lines that `print(study)` does. A program that reads
  its text should use `gamut info --json`, which for `gamut/2` now has the `notes`.
- `gamut.create` refuses a word that a declaration does not know, such as `unit` for
  `units`. In the earlier form, where it had no effect, it still has none, and a warning
  says so.
- `gamut.validate` takes files of both formats. For `gamut/2` it stops at the first
  error.
- Printing an open `gamut/1` study gives several lines. `repr(study)` stays one line.

### Gamut 3.0 does not open the new files

The specification in Gamut 3.0.0 to 3.0.2 promised that for two years
the original 3.0.0 reader would open every new `gamut/2` file Gamut
wrote with the same meaning. A change that a reader would refuse or
interpret differently also required a new `format` value. **Gamut 3.1
withdraws both commitments.** It keeps the name `gamut/2` while adding
compression and lifting the 3.0 limit of 2 GiB of values.

**Keep a copy before editing a 3.0 `gamut/2` study.** A successful
`gamut append` replaces the destination with a 3.1 revision. In Python,
adding runs or setting notes with `gamut.open(path, "a")` does the same
on successful close. Neither saves a backup. Opening and closing a
completed study without edits leaves it unchanged.

- Gamut 3.0 refuses a file marked `NEEDS_GAMUT_3.1_OR_LATER`. It usually
  names the marker. If an earlier check fails, it reports that problem
  instead. For example, 3.0 accepts at most 1,024 keyed notes.
- To send a file to someone with Gamut 3.0, run
  `gamut repack FILE -o NEW --for-reader 3.0`, or `exchange.repack` with
  `for_reader="3.0"`. The new file has the limits of version 3.0.
- Gamut 3.1 reads every `gamut/2` file that 3.0 wrote.

Every Gamut 3.x release reads all versions of `gamut/2` published up to
that release, from 3.0 on. Later major releases go on reading each version for at
least two years after the last release that writes it. The format grows by
numbered versions, and a file names the version it needs. The name `gamut/2`
stays ([versions](https://github.com/bijective-systems-org/gamut/blob/main/formats/gamut2/SPEC.md#12-versions)).

### Larger studies

- Values are stored in chunks with gzip and a checksum for each. A chunk whose
  bytes were damaged is refused (V3). `compression` sets the gzip level.
- `gamut.open(path)` and `exchange.open_study(path)` leave the values in a file
  of version 3.1. Each is checked before it is returned, `gamut.validate` checks
  them all, and the file stays open until the study is closed. `check="all"` checks and loads the
  whole file first and closes it, as is still done for every file of version
  3.0. A program that changes the file while the study is open, or keeps
  hundreds of studies open, needs it.
- A study written by column goes straight into its file, with values and meshes
  a part at a time.
- Revisions and predictions do not load the whole study either.
- A guide shows [studies larger than memory](https://bijective-systems-org.github.io/gamut/guide/large-studies.html) and
  what they cost.

### Studies that grow

- `Study.add_results` writes a new revision with results that arrived later: a
  new quantity, or values that were missing. It joins rows, sites and cells by
  ID and never replaces a value. A row that the study has in part is completed
  only by the whole row, so that two runs are never mixed in one field.
- A revision can bring new categories, such as a new geometry. Categories are matched by
  name, whatever their order in the file of new runs, and so are those of a question to a
  model. New runs of which none has a value of a result join a study of either float type.
- A question to a model says when it leaves out one of the model's constants, or gives an
  input's standard deviation, which the model does not take. `strict=True` refuses it.
- Every version of a study gets an id of its own, `version_id`, and a revision
  names the ids it grew from. Two people who both extend revision 6 can be told
  apart. A copy keeps the id. A program that changes a file in place, such as
  h5py, must give it a new one.
- A study saved without a `file_id` gets a random one and revision 1, so it can
  be revised and used as a query. A study that 3.0 saved without one can be
  revised too.
- A file says when it was made (`created`) and by which Gamut (`written_with`). A model
  can name the studies it was trained on (`trained_on_version_ids`).
  A revision names the files whose runs or results went into it
  (`added_version_ids`), and a study can name the files it was made from, such as
  the family of shapes of a sweep (`derived_from_version_ids`).
- A revision can widen the bounds of an input, which is reported on standard
  error. Two ranges with a gap between them are refused.

### What the numbers mean

- A `gamut/2` study can have frames, named sets of right-handed axes. A force, a coefficient or a
  mesh names the frame that it is given in: `create(frames={"body": "x aft, z up"}, ...)` and
  `"vector": ["x", "y", "z"], "frame": "body"` on a result. A force per run and a constant can be a vector.
- A frame can turn and move in another one from run to run, by the directions of its axes and its origin.
  `add_run` refuses axes that are not of length 1, at right angles or right-handed.
- A coefficient names what it was made with, such as its reference area, in `"reference_values"`.
- A mesh with two coordinates can say that they are x and z, or r and x. `to_pyvista` puts them there.
- Two files that are joined have the same frames with the same descriptions, and what one of them leaves out is a
  difference. A late value comes with the axes and reference values of its run.
- `print(study)`, `study.names("frames")`, `study.describe(name)` and `gamut info` show all of it. Gamut
  returns numbers in the frame in which they were given. A new
  [page](https://bijective-systems-org.github.io/gamut/guide/13-frames.html) shows them.
- `study.describe` of a vector has `directions`, one for each column.
- A quantity, mesh, axis or label can have a `description`, such as "positive
  nose up".
- Everything is listed in the order in which its producer added it.
- A file says which quantities are results. Before, a quantity without an input
  role could also be an input that nobody had declared.
- A field can be declared as an input, such as a heat flux given to a solver, and
  a category as one that was set or found, such as a turbulence model or a flow regime. An input can have a standard
  deviation or quantiles.
- `Study.set_relation` asks for a method where one quantity gets a second
  standard deviation, so that a reader can tell the two apart.

### Asking a model

- A request is refused when the query states another value of a constant than
  the model, such as another reference area. Gamut 3.0 used the model's without a
  word. `use_model_constants=True` asks for the model's.
- Inputs outside the model's bounds are reported on standard error when the
  request is made, and by `Request.remarks`. `strict=True` refuses them. The same
  holds for a long name or a description that differs or that only the query gives. What
  only the model describes is told and never refused.
- A prediction records the version ids of its model and query. It can say in
  words what computed it (`Request.set_text`, `Request.set_notes`).

### Predicted shapes

- A model can compute a geometry, or take one as input. The points of such a
  mesh are a vector, one field for each coordinate, so they can have a standard
  deviation or quantiles as any other result (`add_mesh(..., positions=...)`).
  `study.mesh(row=...)` returns the shape of a row. The
  [guide](https://bijective-systems-org.github.io/gamut/guide/exchange.html#ask-a-model-for-a-prediction)
  has an example.

### Names

- Categories can be any text, such as `k-omega SST`, and more than 256.
- A quantity, mesh, axis or label can have a `long_name` such as `L/D`. xarray
  labels a plot with it.
- The method of an uncertainty can have 1024 bytes.

### Models

- In Python and Julia the numbers of an operation can also be texts, lists of
  texts, booleans, single numbers, `None` or `nothing`, and dictionaries of
  these. C++, Rust and MATLAB take lists of texts too.

### Files from other programs

- `gamut repack` and `exchange.repack` check a file that netCDF, xarray, h5py or
  h5repack saved and write it again as Gamut stores it. They refuse a file in
  which a value may never have been written. The new file has a version id of its
  own and names the one that the other program changed.
- `exchange_migrate` converts labels with any category names.

### Changed behavior

- Opening a `gamut/2` file that has a marking gives the same notice as a
  `gamut/1` file, on standard error, as a warning in MATLAB and as a message in
  Julia. `set_marking_notice` turns it off.
- For a `gamut/2` study or prediction of version 3.1, `gamut info` checks
  the declarations and reads the data needed for the summary.
  `gamut validate` checks every value.
- `gamut info` and the study summary list the categories of a `gamut/2` group
  that have no rows. For the full list, use `without_rows` in the group's
  description or in the JSON output of `gamut info`. Reading the group
  description checks its codes and refuses an unknown code with X7.
- h5py's `detach_scale` does not work on the new files, which leave out
  `REFERENCE_LIST`.
- Programs built against Gamut 3.0 run with the 3.1 library. A category and the
  method of an uncertainty can now be longer than `GAMUT_EXCHANGE_NAME_SIZE`. A
  call with a shorter buffer fails and writes nothing.

## 3.0.2 (2026-12-26)

This release corrects errors in 3.0.1, most of them in uncommon use. Neither
file format changes. Some corrections refuse what 3.0.1 accepted, so a script
that ran before may now stop with an error that says what to give instead.

### What to check in existing files

3.0.2 does not repair a file. Look again at what you wrote or read with 3.0.1
if you did one of the following.

- You gave Python a masked value as a constant, such as the mean of an array
  whose values are all masked. 3.0.1 stored 0.0, or the number under the mask.
- You gave `add_runs!` in Julia or `addRuns` in MATLAB a field, or an array
  parameter, as runs × nx × ny. Unless ny varied fastest along your nodes, they
  got each other's values.
- You gave Python or `gamut build` booleans for a label whose names are
  `True` and `False`. They were added as other names, `true` and `false`.
- You gave Python a member of a `str` Enum as a label. 3.0.1 stored
  `Status.CONVERGED` and 3.0.2 stores its value, `converged`. If you append to
  such a file, one state gets two names.
- You imported the pieces of a `.pvtu` with `gamut-vtk`. Each piece became a
  run of its own.
- You read a file that xarray or netCDF4 had saved again. Packed numbers,
  missing values and label names stored as characters were read wrongly.

### Wrong results, corrected

- Python refuses masked and complex values as constants, bounds, `q` and
  lengths.
- Julia and MATLAB refuse a batch of fields or arrays in which each run is a
  grid, such as runs × nx × ny. Give each run's values as one row. The message
  shows how, for either order of the grid.
- Python uses the names `True` and `False` that a label has for booleans, and
  `select` matches them.
- Python stores a member of a `str` Enum as its value. `Status.CONVERGED`
  was stored as that text.
- `add_run` refuses two values of one name, such as two columns of a row.
  The last was taken.
- Conditions on an int64 parameter are exact for numbers with a point or an
  exponent, also above 2^53.
- A read of numbers packed as integers (`scale_factor`, `add_offset`), or of
  the fill value that netCDF declares, is refused (E4, E20), and so is a file
  whose label names are stored as characters (E5).
- `gamut build`, `gamut append` and `gamut-vtk import` refuse a number that
  float64 cannot hold, such as `1e400`. It was stored as infinity. `inf` is
  still accepted.
- `gamut-vtk import` takes a `.pvtu` in place of its pieces, and refuses one
  with a missing piece. It was read as a run without nodes.
- `gamut info` shows ranges to 15 digits, and int64 ranges exactly.
- Python and Julia refuse a constant's units that are not text. The number 1 is
  still taken as `"1"`.
- Python refuses booleans among the numbers of one list in a model, and an
  integer that float64 cannot hold in a list with floats.
- Julia no longer splits one name given as text into letters, and `nothing` is
  not stored as text.

### Files and crashes, corrected

- An append no longer overwrites a file that another program replaced or
  changed after you opened it to append. Before, closing the append, or only
  forgetting it, put the earlier file with the added runs over the newer one
  without a message. Now the newer file stays, closing is refused, and the
  earlier file with the added runs is kept beside it as
  `<file>.appended-<8 hex digits>`. A file that was deleted meanwhile does not
  come back at its path. Opening the file with h5py to write (`r+`) changes it
  too, even if you edit nothing.
- Python, Julia and MATLAB warn when an append that you did not close, or whose
  block ended on another error, could not be finished. Before, only the missing
  runs told.
- Giving up on a new file no longer deletes a file that another program put
  at its path meanwhile.
- Julia: closing a study while other tasks read it waits for them. It could
  crash the process. `deepcopy` of an open study is refused, for its copy could
  read another file.
- Python: Ctrl-C while a file opens to append leaves no lock and no copy, and
  an interrupted `add_run` or `add_runs` says when its runs were added already.
- `gamut get -o` writes a CSV or NumPy file under a hidden name until it is
  complete, so a pattern such as `*.csv` does not match it. SIGTERM, as at a
  job's time limit, removes an unfinished output.
- Ctrl-C ends `gamut get -o NAME.gamut` at once and removes the unfinished file,
  except on Windows, where the command first goes on to its end, as before.
- `gamut get` takes names on both sides of an option.
- `gamut-vtk export` leaves an older file of the same name as it was when it
  cannot write the new one. A failed import removes only the file it created.
- Permissions that you change during an append are kept, except on Windows.
- A file that has label codes outside their table takes no runs with new names. A
  new name would have become the name of such a code.
- A mesh of 2^30 nodes or more can be written.

### Error messages and checks

- `validate` reports a dimension scale that is a scalar, or whose first axis has
  another length than its dimension (E19), and appending refuses such a file. A
  netCDF coordinate of characters on a mesh's nodes or cells is read
  correctly. Its fields read as empty before.
- `validate` reports a `created` time that does not exist (W8). W2 no longer
  says that training tools skip runs that did not converge, for some refuse
  the file.
- `gamut-vtk import` lists every illegal name and unit at once, and names the
  file whose precision differs. `gamut-vtk export` keeps `vtkGhostType` in the
  type VTK needs.
- Python refuses an object that is not a path, and `trained_on` ids that are
  empty or hold a space.
- MATLAB refuses options and mesh labels that it ignored, and a number of
  threads that is not whole.
- `gamut append` says how many of several files had no runs.
- A `gamut/2` contract whose data holds a link or external storage is refused
  under the rules for these, X2 and X5.

### Documentation

- The guide shows how to add a field to a geometry family. The command-line page
  says what `exchange_migrate` cannot move.
- The guide says how much space thousands of columns take, and what memory
  `evaluate` needs.
- `gamut_read`'s number conversions are documented, and the Rust page's
  recipe for float32 names the second crate that it needs.

## 3.0.1 (2026-12-25)

This release corrects errors in 3.0.0. Neither file format changes. Most
corrections concern a value that 3.0.0 stored, read or reported wrongly
without an error. Some refuse what 3.0.0 accepted, so a script that ran
before may now stop with an error that says what to give instead. It also
refuses many damaged or crafted files that made a program crash or hang.

Compile C++ programs again with the new header. Codes such as E4 and W3 are
rules of the [specification](https://bijective-systems-org.github.io/gamut/reference/specification.html).

### What to check in existing files

3.0.1 does not repair a file. Look again at the files that you wrote with
3.0.0 if you did one of the following. These are the likeliest cases, and the
next two sections name the others.

- You appended a JSON document whose units were not the file's.
- You gave NumPy masked arrays, labels as bytes, or a DataFrame with two
  columns of one name.
- You gave MATLAB a struct array or complex values.
- You added runs to one open study from several threads.
- You appended to a file while the same program, or the process it was forked
  from, was still writing that file.
- You gave a value beyond the range of float32 to a result declared float32.
  It was stored as infinity.
- You gave a changing mesh a mesh label that you had not declared. It was left
  out.
- You imported VTK files with `--parameters` and a table in another folder.

`gamut validate` does not find these errors. It only warns that a value is
not finite (W3). It may now report an error in a file that it passed before,
most often in a file that another tool wrote.

### Results that could be wrong or lost

#### General

- A finite value beyond the range of float32 is refused for a result declared
  float32 (E4). It was stored as infinity.
- In Python and Julia, threads that add runs to one open study take turns, and
  `close` waits for the run that another thread is adding. A row could hold one
  run's inputs and another's results, and a Julia program could crash.
- A C or C++ program must still take turns itself: one thread at a time, from
  the first call of a batch to its commit.
- `open` and `append` refuse a file that the same program is still writing
  (E1). The file read as one without runs, and appending to it lost the runs
  that were being written.
- A forked process can no longer add to, finish or damage a file that its
  parent is writing. When the file is finished, a worker forked during the
  writing reads all of it. It saw the file as it was at the fork, and runs
  could be lost when it appended.
- A mesh label that was not declared is refused on a changing mesh too (E2).
  It was left out.
- An append that runs out of memory partway is given up, and the study stays as
  it was. Closing the file afterwards could replace the study by a damaged one.
- In Python, MATLAB and Julia, `cells` and `mesh_labels` (`meshLabels`) given
  without `points` are refused. They could be left out without an error.
- In Python, MATLAB and Julia, geometries given for the members of a group are
  refused when they are not one per run. They could go to the wrong member.
- `get_mesh_label` refuses a name that is not a mesh label, and `get_scalar`
  refuses an integer that a float64 cannot hold. In Python and Julia,
  `get_label_codes` refuses a name that is not a label. All three returned
  changed numbers.
- `get_constant` (`getConstant`) refuses a name that is not a constant. For a
  parameter or a result, MATLAB and Julia returned the values of every run, and
  C++ and Rust the first run's.
- In Python, MATLAB and Julia, `related` warns when a result has two results
  of one kind, such as two standard deviations, and names both. It returns the
  last of them, as before, and so do C++ and Rust, without a warning.
- In Python and Julia, a key of a model's numbers that holds "/" is refused, as
  one array could replace another. Nest a dictionary instead.
- An int8 array in a model's numbers holds booleans in the file. One with a
  value other than 0 and 1 is refused (E18), when C code gives it and when a
  file is read. Such a value came back as true.
- Notes written by another tool are read as they are. True was read as 0, and
  small integers as true.

#### Python

- Masked arrays with a masked value are refused. The fill value under the mask
  was stored as data. A single `numpy.ma.masked` result is still stored as NaN.
- Labels given as bytes, as h5py reads them, are taken as UTF-8 text. They were
  stored as `b'x'`. In such a file, runs appended with the label `x` make a
  second category.
- `pandas.NA` as a label is refused, as None and NaN are. It was stored as the
  name `<NA>`.
- Two DataFrame columns of one name are refused. Only the last was stored.
- A label given to `add_run` as a list, a Series or a DataArray of one name is
  refused. Its printed text was stored, such as `['a']`. Give the name itself.
- Where a label's names are numbers, an integer that is another name's code is
  refused. Give such names as text.
- Cell types, offsets, connectivity and mesh labels must be whole numbers in
  range. Fractions were cut off. A mesh label of several columns is refused.
- `trained_on`, a model's `inputs` and a label's `categories` take one name
  given as text. They took its letters one by one, so a model file did not name
  the study it was fitted on.
- `create_model` stores the `round_bits` of a result. It ignored them.

#### MATLAB

- `addRun`, `addRuns` and `evaluate` refuse a struct array. Only its first
  struct was used. For one struct per run, give `addRuns(struct2table(r))`.
- `struct()` makes a struct array of a list in single braces, so declarations
  written that way are refused too. Write the list in double braces.
- Complex values are refused. Their imaginary part was dropped.
- `addRuns` refuses an empty column. It added no runs when that column came
  first.
- `evaluate` checks every value given for an int64 array, and refuses text
  where a number belongs. It used the text's character codes.
- `addModel` warns (`gamut:rowVector`) of a row vector, which comes back as a
  column. A loaded model can then answer wrong numbers or fail. Keep such
  numbers as columns.
- A mesh label declared as text, `struct('zone', 'node')`, is on the nodes. The
  text was ignored and the label was put on the cells.
- `getPoints` refuses several rows. It returned the points of the first.
- Undefined categorical values and missing strings are refused as labels.
- A study loaded from a MAT-file is not open, and its calls say so. They could
  read or close another file that was opened since.
- `study.table()` no longer mixes up columns when a parameter is called
  `Variables`.

#### Julia

- A number or a name alone is taken as one run, or as one row of inputs. A name
  was split into its letters.
- `evaluate` refuses characters where numbers belong, and a missing label. It
  used the characters' codes, and took `missing` as a name.

#### C, C++ and Rust

- C and Rust: `evaluate` refuses an input that is given twice.
- C++ and Rust: `add_runs`, and `evaluate` in Rust, refuse an array whose shape
  does not hold its values.

#### Command line

- `gamut append` refuses a document whose units, roles, constants, mesh or
  other declarations are not the file's. It stored the values as if they were
  in the file's units. Units are compared as text, so write `m/s` as the file
  does.
- `gamut get` applies `--zone` to coordinates and mesh labels. They came whole.
- `gamut get` refuses an empty `--where ""` or `--zone ""`. An empty condition
  selected every run.
- `gamut get` writes an int64 array to a CSV as whole numbers. Large ones were
  rounded.
- `gamut get` refuses to write coordinates to a CSV, and mesh labels that are
  not one line per run. They were written when the mesh happened to have as
  many nodes or cells as there were runs.
- `gamut build` and `gamut append` refuse a name that is given twice, and an
  integer that a float64 cannot hold. They took the last of the two, and rounded
  the integer.
- On a changing mesh, `gamut build` and `gamut append` check the field files of
  each run against that run's mesh. Only the total was checked.

#### VTK

- With `--parameters`, `gamut-vtk import` looks for the files in the folder it
  is given. It looked beside the table, where files of the same names could
  belong to another campaign.
- `gamut-vtk import` refuses files that VTK could read only in part, integer
  arrays of several components and integers that a float64 cannot hold.
- `gamut-vtk export` and `to_pyvista` write a vector that has only x and z as x,
  0, z. Its z was in the place of y.
- `gamut-vtk export` gives each run a file of its own when names collide, and no
  longer overwrites a field that is named like a vector.
- `gamut-vtk export` stops and names the file when the disk is full. It could
  report success with a file cut short, or crash.

### What may stop a script that worked

The refusals above can also stop a script. These changes can too:

#### General

- An append refuses a file that the user may not write. It replaced the file.
- On Windows, a new file whose name has a colon, such as `run 12:30.gamut`, is
  refused. The data went to a hidden part of an empty file named `run 12`, which
  a mail or a zip file loses.
- Text longer than an attribute holds (about 65490 bytes) is refused in notes,
  `method` and a model's text while appending too. `extract` and `write_copy`
  could not copy a file that held it.
- Text that is not UTF-8 is refused in `writer`, `method` and the name of a
  vector (E3).
- In MATLAB and C++, text with a NUL character inside it is refused. It was cut
  there.
- In Python and Julia, `get_mesh_label` with one `row` on a shared mesh returns
  one code per node or cell. The result had one more axis, of length 1.
- `create` refuses a mesh `per="group:"` that does not name a label (E6). The
  file took no run and was not valid.
- `validate` reports values, constants and model arrays that were never written
  (E20), as another HDF5 tool can leave them. They read as zeros. A constant or
  a model's array with a fill value of its own is reported as well.
- `validate` reports a damaged group, dataset or part of a model (E23) and a
  role that is not text (E3). It passed over them or only warned.
- `validate` reports more faults in files from other tools:
    - a field or mesh label called `row` or `coordinates` (E8), and a field of a
      vector without its `axis` (E13), which the specification now rules out;
    - illegal names in a model's numbers (E8);
    - a mesh without `per`, or a changing mesh with cells without
      `instance_cells` (E2);
    - a model file whose mesh is per group (E6);
    - a model that reads coordinates in a file without a mesh (E17).
- A file whose numbers are stored in a type that is not one of HDF5's standard
  integers or IEEE floats is refused (E4, E3 or E18). It passed as valid, and
  appending to one could end the program. Files from h5py, netCDF4, MATLAB and
  Julia with standard types are read as before.
- A damaged or crafted `gamut/1` file is refused where it could end the program,
  or take far more time and memory than its size explains. That is when its
  dimension scales are not as HDF5 writes them (E19), a dataset of values
  declares more chunks than the file has bytes (E20), or its mesh is of no kind
  the format has (E6).
- Reading a mesh's cells refuses a cell of an unknown type (E6), with the wrong
  number of nodes, or that names a node the mesh does not have (E10). `validate`
  reported such cells, but a read and an export to VTK passed them on.
- A file is not opened to add runs when a column holds another number of rows
  than the file or has the wrong shape (E5), or when the counts of its mesh, a
  field on a changing mesh or the names of a label do not agree with its data
  (E19, E21). New runs were stored against the wrong rows or nodes. `validate`
  already reported such files. netCDF4 can make one when it writes with
  unlimited dimensions.
- `validate` reports a dimension scale whose attributes cannot be read (E23).
  It passed, and `write_copy` left the attributes out without saying so.
- `validate` reads coordinates and mesh labels whole to find damage in them, so
  it takes longer on a file with a large mesh. So do `extract`, `write_copy` and
  `append`, which validate their source first.

#### MATLAB

- `'precision'` applies to parameters and arrays, where it was ignored. Give the
  values of one named int64 as an integer class, such as `int64(5)`. A parameter
  or array named float32 is refused.
- Declarations refuse `run_group`, `round_bits` and `with_respect_to`, and name
  the MATLAB spelling, such as `runGroup`. They were ignored.
- A fractional `axes` or number of nodes is refused.
- A char matrix, a cell array of model text with several rows and columns, and
  int8 arrays in a model are refused. Give int32 or int64 for int8.

#### Julia

- Text matrices in a model's numbers are refused.

#### C++

- Compile C++ programs again with the new header. In a locale with a decimal
  comma, `related` in a program built with the 3.0.0 header reads the quantile
  `0.975` as 0.

#### Command line and VTK

- `gamut get --force` on a link replaces the file that the link points to. It
  replaced the link.
- `gamut get --where` with a name that its label does not have exits with status
  2, as for other wrong commands. The status was 1.
- `gamut-vtk import .` writes `NAME.gamut` beside the folder and names it after
  the folder. It wrote `..gamut` inside the folder.

### Other corrections

#### General

- The packages carry a corrected HDF5. Two faults in it let a damaged or
  crafted file make a program hang or crash. A core built against another
  HDF5, as in a conda package, can still have them. See
  [security](https://bijective-systems-org.github.io/gamut/security.html).
- In a locale with a decimal comma, numbers in `related`, notes and `where`
  conditions keep their decimal point. `related` failed in Python, and `select`
  refused `x > 0.25`.
- A closed file opens at once, also while a program that was started during the
  writing still runs. It was refused with "cannot open ... as an HDF5 file".
- On Windows, a program started while a file is open to read no longer keeps an
  append from replacing the file.
- A file that cannot be opened says why, such as "Permission denied", still
  being written, or left unfinished by a program that stopped.
- An append keeps the file's owner and group where the system allows. They
  became those of the user who appended. On Windows, it keeps the file's own
  permissions; it took those of its folder.
- On Windows, appending to a file and writing a `gamut/2` file wait a few
  seconds for a virus scanner or a search indexer that has the new file open.
  They failed at once.
- The time to store a large batch grows with its size, no longer with the square
  of it. A call of `add_runs` with a few million rows could take very long.
- `evaluate` is faster with labels that have thousands of names. Its time grew
  with the square of their number.
- `evaluate` warns when it is given coordinates that no model reads. The results
  are computed without them.
- The library works in a program that traps floating-point errors or changes the
  rounding, and gives that program's settings back after each call. A missing
  value could end such a program.
- A study on a changing mesh that was closed before its first run takes runs
  with cells.
- A study whose parameter and label names together exceed about 65000 bytes
  can be closed. It goes without the `coordinates` attribute that netCDF tools
  use.
- `extract` works on a file that holds a note with an illegal name, written by
  another program. It leaves that note out, and `validate` names it (W5).
- Error messages say more, in every language and on the command line: which name
  is misspelt or missing, which run holds a missing value, which column has the
  wrong length, which line of a CSV is at fault, which values differ in an
  append, and what became of a file when the disk filled up. They say that rows
  and cells count from 0.
- The `gamut/1` specification says more exactly what a file may hold, for those
  who write their own reader or writer. Examples are the form of `created`, the
  names `row` and `coordinates`, and the bits that rounding may keep.
- The documentation says that a model's numbers come back in alphabetical order
  of their names (`layer10` before `layer2`). Look each number up by its name.

#### Python

- `evaluate` takes a DataFrame, as `add_runs` does.
- `evaluate` takes one run's array as a plain vector wherever it stands among
  the inputs.
- pandas' nullable numbers are also taken with pandas before 2.2. They were
  refused as text.
- Big-endian float32 results stay float32. They were stored as float64.
- One value picked from a DataArray is taken as a value or a label.
- Ctrl-C, or a signal handler that closes the study, no longer crashes the
  process while a run is added or the file is closed. A run that was being added
  when the study was closed is not stored.
- Closing a study waits for the reads of other threads, and a later read says
  that the study is closed. The process crashed, most often when a `with` block
  ended on an error while a thread pool still read.
- The package's errors can be pickled, so they reach the parent of a worker
  process. A refused `gamut/2` file made `multiprocessing.Pool.map` wait for
  ever.
- On Windows, an answer of `evaluate` that is never closed no longer ends the
  program with an error.
- `register_model_type` warns when it gives a type's name to another class.
- `import gamut` warns when the core it loads is older than the package, as when
  `GAMUT_LIBRARY` still names the 3.0.0 core after an upgrade.
- Every method of `gamut.exchange` has a docstring.

#### MATLAB

- `addRuns` takes one run whose columns are arrays, and text as one label name.
- `evaluate` takes a table of inputs.
- Categories and a model's text may be given as a string array. A missing string
  is refused.
- Labels, model inputs and files to append may be given as a cell array of
  strings, such as `{"a"; "b"}`.
- A registered model type stays registered after `clear all`.

#### Julia

- A Float32 column whose type admits `missing` stays float32.
- A text column whose type admits `missing` is taken when no value is missing.
- `evaluate` takes one run whose array is given as a plain vector, whatever the
  array is called.
- The package warns when `GAMUT_LIBRARY` names an older core.
- In a `gamut/2` file, a span past the end is refused in the positions that were
  given, counted from 1.

#### Command line

- `gamut append` takes a study file whatever its suffix. It read one that was
  not named `.gamut` as JSON.
- `gamut build` and `gamut append` take int64 parameters. They refused them.
- CSV and JSON files are read and written as UTF-8 on every system. A byte order
  mark is accepted, and with one UTF-16, as Windows PowerShell writes it.
- On Windows, `gamut append study.gamut parts\*.gamut` takes the files that the
  wildcard names. It said that there is no such file.
- On Windows, `gamut get` says which output is open in another program, such as
  Excel. It named a temporary file.
- On Windows, `exchange_migrate` takes paths with accents and other letters.
- Ctrl-C during `gamut append` leaves the file as it was. The runs had been
  added. During `gamut get -o OUT.gamut`, it leaves no output.
- A full disk or a closed pipe on the standard output no longer changes the exit
  status of an append that was done.
- The outputs of `gamut get` have the permissions of a new file, or those of the
  file they replace. Only their owner could read them.
- `gamut get` says on standard error when no run meets the condition.
- `gamut info` lists notes, private records and label names that no run has. A
  smaller study made by `gamut get` still holds them. `--json` adds `notes` and
  `private_records`.
- `exchange_migrate` says why each item is refused, and says on standard error
  that nothing was written.

#### VTK

- `gamut-vtk import` takes point clouds that differ in their number of points,
  as a changing mesh.
- `gamut-vtk import` takes a `time` column without a `group` as the steps of one
  run.
- `gamut-vtk export` reports what it leaves out, such as scalar results.
- On Windows, `gamut-vtk export` writes `_` for a character that a file name
  cannot hold. A run called `M0.8:a2` went into a hidden part of an empty file.
- `gamut.vtk` takes `~` in a path as the home folder for every file. An export
  put its tables in a folder called `~`.
- `gamut-vtk` reports a missing folder, a multiblock file or an output it cannot
  write as a problem, also under `--json`.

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
