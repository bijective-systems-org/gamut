# Opening files from outside

A study file often comes from someone else: a partner, a public dataset, a
customer. Every reader in this repository treats a file as untrusted input.
This page says what that protects against, what it does not, and what to do
about the rest.

## What a reader does

Opening a file reads its groups and attributes, never field values or
model data; values are read when asked for. Every count taken from a file
is checked against a limit before a buffer is sized, so a file that claims
a billion rows cannot make a reader allocate for them. A soft or external
link in a file is an error (E22) and is never followed, and so is a
dataset whose values HDF5 would fetch from elsewhere (external storage, a
virtual dataset): a file cannot make a reader or a writer open another
file or path.

Gamut treats model state as data. Opening a file never looks for or
runs an evaluator. When you request predictions, your application
chooses the code that interprets the state. Treat that state as
untrusted input to your evaluator too.

The format allows only
the gzip and shuffle filters, which HDF5 has built in, and a file naming
another filter is refused. The core in the wheels, the toolbox and the
release archives, which carries its own HDF5, also switches HDF5's filter
plugins off; a core built against a shared HDF5, from source or in a conda
package, leaves that switch to the other HDF5 users in the process. The core
reads compressed data itself, chunk by chunk, and a chunk that is not
stored whole, or does not inflate to its full size, is refused (E23)
before anything is copied from it; HDF5 trusts these sizes, and a crafted
file could make it read or write past its own memory.

A file's portion marking is shown when the file opens, as text the core
composes the same way in every language: line ends become line feeds, and
each byte that is not UTF-8, each control character but the line feed and
the tab, each C1 control and each bidirectional override or isolate
becomes U+FFFD, so a crafted marking cannot move or clear a terminal,
reorder what is shown, or break a decoder; `gamut info` shows it the same
way. The notice is a courtesy, not a control: a program can route it or
turn it off, and any HDF5 tool reads the file without it, so a program
that turns it off takes on any duty to show the marking. Appending keeps
the destination's marking and refuses runs marked otherwise unless the
call states the result's (E27).

`gamut validate` reports the rules a file breaks, with where and why,
within the limits below. A
read that cannot be carried out safely is refused with the rule and the
path of what it concerns.

## The limits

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

Each refusal is rule E26, with the path of what was refused. The limits are
far above what a study needs: a field of 8 GiB is read a part at a time,
which any of the reads in the [guide](guide/08-reading-parts.md) does. The
[corpus](https://github.com/bijective-systems-org/gamut/tree/main/corpus) holds hostile files built to cross each limit, and
every language is tested against them. Below the limits, validating takes
time in proportion to what a file declares: a small file that declares two
billion cells keeps `gamut validate` busy for about a minute before it
reports what is wrong. To check label codes and missing results,
`gamut validate` reads every value of an array of up to 2²⁶ values (about
67 million); in a larger array it checks the structure only, and reports
the array as unchecked (W11).

## What it does not protect against

The HDF5 library reads a file's own bookkeeping before any code of this
repository sees it, and a damaged or crafted file can make HDF5 itself
fault or spin. `tools/damaged_files.py` measures this: it damages every
valid file of the [corpus](https://github.com/bijective-systems-org/gamut/tree/main/corpus) 140 ways (truncated, with single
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

So for a file nobody vouches for, a separate process is the protection.
Check it with `gamut validate FILE` (or `gamut info`) in a child process
with a time limit before opening it in a long-running program, and in a
service that opens files from users, read them in a worker process it can
kill.

## Reporting a problem

A file that crashes or hangs a reader outside HDF5, or that a reader
accepts against the [specification](reference/specification.md), is a bug. Please report it
privately through GitHub's
[vulnerability reporting](https://github.com/bijective-systems-org/gamut/security/advisories/new)
for this repository, with the file if you can share it.
