# gamut-draft/2: coupled-study exchange (draft)

Status: experimental, opt-in (`GAMUT_EXPERIMENTAL_EXCHANGE`). The marker
`gamut-draft/2` is disposable. This is not the `gamut/1` format and will not
become it unchanged: a later draft may change any part of it, and no reader
of `gamut/1` opens these files, nor the other way round.

## 1. What a file holds

A study of zero or more rows (cases), each identified by an integer, with:

- **supports**: zero or more named, fixed point sets of zero or more sites.
  Each site has an integer site ID, unique within its support, and a 2D
  point. A support has a units string for its coordinates.
- **quantities**: zero or more named float64 arrays with a units string.
  A *scalar* quantity has one value per row (axes `[row]`); a *node*
  quantity has one value per row and site of one support (axes
  `[row, support]`, C order). With no rows, or on a support with no sites,
  a quantity holds no values.
- **correspondences**: zero or more named, explicit claims that site `a` of
  support `A` is the same site as site `b` of support `B`, given as one or
  more pairs of site IDs. Equal site IDs in two supports mean nothing by
  themselves: only a correspondence relates sites, and only within one
  file.
- **metadata** (all optional): a file ID, a revision, the direct parent
  revision this file derives from, a note, and a whole-file marking.

Nothing in the format gives a name a meaning; every name is the producer's.
Every value is present: the draft has no missing values.

## 2. In-memory model and validation

The core holds a study as `gamut_core::exchange::Study`
(`src/study.hpp`). One validation decides a study, applied before every
write and after every read, so a file that reads is one the writer could
have written.

### 2.1 Names

Supports, quantities and correspondences share one namespace with each
other and with `row`. A name is 1 to 128 bytes, a legal netCDF name in the
sense of `gamut/1` section 9.3, does not begin with `gamut_` (reserved for
layout), and is not `row`.

### 2.2 Values

- Row IDs: int64, nonnegative, unique. They are never converted to
  floating point; IDs above 2^53 round-trip exactly.
- Site IDs: int64, nonnegative, unique within their support.
- Points, quantity values: float64, finite, and not equal to
  9.969209968386869e+36 (`0x1.ep+122`).

netCDF tools read a value equal to the netCDF default fill value of its
type as missing. Nonnegative IDs never equal the int64 default
(-9223372036854775806), and the float64 default is refused, so no stored
value reads as missing.
- Units: 1 to 255 bytes, parsing by the units grammar of `gamut/1`
  section 13 (`1` for dimensionless).
- A node quantity names an existing support and holds rows x sites values;
  a scalar quantity holds one value per row.
- A correspondence names two different existing supports and holds 1 or
  more pairs; every ID exists in its support, and no ID appears twice on
  the same side (the claim is a partial one-to-one map).

### 2.3 Metadata

- `file_id`: 1 to 255 bytes of UTF-8.
- `revision`: int64 >= 1; needs `file_id`.
- `parent_revision`: int64, 1 <= parent < revision; needs `revision`. It
  names a revision of the same `file_id`.
- `note`, `marking`: 1 to 65496 bytes of UTF-8, the longest that HDF5
  1.14 writes and reopens as root attributes beside the others. An absent
  value is absent, never an empty string.

## 3. HDF5 layout

The file is HDF5 laid out as netCDF-4. Every object is a dataset linked
once, by a hard link, from the root group; there are no groups. All
dimensions live in the root, as one namespace.

| Object | Type and axes | Attributes |
|---|---|---|
| `/` | | `gamut_draft` = `"gamut-draft/2"`; optional `file_id`, `revision`, `parent_revision`, `note`, `marking` |
| `row` | int64 `[row]`, coordinate variable: the row IDs | |
| `S` (each support) | int64 `[S]`, coordinate variable: the site IDs | `gamut_kind` = `"support"` |
| `gamut_points_S` | float64 `[S, gamut_xy]` | `gamut_kind` = `"points"`, `units` (of the coordinates) |
| `Q` (scalar quantity) | float64 `[row]` | `gamut_kind` = `"scalar"`, `units` |
| `Q` (node quantity) | float64 `[row, S]` | `gamut_kind` = `"node"`, `units`, `gamut_support` = `"S"` |
| `C` (each correspondence) | int64 `[gamut_pairs_C, gamut_end]`: column 0 IDs in `A`, column 1 IDs in `B` | `gamut_kind` = `"correspondence"`, `gamut_from` = `"A"`, `gamut_to` = `"B"` |
| `gamut_xy` | dimension without variable, length 2; present when there is a support | |
| `gamut_end` | dimension without variable, length 2; present when there is a correspondence | |
| `gamut_pairs_C` | dimension without variable, length = pairs of `C` | |

- String attributes are scalar, fixed-length, UTF-8, NUL-padded; integer
  attributes are scalar little-endian int64. Values are little-endian
  int64 or IEEE float64, exactly; no other type is converted.
- A coordinate variable is a dimension scale whose `NAME` is its link name.
  A dimension without variable is a dimension scale whose `NAME` begins
  `This is a netCDF dimension but not a netCDF variable.`, as netCDF-C
  writes it.
- Every axis of every other dataset has exactly one dimension scale
  attached, and it is the one in the table, by object identity. A node
  quantity's second axis must be its declared support's scale: two
  supports of equal size are not interchangeable.
- Value datasets are contiguous, unfiltered, fixed in size, and keep their
  values in the file. A value dataset with one or more elements has its
  storage allocated (`H5Dget_space_status` gives allocated); HDF5 would
  read one never written as fill values. A contiguous dataset is allocated
  whole, so a region of an allocated one that was never written cannot be
  told from one written; the reader does not try.
