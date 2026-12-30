# Opening files from outside

A study file often comes from someone else: a partner, a public dataset, a
customer. Every reader in this repository treats a file as untrusted input.
This page says what that protects against, what it does not, and what to do
about the rest. Rules named `E` and `W` belong to `gamut/1`, and rules
named `X` to `gamut/2`.

## What a reader does

Opening a `gamut/1` file reads its groups and attributes, never field
values or model data. Values are read when asked for. Opening a `gamut/2`
file reads it whole, model data included, and checks it against its
[specification](https://github.com/bijective-systems-org/gamut/blob/main/formats/gamut2/SPEC.md).
The open stops at the first refusal. A study of version 3.1 is opened
[without reading its values](guide/large-studies.md#read-a-part)
unless the program asks for `check="all"`. Each value is then checked before it
is returned, and `validate` checks the rest.

In both formats, every count taken from a file
is checked against a limit before a buffer is sized, so a file that claims
a billion rows cannot make a reader allocate for them. A soft or external
link in a file is never followed, and is an error (E22, X2) except in the
`/private` and `/VTKHDF` groups of a `gamut/1` file. A
dataset whose values HDF5 would fetch from elsewhere (external storage, a
virtual dataset) is also an error (E22, X5). A file cannot make a reader or
a writer open another file or path.

Gamut treats model state as data. Opening a file never looks for or
runs an evaluator. When you request predictions, your application
chooses the code that interprets the state. Treat that state as
untrusted input to your evaluator too.

`gamut/1` allows only
the gzip and shuffle filters, which HDF5 has built in, and a file naming
another filter is refused. `gamut/2` files of version 3.1 have the same two
and a checksum after them, and those of version 3.0 no filter. The core in the
wheels, the toolbox and the
release archives, which carries its own HDF5, also switches HDF5's filter
plugins off; a core built against a shared HDF5, from source or in a conda
package, leaves that switch to the other HDF5 users in the process. The core
reads the compressed data of both formats itself, chunk by chunk, and a
chunk that is not
stored whole, or does not inflate to its full size, is refused (E23, V3)
before anything is copied from it; HDF5 trusts these sizes, and a crafted
file could make it read or write past its own memory.

The cells of a `gamut/1` mesh are checked each time they are read. A cell of
an unknown type (E6), a cell with the wrong number of nodes, or a cell that
names a node the mesh does not have (E10) is refused, so a program that draws
the mesh does not look outside its points.

A file's marking is shown when the file opens, as text the core
composes the same way in every language: line ends become line feeds, and
each byte that is not UTF-8, each control character but the line feed and
the tab, each C1 control and each bidirectional override or isolate
becomes U+FFFD, so a crafted marking cannot move or clear a terminal,
reorder what is shown, or break a decoder; `gamut info` shows it the same
way. The notice is a courtesy, not a control: a program can route it or
turn it off, and any HDF5 tool reads the file without it, so a program
that turns it off takes on any duty to show the marking. Appending to a `gamut/1` file keeps
the destination's marking and refuses runs marked otherwise unless the
call states the result's (E27).

The exchange interface for `gamut/2` returns the `marking` of a study or of a
contract's layout as it is stored, so escape it before printing it to a
terminal. In Python, `gamut.exchange.safe` does this. If inputs disagree,
[choose a marking](guide/09-combining-files.md#choose-the-marking-for-the-whole-file)
for the whole output before combining studies or preparing a prediction.

`gamut validate` reports the rules a `gamut/1` file breaks, with where and
why, within the limits below. For a `gamut/2` file it reports the first
refusal, so a corrected file can meet another. A file that passes follows
the rules of its format. The check cannot establish that its values are
physically correct or that the producer's claims are true. A
read that cannot be carried out safely is refused with the rule and the
path of what it concerns.

The checksums in a `gamut/2` file of version 3.1 show accidental damage to
its values: a chunk whose bytes changed is refused (V3). They do not show a
change that somebody made on purpose, or values that were wrong when they were
written. In a `gamut/1` file the compression of each chunk has a checksum of
its own, which shows damage to compressed values (E23). Values stored without
compression have none, in `gamut/1` files and in `gamut/2` files of version
3.0, so damage there can go unnoticed.

## The limits

These limits apply to `gamut/1` files.

| A reader refuses | Above |
|---|---|
| a read of one array into memory | 2³⁰ values (8 GiB at 8 bytes a value) |
| a read touching small chunks | 2²⁰ chunks |
| one chunk, decoded | 1 GiB |
| the chunks of one dataset's grid | 2⁴⁸ chunks |
| a selection scanning rows | 2²⁷ rows |
| label names read at once | 2²⁵ rows |
| category tables read when a file opens, all together | 2²⁴ entries or 256 MiB |
| one model's arrays read together | 2³⁰ values (8 GiB) |
| groups nested inside each other | 64 levels |
| parentheses nested in a `where` selection | 64 levels |

Each refusal is rule E26, with the path of what was refused. A dataset of
values that declares more chunks than its file has bytes is refused as never
written (E20), before any of it is read. The limits are
far above what a study needs: a field of 8 GiB is read a part at a time,
which any of the reads in the [guide](guide/08-reading-parts.md) does. The
[corpus](https://github.com/bijective-systems-org/gamut/tree/main/corpus) holds hostile files built to cross each limit, and
every language is tested against them. Below the limits, validating takes
time in proportion to the values a file holds, which can be many more bytes
than the file has when they are compressed. To check label codes and missing results,
`gamut validate` reads every value of an array of up to 2²⁶ values (about
67 million); in a larger array it checks the structure only, and reports
the array as unchecked (W11).

A `gamut/2` study of version 3.0 holds at most 2 GiB of numeric content.
The reader loads the whole study and refuses a file beyond the
[3.0 limits](https://github.com/bijective-systems-org/gamut/blob/main/formats/gamut2/SPEC.md#93-limits)
(X11). Version 3.1 has [its own limits](https://github.com/bijective-systems-org/gamut/blob/main/formats/gamut2/SPEC.md#51-marked-files)
and allows larger studies.

For a marked file the default budget for values held by the core is half
the computer's memory or 3 GiB, whichever is greater. Use `memory` to
set a different budget. Loading the whole study with `check="all"`
fails (V2) if its values exceed the budget.

The budget excludes output arrays. In Python, `study.values("p")`
allocates space for the entire field even when the core reads it in
blocks. [Select rows or nodes](guide/large-studies.md) to keep the
returned array small.

## What it does not protect against

The HDF5 library reads a file's own bookkeeping before any code of this
repository sees it, and a damaged or crafted file can make HDF5 itself
fault, spin or take gigabytes of memory. `tools/damaged_files.py` measures
this: it damages every valid file of the [corpus](https://github.com/bijective-systems-org/gamut/tree/main/corpus) 140 ways (truncated, with single
bits flipped, or with runs of bytes zeroed), then validates each copy and
makes every read on it, each in a child process.

Measured on 23 October 2026 with the core built as the packages are (HDF5
1.14.6 linked in), and again under the address and undefined-behavior
sanitizers: all 840 copies were answered by rule, and every read of them
returned or was refused. Runs with more copies find the rare one HDF5
itself cannot meet: in 4200 copies under the sanitizers, seven crashed and
three hung, each inside HDF5's own code, most while reading a file's
dimension-scale attributes. Such a hang has been reported to the HDF Group.
Measured again on 25 November 2026 with HDF5 2.2.0 linked in, on 2100
copies of 15 files: every read returned or was refused, and validation hung
on one copy, inside HDF5's read of a dimension-scale attribute. The core
with 1.14.6 hangs on the same copy.

Version 3.0.1 corrects two faults in the HDF5 it carries, which
`tools/build_deps.sh` builds: one that causes such a hang, where a damaged
list of texts or references is read without end, and one where HDF5 reads
past the end of a damaged index and can crash. Measured on 25 December 2026
on 2380 copies of 17 files, validation hung on three copies with HDF5 2.2.0
as released, and on none with the corrected one, and every read of them
returned or was refused. A core built against another HDF5, as in a conda
package, keeps both faults unless that HDF5 has corrected them.

These measurements cover `gamut/1` files only. HDF5 can still have faults
that none of these copies met, in either format.

So for a file nobody vouches for, a separate process is the protection.
Check it with `gamut validate FILE` (or `gamut info`) in a child process
with a time limit before opening it in a long-running program, and in a
service that opens files from users, read them in a worker process it can
kill.

## Reporting a problem

A file that crashes or hangs a reader outside HDF5, or that a reader
accepts against the specification of its format
([`gamut/1`](reference/specification.md),
[`gamut/2`](https://github.com/bijective-systems-org/gamut/blob/main/formats/gamut2/SPEC.md)),
is a bug. Please report it
privately through GitHub's
[vulnerability reporting](https://github.com/bijective-systems-org/gamut/security/advisories/new)
for this repository, with the file if you can share it.
