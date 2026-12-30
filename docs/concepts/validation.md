# Rules and validation

Every rule of `gamut/1` is numbered in the
[specification](../reference/specification.md#16-validation).
An **error** (`E`) makes a file invalid: units that do not parse, a name
used twice, a label code outside its table, cells that point at a node
the mesh does not have. A **warning** (`W`) says what a reader should
know about a valid file: runs that failed, results that are missing, an
input outside its bounds. Two numbered rules only refuse an append and
are never findings. E25 refuses a valid file whose dimensions cannot grow,
and E27 refuses runs whose portion marking differs from the file's.

A valid file follows the rules of its format. Validation cannot establish
that its values are physically correct.

## Checked when written

A writer checks its input against the rules as it goes, and refuses what
would break one: the call fails, names the rule, and leaves the file as
it was. A file a Gamut library has finished is valid, so problems surface
where they are made, not when someone else opens the file.

## Checked when received

`gamut validate` checks a file from anywhere, written by any tool. These two studies use `gamut/2`.

```console
$ gamut validate polar.gamut
gamut/2: no errors
$ gamut validate cylinder.gamut
gamut/2: no errors
```

The [wing study](../guide/01-run-tables.md) includes a failed run.
It is valid because the missing coefficients and their reasons are
recorded. Read the status label to find the failed run.

For a `gamut/1` file, validation reports all findings it can decide
together. A row in a finding is a position in the file, counted from 0.
An array of more than 2²⁶ values is reported (W11) rather than checked value by
value. `validate` is
also a call in every language, and `gamut validate --json` gives the
findings to a script. Readers make the checks a read needs on what they
read, within the limits in [files from outside](../security.md).

For a `gamut/2` file, `gamut validate` selects the reader the root
declares and checks every value of the file against the
[`gamut/2` rules](https://github.com/bijective-systems-org/gamut/blob/main/formats/gamut2/SPEC.md#4-rules)
and stops at the first refusal. A corrected file can therefore meet
another. Opening a study in a program checks what the file declares, and each
value is checked
[before it is returned](../guide/large-studies.md#read-a-part).
`gamut.validate(path)` and `gamut.open(path, check="all")` make every check.
Opening a model contract does not run it.

## Versions

A file's root says which format it follows, `gamut/1` or `gamut/2`. Within
`gamut/1`, additions only add. A reader that meets something newer than
itself, an attribute or role it does not know, ignores it and goes on, so
a file that uses a later addition stays readable; `validate` reports it
(W5). A change that
would make an existing file mean something else needs a different format
marker, and a reader refuses a marker it does not know, naming it.
`gamut/2` grows by numbered versions. A file that uses something added after
version 3.0 carries a marker that names the version it needs, such as
`NEEDS_GAMUT_3.1_OR_LATER`, and an older reader refuses it. Nothing is
ignored: a reader refuses anything that the file's version does not define.

Gamut 1 and Gamut 2 wrote `gamut/1` files. Gamut 3 reads both formats.
The study calls introduced in 3.1 write `gamut/2` by default. The earlier
calls keep their original format. `gamut.open`,
`gamut info` and `gamut validate` choose the reader from the file. Files from
the earlier `gamut-draft/2` prototype are refused. Every 3.x release reads
all versions of `gamut/2` before it, and later major releases do so for at
least two years after the last release that writes a version.
`gamut repack` can write a copy that Gamut 3.0 opens
([two formats](formats.md#files-for-gamut-30)).
