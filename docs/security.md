# Opening files from outside

A study file often comes from someone else: a partner, a public dataset, a
customer. Every reader in this repository treats a file as untrusted input.
This page says what that protects against, what it does not, and what to do
about the rest.

## What a reader does

Opening a file reads its groups and attributes, never field values or
model data; values are read when asked for. Every count taken from a file
is checked against a limit before a buffer is sized, so a file that claims
ten billion rows cannot make a reader allocate for them. A soft or external
link in a file is an error (E22) and is never followed, and so is a
dataset whose values HDF5 would fetch from elsewhere (external storage, a
virtual dataset): a file cannot make a reader or a writer open another
file or path.

A file holds no executable code. A model's numbers are plain data, read by
software the reader has installed and registered. The format allows only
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
way, and the command lines show every other text from a file (a category
name, a model's `repr`, a message that quotes one) as the same rule
makes it. The notice is a courtesy, not a control: a program can route it or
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
| one read into memory | 2³⁰ values (8 GiB at 8 bytes a value) |
| a read touching small chunks | 2²⁰ chunks |
| one chunk, decoded | 1 GiB |
| the chunks of one dataset's grid | 2⁴⁸ chunks |
| a selection scanning rows | 2²⁷ rows |
| label names read at once | 2²⁵ rows |
| category tables read when a file opens, all together | 2²⁴ entries or 256 MiB |
| one model's arrays read together | 2³⁰ values (8 GiB) |
| groups nested inside each other | 64 levels |
| parentheses nested in a `where` selection | 64 levels |

Each refusal is rule E26, with the path of what was refused. A
fixed-length string attribute of more than 16 MiB is not refused but left
unread, and `gamut validate` reports it when the format defines it (E3).
The limits are far above what a study needs: a field of 8 GiB is read a
part at a time, which any of the reads in the
[guide](guide/08-reading-parts.md) does. The
[corpus](https://github.com/bijective-systems-org/gamut/tree/main/corpus)
holds hostile cases built to cross each limit, and the corpus check runs from
Python, Julia, MATLAB and Rust.

Below the limits, validating takes time in proportion to what a file
declares, so a small file that declares large datasets without storing
their values can keep `gamut validate` busy before it reports what is
wrong. To check values, such as label codes and missing results,
`gamut validate` reads every value of a dataset of up to 2²⁶ values
(about 67 million); in a larger one it checks the structure only, and
reports the dataset as unchecked (W11). The exceptions are a mesh's cells
and the coordinates of a point cloud whose `per` is `fixed`, read up to
2³¹ values to check them and the support id; more is reported as E26.

## What it does not protect against

The HDF5 library reads a file's own bookkeeping before any code of this
repository sees it, and a damaged or crafted file can make HDF5 itself
fault or spin.
[`tools/damaged_files.py`](https://github.com/bijective-systems-org/gamut/blob/main/tools/damaged_files.py)
measures this: it damages every valid file of the
[corpus](https://github.com/bijective-systems-org/gamut/tree/main/corpus)
140 ways (truncated, with single bits flipped, or with runs of bytes
zeroed, from a fixed seed), then validates each copy and makes every read
on it, each in a child process given 20 s and 1024 MiB.

Measured on 12 December 2026 with Gamut 2.3.3 and HDF5 2.2.0 linked in, on
the 2100 copies of the corpus's 15 valid files, with the core built with
a release's options and again under the address and undefined-behavior
sanitizers; both runs are kept in
[`bench/results/damaged_files.json`](https://github.com/bijective-systems-org/gamut/blob/main/bench/results/damaged_files.json).
In both runs no copy crashed (the sanitizers reported no error), every
read of every copy returned or was refused, and validation answered 2099
copies by rule and hung on one, inside HDF5, with HDF5 1.14.6 as with
2.2.0.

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
