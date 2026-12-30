# 9. Combining files

## Join runs from parallel jobs

Give each job its own study. Copy the first study and add the others to
the copy in one command. Use the same format for every file.

```bash
cp job1/out/family.gamut family.gamut
gamut append family.gamut job2/out/family.gamut job3/out/family.gamut
gamut validate family.gamut
```

The rows follow the files in command order. A refusal leaves the copy
unchanged. Keep the originals until the combined file has been checked.

### Parallel jobs in `gamut/2`

**Keep the original if anyone uses Gamut 3.0.** Joining jobs with
`gamut append` replaces the destination with a revision that requires
Gamut 3.1 or later. In every language, adding runs or setting a note
in append mode does the same on successful close. Neither path saves
a backup. To share the revision, see
[Files for Gamut 3.0](../concepts/formats.md#files-for-gamut-30).

**Assign row IDs before splitting the work.** For example,
use each member's number in the full family as its `row_id` when each
member has one run. If every job starts at 0, the first two jobs both
claim row 0 and the command refuses the join. For several runs per member,
give each run a distinct ID and use a group label for the member.
If two jobs include the same observation, keep it only once. Assigning
it a second ID would count it twice.

The command writes one new revision and replaces the destination only
after checking it. The original row IDs stay with their values. Group
labels match by name, even when the codes differ. When a moving or
changing mesh names `member` as its group, the same member must have
the same geometry in every job. A row label alone gives no such check,
even with `--strict`. [Positions stored as fields](03-geometry-families.md#when-a-design-has-no-mesh)
can differ by row. The files must agree on units, frames and reference
values. Each source must have at least one new row and no repeated IDs.
Finish any interrupted writes first.

Check the combined file against the list of jobs. For a group label
called `member`, `study.values("member")` gives the name on each row.
The group description lists the declared members with no runs in
`without_rows` (`withoutRows` in MATLAB). In Python, use
`study.describe("member").without_rows`. If several jobs cover one member, a missing job
can still leave that member with rows. Compare row IDs to find missing runs.

A run can contain a moment but lack the point it was measured about.
If the study names that point and its coordinates are missing, Gamut
keeps the moment and reports the number of affected runs and an example
row ID. This check covers both new runs and results added later. Use
`strict=True` to stop before writing. Repeating a measurement already in
the file does not count as adding it again.

A keyed note such as `mesh_definition` applies to the whole study. Write
the same value in every job. If a source gives a different value or adds
a key, the command names the key and stops (R2). If only the destination
has the key, it keeps the note for all rows and reports the omission.
Use `--strict` to stop there too. If every job omits a required note,
only your application can detect that. Use a row label for the job name.

Check that the files belong together before changing a note. For example,
two meshes may have the same connectivity and different spacing.
Use [`create_revision`](exchange.md#add-runs) to keep the base at its original
path or to supply updated notes. To fill in results for existing rows,
use [`add_results`](exchange.md#add-results-that-arrive-later).

### Check the join

To stop before replacing a file when a comparison needs your attention,
use `gamut append combined.gamut job2.gamut --strict`. For example, the
jobs may both give a value called `lift` in newtons without saying which
direction is positive. By default Gamut reports the missing descriptions
and joins the files. With `--strict` it leaves them unchanged (R7).
Conflicting units stop either call.

To keep a record of a join, use `--json` and save the `remarks` array.
In Python, pass an empty list as `remarks` to `gamut.append`,
`create_revision` or `add_results`. Each call replaces the contents
with its own remarks. Use `strict=True` for the same check. The usual
notices still appear. If you need a full history, keep the command or
the arguments you supplied as well.
The remarks stay with the caller. The file keeps the resulting
declarations, values and reasons.

### When jobs return different results

Suppose job 1 saved lift and job 2 saved drag for different runs.
Ordinary append refuses the join because a missing column can be a
mistake in an export. If you expect these gaps, use
`gamut append combined.gamut job2.gamut --fill-missing-results` on
a copy of job 1.

| Run | Lift (N) | Drag (N) |
|---|---:|---:|
| 17 from job 1 | 13 | missing |
| 3 from job 2 | missing | 2 |

The two missing entries are NaN. Their reason is `unspecified`.
Gamut reports which columns it filled on each side. Keep that report if
you need to tell these gaps from entries already marked `unspecified`.
An existing reason such as `failed` stays as it was. Only floating-point
columns explicitly declared as results can be filled. Both jobs still
need matching inputs, labels, meshes and axes. A field gets one missing
value per position on that run's own mesh.

In Python use `fill_missing_results=True` with `gamut.append` or
`create_revision`. For an answer to a run already in the file, use
`add_results` with that run's ID.

### Choose the marking for the whole file

If every file carries the same distribution statement, Gamut keeps it.
If none has one, the result has none. Otherwise the join stops until you
choose. Check which statement applies to the combined data.

- Give the text with `--marking "Example data for the design team"`.
- Use `--marking-from destination` to keep the destination's marking.
- Use `--marking-from source:2` to take the second source's marking.
  Count the sources from 1, excluding the destination. With a single
  source you can also say `--marking-from source`.

Choose one option. A blank statement or an unmarked file cannot be used
to clear a marking. The file stores the resulting text. The person
distributing it decides who may receive it.

The same choice is available in the library. In Python use `marking`
or `marking_from`. For example, `gamut.append(dst, [a, b], marking_from="source:2")`
takes the marking of `b`. For a new path, late results or a prediction,
the input names follow the call.

| Call | Inputs for `marking_from` |
|---|---|
| `create_revision` | `base` or `batch` |
| `add_results` | `base` or `results` |
| `prepare_request` | `model` or `query` |

## Copies and new row IDs in `gamut/1`

Studies grow: a second batch of runs on another day, a few failed runs
repeated. Three calls move runs between files, and each checks everything
before it writes the first row, so a refused call adds no
row and changes no run in either file.

| Call | Does |
|---|---|
| `append(dst, src)` | adds `src`'s runs to `dst` in place |
| `extract(src, dst, rows)` | writes chosen runs of `src` as a new file |
| `write_copy(src, dst)` | rewrites a file with the default layout |

MATLAB spells them `gamut.append`, `gamut.extract` and `gamut.writeCopy`,
Julia `GamutFile.append!`, `GamutFile.extract` and `GamutFile.write_copy`, and C++
and Rust `gamut::append`, `gamut::extract` and `gamut::write_copy`. Row ids are the
file's own and count from 0 in every language.

The example writes two days of a Mach sweep, appends the second to the
first, keeps the converged runs, and rewrites that file.

/// tab | Python

```python
sweep("monday.gamut", [0.5, 0.6, 0.7])
sweep("tuesday.gamut", [0.8, 0.9])
print("appended", gamut.append("monday.gamut", "tuesday.gamut"), "runs")

with gamut.open("monday.gamut") as study:
    good = study.select("status == converged")
gamut.extract("monday.gamut", "converged.gamut", good)
gamut.write_copy("converged.gamut", "converged_copy.gamut")

with gamut.open("converged.gamut") as study, gamut.open("converged_copy.gamut") as copy:
    print("kept ids:", *study.row_ids, "at mach", *(f"{m:g}" for m in study.values("mach")))
    same = study.describe().file_id == copy.describe().file_id
    print("same file id after the rewrite:", "yes" if same else "no")
print("valid:", "yes" if gamut.validate("converged.gamut").ok else "no")
```

///

/// tab | MATLAB

```matlab
sweep('monday.gamut', [0.5 0.6 0.7]);
sweep('tuesday.gamut', [0.8 0.9]);
fprintf('appended %d runs\n', gamut.append('monday.gamut', 'tuesday.gamut'));

study = gamut.open('monday.gamut');
good = study.select('status == converged');
study.close();
gamut.extract('monday.gamut', 'converged.gamut', good);
gamut.writeCopy('converged.gamut', 'converged_copy.gamut');

study = gamut.open('converged.gamut');
copy = gamut.open('converged_copy.gamut');
fprintf('kept ids:%s at mach%s\n', sprintf(' %d', study.rowIds), sprintf(' %g', study.values('mach')));
answers = {'no', 'yes'};
fprintf('same file id after the rewrite: %s\n', answers{strcmp(study.describe().fileId, copy.describe().fileId) + 1});
study.close();
copy.close();
found = gamut.validate('converged.gamut');
fprintf('valid: %s\n', answers{(isempty(found) || ~any(startsWith({found.rule}, 'E'))) + 1});
```

///

/// tab | Julia

```julia
sweep("monday.gamut", [0.5, 0.6, 0.7])
sweep("tuesday.gamut", [0.8, 0.9])
println("appended ", GamutFile.append!("monday.gamut", "tuesday.gamut"), " runs")

good = GamutFile.open(study -> GamutFile.select(study, "status == converged"), "monday.gamut")
GamutFile.extract("monday.gamut", "converged.gamut", good)
GamutFile.write_copy("converged.gamut", "converged_copy.gamut")

GamutFile.open("converged.gamut") do study
    GamutFile.open("converged_copy.gamut") do copy
        println("kept ids: ", join(study.row_ids, " "), " at mach ",
                join((@sprintf("%g", m) for m in GamutFile.values(study, "mach")), " "))
        same = GamutFile.describe(study).file_id == GamutFile.describe(copy).file_id
        println("same file id after the rewrite: ", same ? "yes" : "no")
    end
end
println("valid: ", all(f -> f.severity != "error", GamutFile.validate("converged.gamut")) ? "yes" : "no")
```

///

/// tab | C++

```cpp
sweep("monday.gamut", {0.5, 0.6, 0.7});
sweep("tuesday.gamut", {0.8, 0.9});
std::printf("appended %lld runs\n", (long long)gamut::append("monday.gamut", "tuesday.gamut"));

const auto good = gamut::open("monday.gamut").select("status == converged");
gamut::extract("monday.gamut", "converged.gamut", good);
gamut::write_copy("converged.gamut", "converged_copy.gamut");

const auto study = gamut::open_study("converged.gamut"), copy = gamut::open_study("converged_copy.gamut");
std::printf("kept ids:");
for (const int64_t id : study.row_ids()) std::printf(" %lld", (long long)id);
std::printf(" at mach");
for (const double mach : study.values("mach")) std::printf(" %g", mach);
std::printf("\n");
const bool same = study.describe().file_id == copy.describe().file_id;
std::printf("same file id after the rewrite: %s\n", same ? "yes" : "no");
std::printf("valid: %s\n", gamut::validate("converged.gamut").ok ? "yes" : "no");
```

///

/// tab | Rust

```rust
sweep("monday.gamut", &[0.5, 0.6, 0.7])?;
sweep("tuesday.gamut", &[0.8, 0.9])?;
println!("appended {} runs", gamut::append("monday.gamut", "tuesday.gamut")?);

let good = gamut::open("monday.gamut")?.select("status == converged")?;
gamut::extract("monday.gamut", "converged.gamut", good)?;
gamut::write_copy("converged.gamut", "converged_copy.gamut")?;

let (study, copy) = (study::open("converged.gamut")?, study::open("converged_copy.gamut")?);
let (ids, machs) = (study.row_ids()?, study.values::<f64>("mach", ..)?.values);
println!("kept ids:{} at mach{}", ids.iter().map(|id| format!(" {id}")).collect::<String>(),
         machs.iter().map(|m| format!(" {m}")).collect::<String>());
let same = study.describe("")?.file_id == copy.describe("")?.file_id;
println!("same file id after the rewrite: {}", if same { "yes" } else { "no" });
println!("valid: {}", if gamut::validate("converged.gamut")?.ok { "yes" } else { "no" });
```

///

Each prints:

```text
appended 2 runs
kept ids: 0 1 2 3 at mach 0.5 0.6 0.7 0.8
same file id after the rewrite: yes
valid: yes
```

### Append

Both files need the same declarations and the same mesh. Bounds and
rounding settings may differ. Appended runs get new ids that continue
the destination's. The destination applies its own rounding settings
to incoming values, including rows read from another file. It keeps
its existing values and discards the source's rounding declaration.
Copying a file or extracting rows preserves each stored result and its
precision declaration.

Category tables merge by name, so a status `failed` in one file is
`failed` in the other whatever its code. A group member found in both
files must have the same geometry in both.

A file may carry a portion marking, its author's free text about who may
see it (`portion_marking` when it is created). Appending keeps the
destination's: runs from an unmarked file take it, and runs from a file
marked otherwise are refused (E27), since they would lose their own. To
append them, state the marking the result carries:
`append(dst, src, marking=m)` in Python, `gamut.append(dst, src, 'Marking', m)`
in MATLAB, `GamutFile.append!(dst, src; marking=m)` in Julia,
`gamut::append(dst, src, m)` in C++, `gamut::append_marked(dst, src, m)`
in Rust, and `gamut append FILE SRC --marking TEXT` on the command line.
The destination then carries it, whatever the two files did. An empty
marking is refused: append cannot remove a marking.

The destination also keeps its own title, source and notes. A line on standard
error names a `source` and notes of the other file that it does not have, and says
where its title differs. To bring a note up to date, open the file to append and
set it, before or after adding runs: `study.notes["setup"] = "..."` in Python,
`study.setNote('setup', "...")` in MATLAB, `GamutFile.set_note!(study, "setup", "...")`
in Julia, and `study.note("setup", "...")` in C++ and Rust.

Jobs that run at once each write their runs to a file of their own, and
the last step appends them all in one call: a list of files in Python
(`append(dst, [a, b, c])`), a cell or string array in MATLAB, a vector in
Julia, `gamut::append_files` in C++ and Rust, and several files on the
command line (`gamut append study.gamut parts/*.gamut`). The result is
that of appending them one by one, in order, but the destination is
copied once rather than once per file, and it gets every file's runs or
none; an error names the file it is about.

Appending a file in two calls adds its runs twice; naming it twice in one
call is refused. To repeat a merge, delete the
merged file and start again from the copy.

A file that `evaluate` wrote records the `file_id` of its model file in
`evaluated_from` ([models](07-models.md)). Append joins two such files
only when both name the same model file. It refuses to add runs without
that record to a prediction, and predictions to a file without one.
Append never changes the destination's `evaluated_from`. Extract and
write copy keep it.

Extract and write copy preserve the producer's byte records in
`/private` or refuse the operation. Append keeps the destination's
private records. Retain the source if you need its private records.

### Extract

The chosen runs keep their ids, so a run can be traced back
to the study it came from. Tables are kept whole; a changing mesh keeps
only the meshes the chosen runs use.

### Write copy

Use `write_copy` to replace fine chunks with Gamut's default chunk
shapes and compression in a new file. Choose a path that does not exist.
The copy keeps the original `file_id` and creation time.

A study can pass validation even when this writer cannot reproduce it.
For example, a producer may store a nested group in `/private`. A reader
can use the study, but this writer can copy only byte records there.
It reports the first object it cannot carry and leaves the destination
absent. Keep the original. To rewrite it, use a writer that understands
that object. [Section 17](../reference/specification.md#17-versions-and-additions)
lists the cases.

## Notes

- To add runs as they finish, open the file to append instead
  ([run tables](01-run-tables.md#notes) gives each language's spelling):
  it takes `add_run` as a new study does, and `add_runs` for many at once in the
  [earlier form](../reference/earlier-calls.md). A batch refused
  for its data (a missing value, a wrong shape) adds nothing and changes
  no run. The runs go to a copy beside the file, which replaces it when
  the file closes, with its permissions, and its owner and group where the
  system allows. When the group cannot be kept, the new one gets no rights
  that only the old one had. A process killed while it appends, by a crash or a
  job's time limit, or a write that fails (a full disk), loses the runs
  of that session and leaves the file as it was, and `append` adds all of
  a source's runs or none. The copy is a clone, which costs nothing, on
  filesystems that make them (APFS, Btrfs, XFS); elsewhere it is a
  full copy, so close the file once per batch of runs rather than once
  per run. One process appends to a file at a time, and only on a
  filesystem with file locks; others can read it meanwhile, and a reader
  that opens it after it closes sees the new runs. On Windows, which
  cannot replace a file another program has open, closing waits a few
  seconds for readers to let go of the file, then says it is in use:
  calling `close` again retries, while a `with` or `do` block gives the
  session up and leaves the file as it was. A process killed while it
  creates a new file leaves that file with every run that was added, except in [one short
  moment](../concepts/formats.md#a-long-sweep) that can cost the file. One killed while
  it appends can leave its copy beside the file, named after it with
  `.appending-` and eight more characters, and a lock file named after
  it with `.appending`; the next append removes both.
- Close a file that you opened to append before another program writes it.
  The lock stops only a second append. A program that exports to the same path, a
  move or a copy can still replace the file. When the append closes, Gamut
  leaves the newer file as it is and reports an error. It keeps the earlier
  file with your added runs beside it, named after it with `.appended-` and
  eight more characters. Keep the file you need, or add the runs again.
  When you forget to close a study, the language closes it later, for example
  when you leave a notebook. Python, Julia and MATLAB then give a warning. C++
  and Rust say nothing, so look for that file. On a network drive, Gamut can
  miss a change that another computer makes just before the append closes.
  **Gamut 2.3.0 to 3.0.1 do not check this:** closing the append puts the
  earlier file, with your added runs, over the newer one without a message.
- A job with a time limit can lose only its last batch. Create the file
  with its first run, which brings the mesh if there is one, and close it.
  Then open it to append for each batch of runs, and close it after the
  batch. Declare a float32 result with `"dtype": "float32"` when you
  create the file: one closed without runs stores a result as float64
  unless told. When the job starts again, first open the file to read,
  take `n_rows` (`nRows` in MATLAB) to see how many runs it has, and
  close it. A file open to append does not give its row count, names or
  declarations.
- In Python and Julia, threads may add runs to one open study; each run goes
  in whole. In C and C++, let one thread at a time add runs. A forked
  process cannot add to a study its parent opened: open the file there.
- Opening a file that carries a portion marking shows it, once per file
  in a process: a block naming the file, then the marking whole, the same
  in every language. Python prints it on `sys.stderr` (so it shows in a
  notebook), C, C++, Rust and the command line on stderr, Julia logs it
  with `@info`, and MATLAB issues the warning `gamut:marking`.
  `gamut.set_marking_notice` routes it: `False` turns it off and a
  function of the path and the text receives it; Julia, C++ and Rust have
  `set_marking_notice` too, MATLAB `warning('off', 'gamut:marking')`, and
  the command line `gamut --no-marking-notice` (and `gamut-vtk`'s). A program that turns it
  off takes on any duty to show the marking: Gamut cannot make anything
  display it, since any HDF5 tool reads the file. What a `gamut/2` call says of
  its own work, such as an input outside a model's bounds, comes the same way
  and stays on. MATLAB gives it as the warning `gamut:remark`.
- `validate` checks a file against the rules of the specification. Each
  finding has its rule, the path of what it concerns and a message. Python,
  C++ and Rust return a report with `ok`, `errors` and `warnings`, MATLAB and
  Julia the findings, each with its severity.

Source: [Python](https://github.com/bijective-systems-org/gamut/blob/main/examples/09_combining_files.py),
[MATLAB](https://github.com/bijective-systems-org/gamut/blob/main/examples/matlab/combining.m),
[Julia](https://github.com/bijective-systems-org/gamut/blob/main/examples/julia/combining.jl),
[C++](https://github.com/bijective-systems-org/gamut/blob/main/examples/cpp/combining.cpp),
[Rust](https://github.com/bijective-systems-org/gamut/blob/main/examples/rust/combining.rs).
[Run the examples](README.md#run-the-examples) with
`examples/09_combining_files.py` in Python or `combining` in the other languages.

Next: [VTK](10-vtk.md).