- Allowed HDF5 and netCDF machinery attributes: `CLASS`, `NAME`,
  `REFERENCE_LIST`, `DIMENSION_LIST`, `_NCProperties`. Any other attribute,
  member, link kind or `gamut_kind` is unknown and refused.
- Supports, quantities and correspondences read back in byte order of
  their names; the writer takes them in any order.

## 4. Rules

A refusal carries one of these identifiers (or of section 6), the path of
what it refuses (`quantity/p`, `support/inlet`, `row`) and a message.

| Rule | Refused |
|---|---|
| X1 | not HDF5; no `gamut_draft` marker; a marker other than `gamut-draft/2` |
| X2 | unknown or unexpected content: attribute, member, group, link, `gamut_kind`, an object reached by more than one link, a missing required object |
| X3 | an illegal, reserved, too long or duplicate name; a reference to a name that does not exist |
| X4 | a dataset or attribute not of its exact type |
| X5 | a wrong rank or extent, a value array whose length does not match its axes, a resizable, chunked, filtered or external dataset, a nonempty value dataset whose storage is not allocated |
| X6 | a missing, extra, mislabeled or wrong dimension scale, including a quantity attached to another support than it declares |
| X7 | negative or duplicate row or site IDs; correspondence IDs absent from their support or repeated on one side; a correspondence of a support with itself or with no pairs |
| X8 | a nonfinite number, or one equal to the netCDF float64 default fill value |
| X9 | a missing units string, or one that does not parse |
| X10 | metadata outside section 2.3 |
| X11 | a count above the limits of section 5; a caller's string longer than 65536 bytes |

## 5. Limits of this prototype

A file is read whole into memory, so every count is checked before it
sizes a buffer. Names, units and metadata have the lengths of sections
2.1 to 2.3.

| Limit | Value |
|---|---|
| rows | 2^24 |
| sites per support | 2^24 |
| supports, correspondences | 64 each |
| quantities | 1024 |
| values per array | 2^28 |
| bytes read in total | 2^31 |
| root links | 4096 |
| attributes per object | 16 |

A file is written whole and read whole: there is no partial read, append
in place, compression or chunking, and the only interface is C. A new
revision is a new file (section 6). Every call that
reaches HDF5 holds the library's one HDF5 lock, shared with the `gamut_*`
calls of `gamut.h`. HDF5 itself can hang on a damaged file; as for
`gamut/1`, the defense is a process boundary.

## 6. Revisions

A revision adds rows to a study by writing a new file
(`gamut_exchange_create_revision`). It composes a **base**, an identified
study, and a **batch**, a study of the new rows built without an identity,
into revision `r` of the base's lineage. The draft keeps no log of
revisions: each file names its own revision and its direct parent, and
nothing more.

### 6.1 The revision

- Metadata: the base's `file_id`, note and marking; `revision` = `r`;
  `parent_revision` = the base's revision.
- Rows: the base's row IDs in their order, then the batch's in theirs.
  IDs are never renumbered, so a row keeps its ID through the lineage.
- Supports and correspondences: the base's, unchanged.
- Quantities: the base's values, then the batch's for its rows. A node
  quantity's batch values are taken by site ID into the base's site order.

A new row may hold exactly the values of an existing one: rows are told
apart by ID, never by value.

### 6.2 Rules

Each input is first a valid study (section 2), and so is the result.

| Rule | Refused |
|---|---|
| R1 | a base without `file_id` and `revision`; `r` not greater than the base's revision; a batch with an identity (`file_id`, and so any `revision` or `parent_revision`), even the base's own |
| R2 | a batch whose marking is not the base's (both absent, or byte for byte equal); a batch with a note, which the revision would drop |
| R3 | a support, quantity or correspondence in one input and not the other; a support with other units, a site ID missing or extra, or a site at another point; a quantity with other units, another association, or on another support; a correspondence between other supports, in the other direction, or with another set of pairs of site IDs |
| R4 | a batch with no rows; a batch row ID that is a row of the base |

The batch may list a support's sites, and a correspondence's pairs, in any
order: they are matched by site ID within each support, and pairs by their
two IDs. Supports of equal size are never matched by position. A duplicate
row or site ID within the batch is refused as it is built (X7).

### 6.3 Publication

Nothing is written unless the inputs compose. The limits of section 5 that
grow with the rows (rows, values per quantity, bytes in total) are decided
for the revision from the two inputs' counts before it is built, and a
revision over them is refused (X11) without sizing anything for it.

The revision is then written to a fresh name beside the path, read back and
compared with what was written, flushed, and given the path in one step
that fails when the path exists (a hard link; on Windows, a move that
replaces nothing, with write-through). An existing file is never replaced,
and until that step a failure leaves nothing at the path and removes the
staged file. The added row count is reported only after it, and never by a
failed call.

After it the revision is published, and the call succeeds: nothing after
the step can fail the call. On systems other than Windows the staged name is
then removed and the folder flushed; a staged name that cannot be removed (a
second name of the published file) or a folder that cannot be flushed is
reported, cut to the length of the error message, in the message of the
successful call, with no rule. Calling the same path again is refused as an
existing file, so a revision is never published twice.

"Flushed" means the file, and then the folder, were passed to `fsync`
(`FlushFileBuffers` and write-through on Windows) without an error. That
asks the system to write them to its storage; whether they survive a crash
or power loss depends on the system, the filesystem and the device, and the
draft promises nothing beyond it. Publishing needs a filesystem with hard
links on systems other than Windows. Neither input changes.
