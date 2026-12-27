# Rules and validation

Every rule of `gamut/1` is numbered in the
[specification](../reference/specification.md#16-validation).
An **error** (`E`) makes a file invalid: units that do not parse, a name
used twice, a label code outside its table, cells that point at a node
the mesh does not have. A **warning** (`W`) says what a reader should
know about a valid file: runs that failed, results that are missing, a
parameter outside its bounds. Two numbered rules only refuse an append and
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

`gamut validate` checks a file from anywhere, written by any tool. For a
`gamut/1` file it reports every finding it can decide at once:

```console
$ gamut validate polar.gamut
no errors, 3 warnings
  W2 status: 1 row is not converged (1 failed), the first row 17 (counting from 0); tools that train on the file may leave such rows out or refuse the file
  W3 cd: 1 value is missing or not finite, the first at row 17 (counting from 0)
  W3 cl: 1 value is missing or not finite, the first at row 17 (counting from 0)
$ gamut validate cylinder.gamut
no errors, no warnings
```

The run that failed in [the first example](../guide/01-run-tables.md) is
reported, so whoever receives the file sees it without being told. A row
in a finding is a position in the file, counted from 0. An array of more
than 2²⁶ values is reported (W11) rather than checked value by
value. `validate` is
also a call in every language for `gamut/1`, and `gamut validate --json`
gives the
findings to a script. Readers make the checks a read needs on what they
read, within the limits in [files from outside](../security.md).

For a `gamut/2` file, `gamut validate` selects the reader the root
declares and checks every value of the file against the
[`gamut/2` rules](https://github.com/bijective-systems-org/gamut/blob/main/formats/gamut2/SPEC.md#4-rules)
and stops at the first refusal. A corrected file can therefore meet
another. Opening a study in a program checks what the file declares, and each
value is checked
[before it is returned](../guide/large-studies.md#read-without-loading).
`Study.validate` and `check="all"` make every check.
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

The version of the format is not the version of the libraries: Gamut 2
writes and reads `gamut/1` files, the same files Gamut 1 wrote. Gamut 3
still does so by default. It also writes and reads `gamut/2` through
separate interfaces that name that format. Neither reader opens the
other's files, and files from the earlier `gamut-draft/2` prototype are
refused. `gamut info` and `gamut validate` select the reader for either
format. Every 3.x release reads all versions of `gamut/2` before it, and
later major releases do so for at least two years after the last release that
writes a version. `for_reader="3.0"` writes a file that Gamut 3.0 opens
([exchanging studies](../guide/exchange.md)).
