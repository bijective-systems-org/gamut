# gamut/2 specification

A `gamut/2` file holds a study or a model contract. A prediction is a study
that identifies its model and query. Start with section 1 to identify the
file, then use section 2 to interpret its contents. Section 3 specifies
the on-disk layout.

This edition describes **version 3.1**. Its rules for file contents,
reading and writing refer to files with the 3.1 version marker, called
*marked files*. Start with section 1.2. For a file without a version
marker, follow [section 9](#9-unmarked-files-version-30) instead wherever
the rules differ. Such a file is *unmarked* and uses version 3.0.
The version marker is independent of the producer's distribution marking.

**Library behavior.** Gamut 3 implements two formats. New study calls
introduced in 3.1 write `gamut/2` by default. The earlier study calls
keep their original format. Opening a `gamut/1` file leaves it unchanged.

**Definitions taken from `gamut/1`.** Where this document cites `gamut/1`,
it means the [edition of SPEC.md in Gamut 3.0.0](https://github.com/bijective-systems-org/gamut/blob/7a4302dd977d25b466764755ae85910d801cc466/SPEC.md).
It uses that edition's name characters (section 9.3,
without its reserved root names), model data codec (section 12), units
grammar (section 13), cell types (section 15) and rules E1, E8, E18 and E26
(section 16). Later editions of that document do not change `gamut/2`.

**What is normative.** The file rules define which files are valid. Every
reader and writer follows them. They are sections 1 to 5, section 7, section
8.3 and rules P1, P5 and P7 as section 8.3 applies them, with section 9
governing unmarked files. Paragraphs on library calls are informative.
A reader also follows section 4.1, which says
what must have been checked before it returns a value. The join rules
at the start of section 6, sections 6.1, 6.2, 6.4, 8.1 and 8.2 and the
other P rules define the revision and prediction operations. They bind
any implementation of those operations and add no condition for a file
to be valid. Paragraphs that name C calls or describe
builders, and section 6.3, describe this library and are informative.

## 1. What a file holds

A study has zero or more rows (cases), each identified by an int64 row ID.
The following declarations describe the rows and their observations.

- **supports** give the sites for a field. A fixed support has the same
  sites and positions in every row. A moving support keeps the sites
  and selects their positions per row (section 2.9.1). A changing
  support selects the sites themselves (section 2.9). A position-field
  support takes the positions of its sites from fields of the study (section
  2.9.2). Each site has an int64 ID and a point of
  one, two or three coordinates. The coordinate count and unit
  belong to the support and apply to every instance, even in an empty
  catalog. Other supports can have different counts and units.
  Nothing says that two supports share a coordinate frame, or that
  coordinates are Cartesian: `x` and `y` can be a radius and a height. The
  producer states it in a description (section 2.1.2).
  Each kind can also declare cells (sections 2.9 and 2.10).
  A support can name the frame that its points are in and which of
  its coordinates they have (section 2.11.1).
- **mesh labels** give one signed ID or category per stored site or cell.
  They describe the geometry even when there are no rows.
- **axes**: zero or more named, fixed axes, independent of rows and
  supports (section 2.5). A *coordinate axis* is a numeric coordinate
  space: zero or more unique float64 coordinates in the producer's order,
  with one units string. A *label axis* is a labeled component space: zero
  or more unique names in the producer's order, without units. An
  *index axis* gives the number of ordered positions.
- **row labels** describe the cases. A label gives one category per
  row. A label axis instead names positions within each observation.
- **quantities**: zero or more named arrays, each with one element type
  and one units string. A *constant* has one value for the study and
  no dimensions. A *scalar* has axes `[row]`, one value per row. An
  *array* quantity has axes `[row, A1, ..., Ak]`, k >= 1, without a
  support. A *node* quantity has axes `[row, S, A1, ..., Ak]` where `S`
  lists the sites of one support. Section 2.9 gives the packed shape
  when sites can change. A *cell* quantity has axes
  `[row, cells(S), A1, ..., Ak]` on a fixed or moving support with cells (section
  2.10). Section 2.9 gives the packed cell shape for changing supports.
  Both allow k = 0. The *fixed axes* `A1` to `Ak` are distinct
  axes of the study in the producer's order. Values are in C order, the
  last axis fastest. With no rows, or an axis or support of extent 0, a
  row-dependent quantity holds no values and keeps its rank.
- **correspondences**: zero or more named, explicit claims that site `a` of
  support `A` is the same site as site `b` of support `B`, given as one or
  more pairs of site IDs. Equal site IDs in two supports mean nothing by
  themselves: only a correspondence relates sites, and only within one
  file. Each correspondence is a claim of its own. Two of them can pair the
  same site differently, as two ways to match two meshes do. A reader takes one
  by its name, and neither joins several nor follows them from support to
  support.
- **frames**: zero or more named coordinate frames. A support names
  one to say where its points are, and a quantity to say along which axis it
  is given (sections 2.11 and 2.5.5).
- **metadata** includes a `version_id` in every marked file (section 2.4.1). Depending
  on the kind of file, it can also include a `file_id`, a `revision`, its
  direct `parent_revision`, other version ids, a `note`, a whole-file
  `marking`, descriptive fields and keyed public notes (section 2.3).
- **attribution** (only in a prediction, section 8): the model and query the producer names as sources.

Nothing in the format gives a name a meaning; every name is the producer's.
A quantity value may be missing, with its reason (section 2.6); every other
number is present.

A `gamut/2` file holds a study or a model (section 7), never both. The root
attribute `gamut_content` tells them apart: absent in a study, `"model"` in
a model. A study read as a model, or a model read as a study, is refused
(M1).

### 1.1 Choosing a reader

Identification answers one question. Which reader matches the declarations
at the root? File names, suffixes and the library's default write format
play no part. A caller must check the subsequent open separately.

| Root marker | Declaration | Reader |
|---|---|---|
| `format = "gamut/1"` | `kind = "data"` or `"model"` | Original data or model reader |
| `format = "gamut/2"` | No `gamut_content`, a `row` dataset. A prediction also declares both sources and its operation bindings. | Study |
| `format = "gamut/2"` | `gamut_content = "model"`, a `row` dataset and a `gamut_operators` group | Model contract |

For `gamut/2`, after reading `format`, a reader checks the version marker
before judging anything else (section 1.2).

A root without `format` gives X1. So does a root with a `gamut_draft`
attribute, whether alone or beside `format`. Any other `format` value gives
X1 during identification. The original reader checks
the root format and reports a portion marking as on open. Identification
requires an original kind (E1). The `gamut/2` reader checks the root
attributes and root members. An unknown `gamut_content`, unexpected
attributes or incomplete prediction attribution give X2. The root members
`gamut_payload` and `gamut_payload_bytes` are refused in a model (M6)
or study (X2), even beside a valid layout. A model must declare its
identity (section 7). A `gamut/2` marking is metadata. The application
retrieves it from the opened file. A study can carry prediction attribution
(section 8).
Identification reads no quantity values, operator data or category tables.
It cannot establish that a file is valid or that a model can run.

### 1.2 Versions

Later releases may tighten the R and P checks on revision and prediction
operations without changing the meaning or validity of an existing file.
This permission does not extend to P1, P5 and P7 when section 8.3 applies
them to a prediction file.

`gamut/2` grows by numbered versions. A version has the number of the Gamut
release that introduced it. `format` stays `"gamut/2"` in all of them.

| Version | What it adds |
|---|---|
| 3.0 | Original layout, without a version marker (section 9). |
| 3.1 | Compressed and checksummed storage (section 3.2), revised limits (5.1), checking as a file is read (4.1), category tables (2.5.7), long names and descriptions (2.1.1, 2.1.2), the producer's order (2.1.3), version ids and origin (2.4.1), input roles on fields and declared results (2.5.1), categories that were set or found (2.5.2), uncertainties of inputs (2.5.4), the reason "not applicable" (2.6), rows without a geometry (2.9), supports whose positions are fields (2.9.2), frames (2.11, 2.5.5), reference values (2.5.8) and results files (6.4) |

Every version includes everything of the versions before it. Its meaning
never changes, and a bug-fix release never adds one.

**What a file does not say.** Where a file lacks a declaration that this
document lets it make, it says nothing on that point, unless this document
gives the absence a meaning: a quantity without a reason plane, for example, misses no
value. A reader reports the rest as not stated and assumes nothing. A later version that adds a declaration
gives its absence no meaning in the files that exist.

**The marker.** A file that uses anything added after 3.0 has exactly one
root attribute named `NEEDS_GAMUT_<major>.<minor>_OR_LATER`, for example
`NEEDS_GAMUT_3.1_OR_LATER`. The two numbers are decimal, have 1 to 4 digits
and no leading zero (`0` itself is allowed), and compare as numbers, major
first: 3.10 is later than 3.9. The name states the lowest version whose
readers understand the whole file. The value is text of 1 to 1024 bytes
(encoded as section 3 says) that tells a person why the version is needed.
A reader takes nothing else from the value, and escapes control characters
when it shows it.

From version 3.1 on, a reader of `gamut/2` takes these steps in order.

1. It reads `format`.
2. It lists the root attributes whose names begin with `NEEDS_GAMUT_`.
   With none, apply section 9 and skip the remaining marker checks.
3. More than one, or a name of any other form, needs a later version (V1).
4. A version later than those the reader implements needs a later version
   (V1).
5. A marker for 3.0 is invalid (X2). So is a marker for any unlisted
   version no later than the latest one the reader implements. The
   marker's own value must be valid (X4, X10).
6. It reads the file by the rules of the version named.

A reader reports from a file that needs a later version only its format,
the marker's name and the marker's text. It never reads such a file as an
earlier version, and never returns the part it recognizes.

An object, attribute, word or kind of storage that the file's version does
not define makes the file invalid (X2, X5).

The readers of Gamut 3.0.0 to 3.0.2 know no marker and refuse a marked file
as holding an attribute that is not defined. They usually name the marker.
They name something else when an earlier check of theirs refuses the
file first, for instance the limits on keyed notes.

**Compatibility.** Every Gamut 3.x release reads all versions of `gamut/2`
published up to that release, from 3.0 on, whoever wrote the file. Later
major releases go on reading each version for at least two years after the
last release that writes it. An older release can meet a newer file. It
then refuses the file, and from 3.1 on it names the version that reads it.

The edition of this document in Gamut 3.0.0 to 3.0.2 promised something
else: for two years, every `gamut/2` file that Gamut writes would open in
Gamut 3.0.0, and a change that its reader refuses would take a new `format`
value. Gamut 3.1 withdraws both. To write a file that
Gamut 3.0 opens, write an unmarked one.

This document defines validity and meaning. Any disagreement in the
library is an implementation error.

**Adding a version.** These rules bind whoever extends `gamut/2`.

- Each addition gets a new version in the table above. Versions are
  published in increasing order. A version that is not in the table is
  never written.
- Each addition is also declared by a name, a word or a kind of storage that
  a reader of any earlier version refuses at its Open step (section 4.1)
  without the marker. A copy that lost its marker is then still refused.
  A raised limit or a new code inside an array needs such a declaration too. Code 5 (section 2.6) has none of its
  own: an array of reasons in a marked file is stored in chunks, which a reader of 3.0 refuses (X5).
- The form of the marker never changes.
- A mistake in a published version is replaced by a new declaration in a
  later one.
- A writer names the lowest version that suffices for the content.
- Work in progress writes the marker `NEEDS_GAMUT_UNRELEASED`, which every
  released reader refuses.
- Somebody else's extension uses another value of `format`.

A `gamut/1` reader refuses a `gamut/2` file under its major-version rule
(E1). A `gamut/2` reader refuses a `gamut/1` file with X1. This format
defines no conversion from `gamut/1`. A converted file is a new artifact
with its own identity, valid or invalid by this document alone. The
library's migration tool documents its own mapping, which is not part of
the format.

## 2. In-memory model and validation

The same study rules apply to reading and writing. This library checks
a study before writing it. A reader may check a marked file in steps
as it reads it (section 4.1).

### 2.1 Names

Supports, axes, quantities, row and mesh labels and correspondences share a namespace with
each other and with `row`. A name is 1 to 128 bytes, uses the characters
that `gamut/1` section 9.3 allows, does not begin with `gamut_` (reserved
for layout), and is not `row`. The other root names that section reserves,
such as `mesh`, are legal here. A legal name never holds `/`, which joins
lists of names in one attribute (section 3).

Frames share this namespace. So does the name of a vector whose
components name a frame (section 2.5.5): no object has it.

### 2.1.1 Long names

A support, axis, quantity, constant, row or mesh label, correspondence or
frame can carry a long name for people, such as `L/D` or `Max. stress (von
Mises)`. It is UTF-8 text of 1 to 1024 bytes without control characters
(U+0000 to U+001F and U+007F to U+009F). It need not be unique.
Declarations and references always use names, never long names. A
reason plane and the other parts of an object carry none. An operation has
its `repr` instead (section 7.4).

### 2.1.2 Descriptions

The same objects can carry a description: UTF-8 text of 1 to 4096 bytes
without NUL that says what the object is. Units and names leave open what two
people can take to be opposite. Examples are how the axes of a frame lie on the
object and where its origin is (section 2.11), the positive direction of a flux,
relative to what a velocity was measured, gauge or absolute pressure, the scale
and sign of a mode shape,
whether a cell value is an average or a value at the center, and what a mean
or a standard deviation was taken over.

A reader shows the text and never interprets it. Two texts are the same when
their bytes are.

### 2.1.3 The producer's order

The same objects can state their place in the order in which the producer
lists the objects of their collection: supports, axes, quantities with the
constants among them, correspondences, row labels, mesh labels or frames. The place is
an int64, zero or more. A reader lists a collection by ascending place. Objects
of equal place, and after the others those without one, come in byte order of
their names.

A writer states a place only where the producer gave the order. A copy keeps
each place, or its absence. So does a revision. Give each new object the
next place after the others. Leave it without a place if any previous
object has none or the last place is the largest int64.
The objects of a prediction have the places of the contract. This library
numbers the objects of a study that it builds 0, 1, 2 and so on. The order of
the inputs of an operation is in its binding (section 7.4). Nothing else refers
to the order.

### 2.2 Values

- Row IDs: int64, nonnegative, unique. They are never converted to
  floating point; IDs above 2⁵³ round-trip exactly.
- Site IDs are nonnegative int64, unique within a fixed or moving support or within
  one instance of a changing support. A fixed support may have no sites.
- Points and axis coordinates use float64. A position field (section 2.9.2) is a
  quantity. A quantity uses float64,
  float32 or int64, even when empty. Every present floating-point value
  must be finite. Preserve the sign of zero and every bit of an integer.
- Reserve the netCDF default fill value in each type. This keeps ordinary
  readers from masking a measurement. Neither float type may contain
  `0x1.ep+122` and int64 may never contain -9223372036854775806.
  A missing float is NaN with a reason (section 2.6).
- Units: 1 to 255 bytes, parsing by the units grammar of `gamut/1`
  section 13 (`1` for dimensionless). Wherever units must agree, compare
  them byte for byte. For example, `m/s` and `m s-1` differ. Use separate
  quantities when a reader must check the units of individual entries.
  When writing an array whose entries have different units, such as
  design variables of length and angle, give it the units `mixed`, never
  `1`. Describe which units go with which entries. For a reader, `mixed`
  is an ordinary name in the grammar. The name alone establishes neither
  a mixture nor the units of any entry (section 9.1).
- A node or cell quantity names an existing support. Its fixed axes are
  existing axes, at most 8, none twice. It holds the product of all its
  extents (rows, sites or cells, fixed axes) as values. Sections 5.1 and
  9.3 bound the product of its nonzero extents for each version.
- A correspondence names two different fixed or moving supports and holds 1 or
  more pairs; every ID exists in its support, and no ID appears twice on
  the same side (the claim is a partial one-to-one map).

### 2.3 Metadata

- `file_id`: 1 to 255 bytes of UTF-8.
- `revision`: int64 >= 1; needs `file_id`.
- `parent_revision`: int64, 1 <= parent < revision; needs `revision`. It
  names a revision of the same `file_id`. A base without a `file_id`
  can acquire one for this operation (section 6.1).
- `title`, `source`, `license`, `references`: optional descriptive text
  supplied by the producer. Each present value holds 1 to 65496 bytes of
  UTF-8, or up to 65488 bytes for `references`. The longer attribute
  name uses eight more bytes of the HDF5 message. A source description
  implies no checked lineage.
- `note`, `marking`: 1 to 65496 bytes of UTF-8, the longest that HDF5
  1.14 writes and reopens as root attributes beside the others. An absent
  value is absent, never an empty string.

#### Keyed public notes

The producer may attach a set of public notes to a study or a model.
Each key identifies one value. Order has no significance. A key uses
the spelling rules of section 2.1 in a separate namespace where `row`
is also legal. A key such as `note`, `marking` or `source` has no effect
on the corresponding file attribute. No relationship, unit, permission
or operation follows from a note.

A value is UTF-8 text without NUL, int64 or float64. Empty text is a
value. Preserve spaces, the exact type and the sign of zero. Section
2.2 applies to numbers. A text value has at most 65504 − 8⌈(n + 1)/8⌉
bytes, where n is the byte length of its attribute name
`gamut_note_<key>`. Sections 5.1 and 9.3 bound the whole set for each version.

### 2.4 Identity

A `file_id` names a lineage, and with a revision a place in it, by the
producers' convention only. Two people can both write revision 7, and a
builder can be saved, changed and saved again under one revision. In marked
files the `version_id` (section 2.4.1) is what tells one content from another. The library refuses the collisions it can see
locally (an occupied path, the pairs it compares within one call, P1 and P5)
and keeps no registry, so it does not check global identity. Whoever declares an
identity on a new study or model is responsible for it.

A study read from a file is that file as it was when it was opened. This
library refuses to read values from it once it sees that the file was changed,
by its size and times. A program that changes a file and sets its old time
can hide that. Its handle is
read-only: the builders refuse it, with no rule, so it is not edited and
written again under the identity it was read with. It may be inspected,
written to a new file unchanged, and used as a revision's base or batch, a
query, or a model's layout. A study made empty and built stays changeable
until it is released.

An unchanged copy of a marked file is the same version and keeps its
`version_id` and the identity it has, or has not. In every other case this
library saves no study without an identity, because such a study could
not be the query of a prediction. A study without `file_id` gets a random
UUID when it is written, and one without `revision` gets revision 1. Every
file saved from the same builder gets the same. A results file (section 6.4)
that names its study in `computed_from_version_id` gets neither, and nor does
an unmarked file, since Gamut 3.0 takes no batch or layout that has an
identity. Another writer can leave them out.

### 2.4.1 Version ids and origin

Two people can both extend revision 6 and call the result
revision 7. Version ids tell such files apart. Each is a UUID in its
canonical form: 32 lower-case hexadecimal digits in groups of 8, 4, 4, 4
and 12 joined by hyphens, not all zero.

- `version_id` stands in every marked file. A writer makes a new random one
  (version 4 of RFC 9562) for each new version of a study, model or
  prediction. An unchanged copy keeps it, including a copy with different
  compression. Saving an unchanged study builder again also keeps it.
  Results computed from a copy belong to the original. **A program that
  changes a marked file in place gives it a new id.** No reader can tell that
  it did not, and a copy or a repack of the file then keeps the id of the
  content it had. `gamut repack` makes a new id for a file whose storage is not
  that of section 3.2, because another program saved it. The version id
  is distinct from the identity of the study. A marked study has a
  version id even without a `file_id`. An unmarked file has none.
- `created` is the time at which the version with that id was made, in UTC,
  as `YYYY-MM-DDThh:mm:ssZ`, a date of the Gregorian calendar and a time from
  00:00:00 to 23:59:59. It goes with `version_id`, and an unchanged copy
  keeps it.
- `written_with` names the library that wrote the file, with its version, in 1 to
  1024 bytes, such as `Gamut 3.1.0`. A copy names the library that made the
  copy.
- `ancestor_version_ids` stands in a revision whose base has a `version_id`:
  1 to 1024 different version ids joined by `/`, the base's first, then
  those of the base's own list. A revision keeps every row, input and
  geometry of its ancestors (section 6), so results computed from any of
  them still belong to its rows (section 6.4). It needs `parent_revision`.
  The list can be incomplete at its end: an unmarked version has no id, and
  a writer drops the oldest beyond 1024. What an operation must
  keep to write it stands below.
- `ancestor_row_counts` stands with it, one count for each of its ids, in
  decimal digits without a leading zero (a version without rows has `0`), joined
  by `/`. It is the number of rows that version had. Rows are added after those
  present, so these are the first rows of the file. The first count is at most
  the number of rows of the file, and each other at most the one before it.
- `added_version_ids` stands in a revision that rows or results of other files
  went into: 1 to 1024 different version ids joined by `/`, the last file
  first. It names each such file, the versions that one grew from and the
  files that had gone into it. An id in `ancestor_version_ids` does not stand
  here too. It needs `parent_revision`. The list can be incomplete: a study
  that was never saved has no id, and a writer drops the oldest beyond 1024. The
  files themselves say which rows and values came from them.
- `computed_from_version_id` stands only in a results file (section 6.4)
  and names the study its results were computed from. The file then has no
  `file_id`.
- `trained_on_version_ids` stands only in a model: 1 to 1024 different
  version ids of the studies it was trained on, joined by `/`. The producer
  gives them.
- `derived_from_version_ids` stands only in a study: 1 to 1024 different
  version ids of files that it was made from, joined by `/`. An example is a study of runs
  at several Mach numbers that took its shapes from a study with one row per shape. Others
  are a corrected study and one that another program saved. It
  promises nothing about rows, so results for the one file
  fit the other only where a caller states it (section 6.4). A revision
  keeps the base's list, followed by the batch's ids that are absent
  from the base, in batch order. Keep the first 1024.
- `gamut_model_version_id` and `gamut_query_version_id` stand only in a
  prediction (section 8.3), each when that source has a `version_id`.

**What the two lists of a revision promise.** Each version in
`ancestor_version_ids` or `added_version_ids` has its rows here, as far as they were
taken over, under the same row IDs and with the same values, inputs, constants, geometry
and row labels. The objects have the same names and units. Three things may differ. A status
label can be changed when results are added. The bounds of an input can be
wider. And where one version misses a value, another can have the value, or another reason why it is
missing (section 6.4). Results that were added can also have brought frames and constants that
the version lacks. The lists do not say which file declared a quantity to be
a result or a category to be an input or a result. A revision that adds rows
can take such a declaration from either file (section 6.1).
An operation that changes, removes or renumbers anything else writes
neither list. So does `gamut repack` for a file that gets a new id: it names the
id that the file had in `derived_from_version_ids`, and reports that. A corrected
study can take a later revision of the same `file_id`, name its
`parent_revision`, and name the version that it corrects in `derived_from_version_ids`.
Without the lists it promises nothing about what was kept.

Only `version_id` is required in a marked file. Which attributes about
identity and origin a file can have depends on its kind:

| Attribute | Study | Results file | Model | Prediction |
|---|---|---|---|---|
| `version_id` | required | required | required | required |
| `created`, `written_with` | optional | optional | optional | optional |
| `file_id`, `revision` | optional | no | required | required |
| `parent_revision` | optional | no | optional | no |
| `ancestor_version_ids` with `ancestor_row_counts`, `added_version_ids` | with `parent_revision` | no | no | no |
| `computed_from_version_id` | no | required | no | no |
| `trained_on_version_ids` | no | no | optional | no |
| `derived_from_version_ids` | optional | no | no | no |
| `gamut_model_version_id`, `gamut_query_version_id` | no | no | no | where the source has one |

These are the producer's record. A reader checks their form, which is the
spelling above and not the version or variant that a UUID encodes, and what
they need beside them (X10): `ancestor_version_ids` a `parent_revision` and
`ancestor_row_counts`, `added_version_ids` a `parent_revision`, and
`computed_from_version_id` a study without `file_id` and
`derived_from_version_ids`. None of them names the
file itself, and the model and the query of a prediction have different ids. In a kind of file that
does not have one it is an unknown attribute (X2). Only the operations of sections 6 and 8 compare them.

### 2.5 Fixed axes

An axis is one named space of positions, numbered from 0 in the
producer's order. It means what its kind and positions say, never what its
length suggests: two axes of the same length are different axes, and an
axis of length 1 is still an axis.

- An index axis has zero or more ordered positions numbered from zero.
  Use it for an array whose producer gives only a length. It carries
  neither coordinates nor labels, and has no units. A position is an order
  within its row. It does not promise that position 2 is the same thing in
  another row: the second mode of one design can be the third of another.
- A coordinate axis has zero or more coordinates, float64 as section 2.2,
  unique (0 and -0 are equal), and units as section 2.2.
- A label axis has unique labels and no units. Inline labels number
  0 to 256. Each is 1 to 64 bytes and a legal name under section 2.1
  (it may begin `gamut_` or be `row` because a label names no object).
  A category table can hold the labels instead, with the limits on
  number and spelling of section 2.5.7.

A quantity's axes are identified by name; it cannot use one axis twice,
so two occurrences of the same space (a matrix over one component set, for
instance) need two axes. Any number of quantities share an axis, and an
axis no quantity uses is allowed.

### 2.5.1 Inputs

A producer can give a complete row quantity one input role. Use `design`
for what is built, `time` for the time of an observation and `condition`
for everything else that was set for the run or that it was found under.
This includes how the design was operated, computed or measured, such as
a mesh size, a tolerance or a seed. Older studies, including those repacked
from 3.0, can record these under `design` or leave the role out.

An input need not be something a model was fitted on. Time is the time
within a run, one value per row. A date is a condition or a label.
The two other input roles allow a scalar, an array or a node or cell
field, such as a heat flux given to a solver. Constants take no role.
Declaring a role never selects a row for training.

An input with a role can have a lower and an upper bound in its own units.
Give both as float64 values meeting section 2.2 with lower ≤ upper, or
neither. For an array the bounds apply to each entry. They describe the
producer's domain. A reader returns observations outside that domain
unchanged. A revision can widen them (section 6.1).

In a study without prediction attribution, a quantity with one of these roles is
an input. The producer can also give a row quantity or field the role
`result`: it is an outcome of the observation, computed or measured. A condition
that was measured, such as the Mach number of a wind tunnel, is an input. A declared
result has no bounds and no run group.

**A quantity without a role is one whose producer did not say.** It can
be an input all the same, such as an angle of attack that nobody declared.
The rules of this
document treat it as they treat a declared result. A contract never binds a
declared result as an input. A query's declared result can be one (section 8.1). This classification decides only
which declarations a quantity may carry. A result may have a reason plane
(section 2.6), a relationship (section 2.5.4) and a precision declaration
(section 2.5.6). An input has none of these. Another quantity can state
its uncertainty (section 2.5.4). The classification says
nothing about how a model uses the quantity.

In a model contract and in a prediction, the operation bindings alone
decide which quantities are inputs and which are results (sections 7.4
and 8.3). A field that an operation takes is an input there. A row input
in a contract or prediction has its role and bounds. A field input has
both or neither.

### 2.5.2 Row labels and groups

Each row label has a name, a role and an ordered dictionary. Every row
has a code, the zero-based position of its entry in the dictionary.
Keep the order, including unused entries. An empty study still declares
the dictionary. A row label has no units. An inline dictionary holds
1 to 256 distinct entries with the same name and length rules as an
inline label axis. A category table can hold the dictionary instead,
with the limits on number and spelling of section 2.5.7.

| Role | What the producer declares |
|---|---|
| `group` | Observations that belong together, such as steps in one run |
| `categorical` | A category such as the solver or operating mode |
| `design` | A category that varies in the design, such as a planform |
| `condition` | A category that was set for the run, such as the turbulence model |
| `split` | Membership in a partition such as a training or test set |
| `status` | The state of an observation, such as converged or failed |
| `result` | A category that was found and not set, such as a flow regime |

The role `categorical` does not say whether the category was set or found. The
roles `design` and `condition` say that it was set, `result` that it was found.

A study may have at most one status label. It may name a group label
in `generalisation_group` to identify the groups intended to be held out
together. A time input may name a group label in `gamut_run_group`.
The rows of a run need not be adjacent. The two group references may
differ. A split or status is a producer declaration. The library neither
assigns a partition nor filters the rows, and it does not compare a split with
the generalization group. The words of a status are the producer's, and its
description (section 2.1.2) can say what they judge, such as the mesh or the flow solution. This
document recommends `converged` for a row that can be used, the word that
`gamut/1` gives this meaning.

Rows of one run can have the same time, as before and after a restart. They are
separate observations. The format does not say which came first. A time
input without `gamut_run_group` does not say which rows are one run.

### 2.5.3 Study constants

A constant holds exactly one value even in a study with no rows. Its
rank is zero. It has units and a numeric type, with no support, fixed
axis, input role, bounds, relation or missing value. Use its typed value
directly. A request for a row block of a constant is invalid. It can be
a component along a direction of a frame (section 2.5.5), such as a coordinate
of a hinge, and have reference values (section 2.5.8).

### 2.5.4 Relationships between results

A result (section 2.5.1) may describe another result by name in
`gamut_of`. In a model contract or a prediction, both must be bound as
results (section 7.4). The two results must be
distinct and have the same association, support and ordered axis names.
The target must have no relation of its own. Resolve names against the
whole study, regardless of declaration order. Use exactly one form.

A standard deviation or a quantile may also describe an input
of a study, such as a measured Mach number.

- For a standard deviation, set `gamut_statistic` to `std`. Every
  present value must be nonnegative. For a
  quantile, set it to `quantile` and supply `gamut_q`, a probability
  strictly between 0 and 1. Only quantiles carry this attribute.
  Both statistics require the same units string as their target.
  Either may give a `gamut_method` of 1 to 1024 UTF-8 bytes with no NUL,
  CR or LF.
  A `std` is one standard deviation. Divide an expanded uncertainty, such as
  one with 95% coverage, by its coverage factor first. It is a difference
  of two values: a conversion of its units applies the absolute value of the factor and
  never the offset, so 0.5 `degC` is 0.5 K. A conversion with a negative factor turns
  a quantile of probability q into one of 1 − q. A method that takes the lower of two
  neighboring values then becomes one that takes the higher, and its text has to say so.
- For a partial derivative, set `gamut_with_respect_to` to the name
  of an input with shape `[row]`. The producer supplies the derivative's
  units. No statistic, probability or method accompanies it. The declaration does not say what was
  held fixed, such as the lift or the angle of attack, so the derivative's
  description (section 2.1.2) has to.

Two relationships of one target can say the same of themselves, such
as two standard deviations without a method. The file then does not say how they
differ, and a reader reports that. A writer should give each its method, and
this library does not declare a second one that says the same as a first.
This applies when adding results too (R3). A reader accepts existing files
with such pairs and reports the first pair it finds.

A quantity that describes a component along a direction of a frame (section 2.5.5) is the
statistic or the derivative of that component, in the direction that the component has. It can
leave out its component, or state one that is along the same direction of the same frame, with the name of a vector of its
own or none. A component without a frame is along that of its support, as always. Others are refused (X2), as is a frame where the target is in none. A standard deviation is not
turned like a vector: a program that writes vectors in another frame leaves out those that describe
others.

The declaration does not say what the statistic was taken over, such
as repeated runs, the noise of a sensor or the uncertainty of a fitted mean. The
method or the description (section 2.1.2) says it. Quantiles are the
producer's claims: a reader does not check that a higher probability has
the higher value.

The declaration records what the result describes. The reader checks
names, shapes and declarations. It never estimates the statistic,
differentiates values or infers a relationship from a name.

### 2.5.5 Vector components

A component is a quantity with a declared direction. For example, a
solver's `u` and `v` can name the same vector `velocity` and the directions
`x` and `y`. An axis with labels `x` and `y` does not declare a vector. Read
the declarations regardless of column names and storage order.

- Without a `gamut_frame` on the quantity, only a node or cell field
  can be a component. Give both `gamut_vector` and `gamut_component`, or
  omit both. The direction must be a coordinate of the support. For a
  support without named coordinates, use `x`, `y` or `z` for its first,
  second or third coordinate, respectively.
- A vector name follows section 2.1. It groups quantities within the
  study and does not refer to another object. A vector may have just
  one component. Fields of one vector have the same support and
  association with sites or cells.
- Each quantity retains its own numeric type, missing reasons and
  relationship. An uncertainty about `v` describes that quantity. It
  does not inherit the vector declaration. In a contract, bind each
  component of a field by its quantity name (section 7.4).

A quantity can name a frame (section 2.11) and with it its component:
`x`, `y`, `z`, `r` or `theta`, or one of these after a minus sign. Its values
are the amounts along that direction of that frame, or with `-` along the
opposite one. Lift in a frame with z down is along `-z`.

- With a frame, any quantity can be a component: a constant, a scalar or
  an array too. These are never along `r` or `theta`, which have no direction
  without a place (X3).
- With a frame, `gamut_vector` may be absent. The quantity is then one
  component by itself, such as a drag coefficient along x of the wind frame.
  A frame without a component is refused (X2).
- A field that is a component and names no frame is along a coordinate of
  its support, and its component is the name of that coordinate. Where the
  support names a frame (section 2.11.1), the names are those of its
  coordinates there, `r` among them, and the field is along that frame.
- The components of one vector are all constants, all row quantities or
  all fields of one support. They have the same ordered list of fixed
  axes and the same units. They name the same frame, or none, and have the
  same reference values (section 2.5.8). They are along different axes, where `x`
  and `-x` are the same axis (X2). With `r` and `theta` goes only the cylindrical
  axis of the frame. Three moment coefficients that were divided by
  different lengths are not one vector: each is a component by itself.
- The components of a vector have one order, `r`, `theta`, `x`, `y`, `z`,
  whatever their signs. A reader that returns the vector as one array uses it.
  Each component is an object of its own, so a file holds no other order.
- The components of a position vector (section 2.9.2) name no frame (X2).
  They are in that of the support.

When a quantity or its support places a component in a frame, the component
of a force, moment, angular velocity or vorticity is that of the physical
vector along the direction it names. A moment is r × F, by the right-hand
rule. Give the direction in which the quantity is positive. For example,
a rolling moment positive with the starboard wing down is along `-x` in
a frame with x aft.

Without a frame, a field component identifies a coordinate of its support.
It makes no claim about the handedness of the axes or the sign convention
for a moment. Repacking an unmarked file does not supply a frame or a sign
convention.

An absent direction says nothing about its value. A missing reading
of a declared component follows section 2.6. The format performs no
coordinate transformation or vector arithmetic.

### 2.5.6 Declared precision

A floating result may carry `gamut_round_bits`, the producer's statement
of how many explicit fraction bits it kept with BitRound. Use 1 to 22 for
float32 or 1 to 51 for float64. The count applies to the whole quantity.
It is independent of any declaration on a related result or another
vector component. Absence makes no claim.

The declaration never changes a value. Readers check the type and count
without trying to infer precision or accuracy from the samples. Writers
preserve the supplied values, including any extra bits. Inputs and
constants cannot carry the declaration (X2). Neither can any quantity in a
model contract (M6) or a prediction (P7).

### 2.5.7 Category tables

Names such as `k-omega SST`, `Müller` or `L/D` and lists of more
than 256 entries do not fit the form above. A row label, a mesh label or a
label axis can keep its categories in a table of the file instead. The two
forms mean the same: an ordered list whose positions are the codes. One
label uses one form.

- An entry is UTF-8 text of 1 to 4096 bytes without control characters
  (section 2.1.1). Spaces count.
- No two entries have the same bytes. Entries are compared byte for byte,
  without Unicode normalization.
- A row or mesh label has at least one entry. A label axis with no
  positions has no table. It uses the empty list of the other form.

The position of a dictionary entry determines its code, whichever form
holds the dictionary. Compare label axes in order. When joining studies
or preparing a model request, match categories by name and translate
codes as sections 6 and 8 specify.

### 2.5.8 Reference values

A quantity can name what it was made with, such as the area and the dynamic
pressure that a force was divided by. Each entry has a word and a name.
The word follows section 2.1. It is one of the eight words below or begins
with `own_` followed by at least one character (X3). The prefix counts
toward the 128-byte limit. A producer defines the meaning of its own words,
such as `own_span`. Readers preserve the whole word, including the prefix.

| Word | The value that was used |
|---|---|
| `area`, `length` | the area or the length that a coefficient was divided by |
| `dynamic_pressure` | the dynamic pressure that it was divided by |
| `density`, `speed`, `pressure`, `temperature` | those of the reference state |
| `moment_center` | the point that a moment is about: a position in the frame that it names |

The name is that of a constant, of a quantity `[row]` or of a vector whose
components are such. A name that is both a quantity and a vector is the quantity. Those of a constant are constants. No quantity names
itself or the vector that it is a component of (X3). Two can name each other.

An entry says which value was used. It gives no formula, and a reader derives
none.

In C, `gamut_exchange_set_reference_values` gives a quantity or a whole vector
its entries, and `gamut_exchange_reference_value` reads one.

### 2.6 Missing values

A float32 or float64 result may miss values. An int64 quantity must be
complete and has no reason plane. An optional *reason plane* holds one
uint8 code per floating-point value, on exactly the
quantity's dimensions in the same order, so code k qualifies value k:

| Code | Meaning |
|---|---|
| 0 | present |
| 1 | not observed |
| 2 | failed |
| 3 | withheld |
| 4 | missing, cause unspecified |
| 5 | not applicable |

- No plane means that every value the quantity has is present. In a row whose instance has no sites
  it has none (section 2.9). A plane holds at least one
  nonzero code: an all-present quantity has one form, without a plane, so
  the reader refuses both an empty plane and one containing only zeros
  (X12). A builder given only zeros omits the plane. In a marked file a plane
  of zeros is found when the whole file is validated (section 4.1).
- The plane is the one authority on which values are missing. A present
  value is as section 2.2 says (X8); a missing value is NaN, of any payload
  (X12); an infinity is never valid. A NaN with code 0, or with no plane,
  is refused, never read as missing (X8); a nonzero code beside a number is
  refused (X12). Values and reasons that disagree are refused, so neither
  is silently dropped.
- Any other code, including 255 (netCDF's default fill value for ubyte),
  is refused (X12).
- Code 2 says that the value was tried and that no usable one came out. One that came out and was
  discarded as wrong is such a value too. Code 3 says that there is a good value, and that the producer
  does not give it.
- Code 1 says that no value was observed. It does not say that there was
  something to observe. A writer gives it to the places that pad a short history to a common
  length, since the run could have gone on. One row per step avoids them. Where the thing itself is
  gone, such as an element that was deleted, the code is 5.
- Code 5 says that the run has nothing there that could have a value,
  such as the hinge moment of a flap on a wing that has none, or the force in a bolt of a design
  without bolts. It is a statement about the run, so it contradicts a value and code 3, which
  says that there is one (R6).
- Use 4 when the value is known to be missing and its cause is unknown.
  A row status describes the run as a whole. It cannot supply the cause
  of an individual missing value. The format defines no conversion,
  substitution or policy for missing values.

In C, a read that includes
missing values requires a reason buffer. Choose the native buffer type
with `gamut_exchange_quantity_dtype`. A request for another type fails
before writing to the buffer. Use `gamut_exchange_quantity_typed_values`
for a constant, a whole row quantity or a whole node field on a fixed
or moving support. Use a block read (section 2.7) for cell fields, changing
supports and selections.

### 2.7 Reading blocks

Read the dimension roles with `gamut_exchange_quantity_dimension`
before choosing a block call. The calls copy from a study in memory or
read from the open file. Section 4.1 says what a read from the file has
checked.

| Quantity | Call | Support argument |
|---|---|---|
| Row or node on a fixed or moving support | `gamut_exchange_typed_block` | NULL |
| Changing node | `gamut_exchange_typed_block` | Expected support name |
| Changing cell | `gamut_exchange_changing_cell_block` | Expected support name |
| Cell on a fixed or moving support | `gamut_exchange_cell_block` | Expected support name |

The float64 calls `gamut_exchange_quantity_block` for rows and dense
node fields and `gamut_exchange_changing_block` for changing nodes follow
the same selection rules.

- Rows are selected by exact row ID, in the caller's order, each once; an
  ID the study does not hold, or one given twice, is refused. Rows are
  never selected by position, and an empty list selects no rows.
- A block takes whole rows of a changing support (section 2.9). Its
  sample dimension cannot take a span. A fixed axis or the site or cell dimension
  of a fixed or moving support, identified by name, can be restricted to the positions
  `[start, start + count)`, `0 <= start <= start + count <= extent`, or is
  taken whole when no span names it. A span of the rows, of a dimension
  the quantity lacks, or a second span of one dimension is refused. Spans
  may be supplied in any order. Their names identify the dimensions.
- Positions follow the producer's order (section 2.5). To select a
  frequency or component, read its coordinates or labels and pass the
  corresponding position.
- The block has the quantity's rank and dimension order, its extents those
  selected, possibly 1 or 0. Its values and their reason codes are those of
  the quantity at the selected positions, in C order; values are read
  without codes only when the block misses none (section 2.6).
- A refused selection or an output too small for the block writes no output.
  A read from the file that fails leaves the values and reason codes as they
  were or without any value: NaN, or netCDF's default fill value for int64,
  each with code 4. The shape can be read alone to size the outputs.
- On a changing support the same site ID can be another place in every
  instance. A selection by site or cell ID across rows is refused when an
  instance it reads lacks the ID, and reports the instance of each row.

### 2.8 Supplying a quantity in parts

Use `gamut_exchange_add_typed_quantity` for a whole row or node quantity.
A support name always declares a node field in this call. Supply a
cell field whole with `gamut_exchange_add_cell_quantity` (section 2.10).

A row or node quantity of float64 values can be supplied in consecutive
blocks as below. The core holds
the result in memory and publishes the same file layout as a single array
write. A quantity of any element type
or association, and the instances of a moving or changing support, are supplied
in parts with the calls of `gamut/study.h` (`gamut_writer_begin_quantity` and
`gamut_writer_begin_mesh`), which take such a study too (`gamut_writer_of`). A study
that is created with those calls and its rows (`gamut_writer_rows`) puts the blocks into its
file instead and can be larger than memory.

1. `gamut_exchange_begin_quantity` checks the name, units, support, axes
   and shape, then returns the number of values required. The limits of
   section 5.1 or 9.3, according to the version, include those values (X11).
2. `gamut_exchange_write_values` supplies `[first, first + n)` in C order.
   A block may cross row or site boundaries. It starts at the number of
   values already accepted and contains at least one value. Gaps, overlaps
   and empty blocks are call errors. Writing past the end or giving a
   reason count other than 0 or `n` fails with X5.
3. Each value and reason must agree (X8, X12). A block without reasons
   declares every value present. The first missing value requires a
   reason plane for the whole quantity, including earlier blocks.
   The core checks the limits again before allocating it (X11).
4. `gamut_exchange_finish_quantity` adds the quantity only when the number
   of values supplied equals the declared count. A short write fails
   with X5. An empty quantity needs no blocks.

The builder accepts one pending quantity at a time. Until it finishes,
the only permitted operations are writing a block, finishing, discarding
the pending quantity (`gamut_exchange_discard_quantity`) or releasing
the builder. A rejected block leaves the previous values, reasons and
next position intact. Correct it and retry at the same position. A write to
the new file that fails, as on a full disk, ends the pending quantity or
support: discard it, make room and supply it again from its start. What the
study had before stays.

### 2.9 Changing supports

One observation can combine fields on different point sets. Each
changing support has a catalog of **instances**. An instance is one
ordered set of sites and any cells that connect them. A row selects
one instance per changing support. Node fields share the instance's
site order within the row. Cell fields share its cell order.

Four int64 vectors describe the layout of sites.

| Vector | Length | Meaning |
|---|---:|---|
| Instance IDs | M | Unique nonnegative IDs in this support, in catalog order |
| Geometry offsets | M + 1 | Boundaries in the concatenated site ID and point arrays |
| Selectors | N | Catalog positions for the N rows, zero based |
| Row offsets | N + 1 | Boundaries in the samples of every node field on this support |

Both offset vectors start at zero and count sites. Instance `i` contains
the sites from `geometry[i]` up to but excluding `geometry[i + 1]`.
The final geometry offset equals the stored site count. An instance
without sites must say why (see *Instances without sites* below).
Catalogs can contain unused instances. Only a study without rows can
have an empty catalog.

Every selector must index the catalog. For row `r`, let `i = selector[r]`.
The builder derives each row offset from the preceding one. The reader
checks the following equality for **every row**, including repeated uses
of one instance.

```text
offsets[r + 1] - offsets[r] = geometry[i + 1] - geometry[i]
```

For example, both fields below have seven samples. The third row reuses
the geometry of the first row and carries its own measurements.

| Support | Geometry offsets | Selectors | Row offsets |
|---|---|---|---|
| Wall | 0, 2, 5 | 0, 1, 0 | 0, 2, 5, 7 |
| Probes | 0, 3, 4 | 0, 1, 0 | 0, 3, 4, 7 |

A node field and its reasons have packed shape `[samples, A1, ..., Ak]`.
The first extent is the final row offset. The remaining axes are fixed.
Row `r` occupies samples `[offsets[r], offsets[r + 1])` in its instance's
site order. A block packs the selected rows in request order. Its offsets
start again at zero. An empty request returns zero samples and retains
the trailing axes. A span on a trailing axis leaves the offsets unchanged.

A selector is a position. The **instance ID** identifies the geometry.
A site ID has meaning within that instance alone. To verify an expected
geometry, check the instance ID and any required points. A different
instance of the same length can meet every structural rule.

The C builder sets the rows before adding any moving or changing support
and keeps those rows thereafter. Use `gamut_exchange_support_info` to
identify the kind before requesting positions. For a changing support, read the
instances and their sites with `gamut_exchange_support_catalog`.
A node quantity on a changing support always reports
`GAMUT_EXCHANGE_SAMPLE_DIMENSION` first, even for equal lengths.
Read it with `gamut_exchange_typed_block`. Give the field, expected
support name and ordered row IDs. The core checks the association and
uses the same selection for the values, reasons, instance IDs and row
offsets. Supply space for one instance ID per requested row and one
more offset than rows when copying values or reasons. An empty request
has a single offset of zero. The last offset equals the first extent
in samples. As for a dense block, the caller may ask for sizes alone.

The dense block and whole-value calls refuse fields on changing supports.
Use `gamut_exchange_support_selection` to inspect geometry independently,
including a support with no fields. For a field, always use the offsets
returned with its values.

#### Instances without sites

An instance can have no sites, and then no cells. A row that selects it has no geometry on this support,
as where its mesher failed. An optional array holds one reason code of
section 2.6 per instance: 0 for an instance with sites, and otherwise why it has none
(X12). Without the array every instance has a site, and one with zeros alone is refused, as a
reason plane is. The fields on the support have no values in such a row, and nothing
beside the code says why. A support whose instances all lack sites still declares its
coordinate count and units. The count and the presence of cells then say nothing about the shapes that are
missing.

#### Cells that change with the instance

A changing support may name a group as in section 2.9.1. Every instance
ID, used or not, is then a code in its dictionary, and the selected
instance ID equals the row's code in every row (X13). The group
selects the entire geometry, including any cells. Use
`gamut_exchange_add_changing_support_with_group` to name it and
`gamut_exchange_support_group` to read the link.

If the support declares cells, partition them by instance. Each cell
ID is a nonnegative int64, unique in its own instance. Each site ID in its ordered list of
corners must be present in that same instance. No pair of instances
is related by ID, even if all their cells and positions agree.

| Offsets | Length | What each interval contains |
|---|---:|---|
| Cell geometry | M + 1 | Stored cells of one catalog instance |
| Cell connectivity | Stored cells + 1 | Ordered local site IDs of one cell |
| Cell samples | N + 1 | Measurements in one row, in that instance's cell order |

Each vector starts at zero, never decreases and ends at the total
count of the items it indexes. A cell uses the type and arity rules of
section 2.10. Any instance can have no cells, so a declaration over a
nonempty catalog may store no cell at all. An empty catalog with
a cell declaration retains the geometry and connectivity boundaries
`[0]`. A point set omits the entire declaration.

For row `r` selecting instance `i`, the difference between consecutive
cell sample offsets equals `cell_geometry[i + 1] - cell_geometry[i]`.
The builder derives those offsets. The reader checks every one. The
last offset counts the cell samples of the whole study. A cell quantity
and its optional reasons have shape `[cell_samples, A1, ..., Ak]`.

Use `gamut_exchange_set_changing_cells` to supply a catalog. Query
`gamut_exchange_changing_cell_info` for presence, stored cells,
references and sampled cells. Read the catalog and its boundaries with
`gamut_exchange_changing_cells`. Supply measurements with
`gamut_exchange_add_cell_quantity`. The first dimension has role
`GAMUT_EXCHANGE_CELL_SAMPLE_DIMENSION`. Read whole rows with
`gamut_exchange_changing_cell_block`. It returns instance IDs and
offsets in the caller's row order, including equal consecutive offsets
for an empty interval. A node block cannot read a cell field, even
when row lengths agree.

### 2.9.1 Moving supports

A moving support has one ordered set of N sites, N ≥ 1. A site ID
identifies the same site across all rows: the same place in the mesh, which need not be the
same piece of material. Cells, mesh labels and
correspondence pairs apply to every instance. The catalog contains
absolute positions in a single unit and coordinate width D.

| Array | Type | Shape |
|---|---|---|
| Site IDs | int64 | [N] |
| Instance IDs | int64 | [M] |
| Positions | float64 | [M, N, D] |
| Selectors | int64 | [rows] |

Instance IDs are unique and nonnegative within this support. Row r
uses the positions at catalog index `selectors[r]`, in [0, M). A
selector is always an index, even if IDs happen to be consecutive.
Catalog order is independent of row order. A catalog can contain
unused instances. M may be zero only when there are no rows.
Equal coordinates imply no relationship.

An optional `gamut_group` names a row label of role `group`. When
present, each instance ID must be a code in its dictionary and
`instance_ids[selectors[r]]` must equal that label's code at row r.
A category absent from the rows needs no instance. This link has no
effect on the run or generalization group.

Fields use the dense shapes of a fixed support. Rows that select the
same positions have independent values and reasons. A site span
selects the same sites for every row. There are no geometry or row
offsets. In C, add a group label before calling
`gamut_exchange_add_moving_support` if it will be named. Read the
catalog with `gamut_exchange_moving_support`. The fixed and changing
geometry calls both refuse this kind.

### 2.9.2 Position-field supports

A model can compute a shape, and a measured shape has an uncertainty. A
position-field support has one ordered set of sites whose positions differ
from row to row and are fields of the study. A standard deviation or a
quantile of a position is then declared like that of any other field
(section 2.5.4).

The support names one vector of section 2.5.5, its **position vector**,
and one, two or three coordinate directions as section 2.11.1 specifies.
The component of that vector along each direction is a **position field**. Its
value at row r and site s is the absolute coordinate of s in row r.

- The vector has exactly one component for each direction of the support and
  no other. A coordinate that never changes is given too (X3).
- Each position field is a node quantity `[row, S]` on this support without
  fixed axes, of type float32 or float64 (X4). It describes no other result
  (X2) and is in the units of the support (X9).
- The positions apply to every field and cell on the support in the same
  row. A float32 position means the number it stores, and a reader that returns
  float64 widens it exactly.
- A position can be missing with a reason, as section 2.6 allows. The row
  then has no geometry. Its other values keep their meaning. Adding the
  position later (section 6.4) gives the row a geometry and changes none, so the
  revision keeps its ancestors.
- There are no instances, selectors or group. In a study the support can have
  no sites, as a fixed one can.

The support may have a **reference shape**, one point per site in the same
units, for example the design or the mean of a family. It is for
comparison. It is never the geometry of a row and never stands in for a
missing position. Without a reference shape the units of the support are
those of its position fields.

Where this document speaks of the sites, cells, mesh labels, correspondences
or field shapes of a fixed or moving support, a position-field support is
included. Points, instances and selectors are described for each kind alone.

A statistic of a position field describes one coordinate of one site. The
format declares no covariance between directions or between sites. Quantiles
of the coordinates therefore give no probability that the whole surface lies
between two shapes.

A moving support remains the choice for geometries that are given exactly,
above all when several rows share one.

In C, add the support with `gamut_writer_begin_mesh` of `gamut/study.h`, whose
entry `positions` names the vector, and its fields after it. They are needed when the study
is written. `gamut_study_mesh` gives the positions of a row and
refuses a row with a missing one. The calls for fixed, moving and changing
geometry refuse this kind.

### 2.10 Cells on stable sites

A fixed or moving support can hold one collection of cells. Omit the collection
for a point set. Each cell has a nonnegative int64 ID unique among the
cells of this support, a VTK type and an ordered sequence of site IDs.
A cell ID may equal a site ID. The two identify different things.

For N cells, supply N IDs, N types, N + 1 offsets and a flat vector of
site IDs. N is positive. The offsets start at zero and end at the length
of that vector. Cell i uses the slice `[offsets[i], offsets[i + 1])`.
Its length and order follow the [cell type](../../SPEC.md#15-cell-types).
For example, type 5 has three sites and type 7 has at least three.
Each entry must resolve to a site in this support. The stored order
within a cell is significant, including its orientation.

Validation checks the cell type, count and references. A producer is
responsible for the geometry, including orientation and any repeated
vertices. A node quantity still has one position per site, even for
sites used by several cells or none. Correspondences still relate sites.
A cell quantity has one position per cell in cell ID storage order.
Each position holds a single value or a block over the fixed axes.
It does not imply a particular sampling point, average or integral, nor
which side of an oriented cell is positive. The producer states these in the
description of the quantity (section 2.1.2).

Call `gamut_exchange_set_cells` once after adding the support. Read
`gamut_exchange_cell_counts` at its support index. Both counts are zero
for a support without cells. Otherwise `gamut_exchange_cells` returns
the four vectors in stored order.

Supply a cell field with `gamut_exchange_add_cell_quantity`. Its dimension
at index 1 has role `GAMUT_EXCHANGE_CELL_DIMENSION` and the support's name.
Read it with `gamut_exchange_cell_block`, giving the expected support and
row IDs. A span on the support selects positions in the cell vector.
Row and node value calls refuse cell fields even when the counts agree.

### 2.10.1 Labels on sites and cells

A mesh label names a support and labels either its sites or its cells.
Its single dimension counts stored sites or cells. For a changing
support the codes follow catalog order, including unused instances.
The label has no row axis, role, units or missing reasons. A point set
can have site labels. Only a support with cells can have cell
labels. Row group references cannot name mesh labels.

- Without a dictionary, every code is a signed identifier. IDs can be
  negative, repeated or sparse. For example, several faces can carry the
  same region number.
- With a dictionary, each code is the zero-based index of a category.
  Keep the entries in order, including unused entries. The dictionary
  follows the row label limits in section 2.5.2. An empty dictionary
  is invalid.
- Codes must fit the declared int32 or int64 type. Neither width admits
  its netCDF default fill value (respectively -2147483647 and
  -9223372036854775806).

A site or cell field can hold a different identifier in each row. For
example, store CAD face IDs as a complete int64 field with units `1`
(section 2.6). In a marked study, explain what the IDs identify in the
field description. The field has no category dictionary. Its type alone
cannot distinguish an identifier from a count.

Use `GAMUT_EXCHANGE_MESH_LABELS` to count and find these labels.
`gamut_exchange_mesh_label` gives the support and dimension role.
Supply both to `gamut_exchange_mesh_label_codes`. A category count of
zero means the label has no dictionary.

### 2.11 Frames

A frame is a named coordinate frame: an origin and three perpendicular axes, x, y
and z. **Every frame is right-handed**: z is along x × y by the right-hand rule. A
frame is an object of the study. It has no values. Everything below is optional,
and what a frame lacks is not stated: a missing origin is not "at zero", and a
missing axis is not "parallel".

- **Parent.** The frame in which this one's origin and axes are given. The chain of
  parents ends at a frame without one and never returns to a frame (X3).
- **Origin.** The name of a vector (section 2.5.5) that holds the position of
  this frame's origin, or the word *same*. Its units are a length, which this library does not check. The components are among x, y and z.
  One that the vector lacks is not stated.
- **x axis, y axis, z axis.** Each by itself: the name of a vector that holds the
  direction of that axis of this frame, or *same*. The vector has all of x, y and
  z (X3) and the units `1` (X9).
- **Cylindrical axis.** `x`, `y` or `z`: the axis that `r` and `theta` are about.

All components of one of these vectors are constants, or all have one value per row (X3). They name
the parent as their frame and have no minus sign (X3). One axis can be
constant and another vary by row. An origin or an axis needs a parent (X2). *Same*
says that the origin, or the direction of that axis, is that of the parent. The
vector of that axis is then (1, 0, 0), (0, 1, 0) or (0, 0, 1) in what follows.

**A frame without a parent** is what others are measured from. By definition its
origin is (0, 0, 0) and its axes are (1, 0, 0), (0, 1, 0) and (0, 0, 1), in its own
coordinates, and a writer does not store them. Where they lie on the real
object only its description or a mesh that names the frame can tell. Two frames
whose chains have no frame in common are not related by the file. A
support that names no frame is in none, and so is a quantity, unless section 2.5.5 puts it in that of its support.

**Coordinates.** Let `o` be the origin and `X`, `Y`, `Z` the axes of frame F, all
written in its parent P. A point with the coordinates (a, b, c) in F has in P the
coordinates `o + a X + b Y + c Z`. The position and the origin can use
different length units. The application converts them to a common unit
before adding them, at each step along the chain. If it cannot establish
the conversion, it cannot compute the translated point. A direction or
a free vector with the components (a, b, c) in F has in P the components
`a X + b Y + c Z`. Stored axes stand for exactly
perpendicular ones of length 1. Where they were rounded, a conversion is no better than their rounding, and
going to F by the products with its axes and by solving for (a, b, c) can differ by as much. Two frames are related in a row where the origin, with all
three components, and at least two axes of each frame on the way between them are
stated there. Free vectors need the axes alone.

A vector is known to be a position where a frame names it as its origin or a
support as its position vector, or where a reference value with the word `moment_center` names it. Of any other,
such as a displacement or a center of gravity, the file does not say which it is. A reader does not add an origin
to it unless its user says so.

The origin and the axes of a row hold for everything in that row. Where a value of
one is missing (section 2.6), the row does not state that origin or axis as
a whole. The other entries remain available as stored. Axes that differ from
place to place on a mesh, or within a row that holds a history, are no frame
of this version. A component along them names no frame.

**Numbers of the axes** (X7). In each row, and for constant axes also where there are no rows, for the axes that are stated, let d be
`(a₁b₁ + a₂b₂) + a₃b₃`, in float64 arithmetic with each operation rounded. For an
axis with itself d differs from 1 by at most 0.002. For two different ones it
differs from 0 by at most 0.002. The limit is the float64 number nearest to
0.002. Directions rounded to three decimals pass. Where all three axes are stated,
`X · (Y × Z)` is positive.

Where two axes are stated the third follows: `X = Y × Z`, `Y = Z × X`,
`Z = X × Y`. A reader can use this calculated axis and says how it was
obtained. If the third axis is incomplete, the calculation gives the whole
axis. It does not fill gaps among the stored entries. A writer does not add it. A frame without a parent has no numbers to check. A
description that tells of left-handed axes does not change what the frame is.
Components that were measured along such axes can be given with a minus sign for the
axis that is turned around, or without a frame.

**r and theta.** `r` is the distance from the cylindrical axis and never negative.
`theta` is the angle about it, 0 on the next axis in the cycle x, y, z, x and
growing toward the one after. About x it is 0 on y and grows toward z, about y 0
on z and toward x, about z 0 on x and toward y. The directions `r` and `theta` at
a place are those in which r and theta grow there, each of length 1, so a velocity along theta is in m/s and not
in rad/s. To express these directions in x, y and z, a reader needs the
azimuth of the point in this frame. It may follow from coordinates in a
related frame. Radius and axial position alone give no azimuth. On the
cylindrical axis itself the directions are undefined. For a cell the file
does not say at which point of the cell they are taken.

**What a frame does not say.** It says along which axes components are given, and
not relative to what a motion is measured. The velocity relative to a blade and
the velocity relative to the casing can both be along the axes of the
rotor. The description of the quantity says which. A frame does not say either about which point a moment is
taken: its origin is not that point by itself, and a moment written in another frame is turned and keeps its
point. The reference value `moment_center` (section 2.5.8) names it. A frame does not say that
it is inertial, that a flow is axisymmetric or how fast it turns.

In C, `gamut_exchange_add_frame` declares a frame. Its parent and its vectors can
follow. They are needed when the study is written.
`gamut_exchange_set_frame_component` gives a quantity its direction, and
`gamut_exchange_quantity_frame_component` reads it. No call converts from one
frame to another.

### 2.11.1 Coordinates of a support

A support of any kind can name a frame. The following rules determine when
it names its coordinates and in what order (X2).

| Support | Frame | Coordinate names |
|---|---|---|
| Any kind | Named | Required. One or more of `x`, `y`, `z` in that order (for example `x/z`), or `r` alone or followed by the frame's cylindrical axis (for example `r/x`). |
| Position fields | Omitted | Required. `x`, `x/y` or `x/y/z`. |
| Fixed, moving or changing | Omitted | Omitted. |

Where coordinate names are required, give one per coordinate of a point,
in stored order (X5). A named frame applies to the points, including the
reference shape of a position-field support. When a frame moves, the stored points do not change, and a reader
returns them as stored. An `r` below 0 is refused (X7). `theta` is not a coordinate
of a support in this version. An omitted coordinate is unspecified. Drawing a
section at zero azimuth or placing an omitted coordinate at zero is a display
choice. A radial coordinate alone makes no claim of rotational symmetry.

In C, `gamut_exchange_set_support_frame` gives both and
`gamut_exchange_support_frame` reads them.

### 2.11.2 Files for 3.0

This section is informative. An unmarked file has no frame and no reference value.
This library leaves them out of a file that it writes for 3.0, and reports it. A
field stays a component where that means the same without a frame:

- it names a vector, and no frame or that of its support;
- its component is `x`, `y` or `z`, without a minus sign, and is a coordinate of
  its support;
- the support does not name its coordinates, or they are `x`, `x/y` or `x/y/z`.

Every other component becomes a plain quantity, and the report names it.

## 3. HDF5 layout

The file is HDF5 laid out as netCDF-4. Section 3.2 specifies the HDF5
structures, storage and fill values. A file that the reader's HDF5 cannot
open fails X1.

Each object has one hard link.
The root of an ordinary study contains only datasets. Its dimensions
share one namespace. A prediction also has a `/gamut_operators` group
for its bindings (section 8.3). Section 7.4 defines the contents of
that group in a model.

| Object | Type and axes | Attributes |
|---|---|---|
| `/` | | `format` = `"gamut/2"`; in a model, `gamut_content` = `"model"` (section 7.1); optional `file_id`, `revision`, `parent_revision`, `note`, `marking`, `title`, `source`, `license`, `references`, `generalisation_group`, `gamut_note_<key>`; in a prediction, the attribution of section 8.3; the marker (section 1.2) and `version_id`, optional `created`, `written_with`, `ancestor_version_ids` with `ancestor_row_counts`, `added_version_ids`, `computed_from_version_id`, `derived_from_version_ids` and `trained_on_version_ids` (section 2.4.1) |
| `row` | int64 `[row]`, coordinate variable: the row IDs | |
| `S` (fixed support) | int64 `[S]`, coordinate variable: the site IDs | `gamut_kind` = `"support"` |
| `gamut_points_S` | float64 `[S, D]` | `gamut_kind` = `"points"`, `units` (of the coordinates) |
| `A` (coordinate axis) | float64 `[A]`, coordinate variable: the coordinates | `gamut_kind` = `"coordinates"`, `units` |
| `A` (index axis) | int64 `[A]`, positions 0 to n - 1 | `gamut_kind` = `"index"` |
| `A` (label axis) | int64 `[A]`, coordinate variable: the positions 0 to n - 1 | `gamut_kind` = `"labels"`, `gamut_labels` = the labels joined by `/` |
| `L` (row label) | int32 or int64 `[row]` | `gamut_kind` = `"label"`, `gamut_role`, `gamut_labels` joined by `/`, `gamut_dtype` = `"int64"` only for int64 codes |
| `L` (site label) | int32 or int64 `[S]` | `gamut_kind` = `"node_label"`, `gamut_support` = `"S"`, optional `gamut_labels` joined by `/`, `gamut_dtype` = `"int64"` only for int64 codes |
| `L` (cell label) | int32 or int64 `[gamut_cells_S]` | as for a site label with `gamut_kind` = `"cell_label"` |
| `Q` (constant) | numeric, HDF5 scalar | `gamut_kind` = `"constant"`, `units` |
| `Q` (scalar quantity) | numeric `[row]` | `gamut_kind` = `"scalar"`, `units` |
| `Q` (array quantity) | numeric `[row, A1, ..., Ak]`, k >= 1 | `gamut_kind` = `"array"`, `units`, `gamut_axes` = `"A1/.../Ak"` |
| `Q` (node quantity on a fixed or moving support) | numeric `[row, S, A1, ..., Ak]` | `gamut_kind` = `"node"`, `units`, `gamut_support` = `"S"`; `gamut_axes` = `"A1/.../Ak"` when k >= 1 |
| `Q` (cell quantity on a fixed or moving support) | numeric `[row, gamut_cells_S, A1, ..., Ak]` | `gamut_kind` = `"cell"`, `units`, `gamut_support` = `"S"`; `gamut_axes` = `"A1/.../Ak"` when k >= 1 |
| `gamut_reason_Q` (only when `Q` misses a value) | uint8, the axes of `Q` in its order | `gamut_kind` = `"reasons"` |
| `C` (each correspondence) | int64 `[gamut_pairs_C, gamut_end]`: column 0 IDs in `A`, column 1 IDs in `B` | `gamut_kind` = `"correspondence"`, `gamut_from` = `"A"`, `gamut_to` = `"B"` |
| `D` | dimension without variable, one per coordinate count in use, as below | |
| `gamut_end` | dimension without variable, length 2; present when there is a correspondence | |
| `gamut_pairs_C` | dimension without variable, length = pairs of `C` | |
| `gamut_table_L` (category table of the label or label axis `L`) | fixed-length UTF-8 text `[gamut_entry_L]` | `gamut_kind` = `"table"` |
| `gamut_entry_L` | dimension without variable, length = entries of the table | |
| `F` (frame) | int32, HDF5 scalar. Its value has no meaning: a writer stores 0 and a reader does not read it | `gamut_kind` = `"frame"`; optional `gamut_parent`, `gamut_origin`, `gamut_x_axis`, `gamut_y_axis`, `gamut_z_axis`, `gamut_cylindrical_axis` |

For each support, `D` is `gamut_x` (length 1), `gamut_xy` (length 2)
or `gamut_xyz` (length 3), including when there are no sites. The last
dimension of the points variable names the count. It cannot be replaced
by any dimension of the same length. Include each of these dimensions
exactly once if used and omit it otherwise. The names specify the number
and order of coordinates. They do not prescribe a coordinate frame.
They stay as they are where a support names its coordinates.

Node and cell quantities may also carry the paired text attributes
`gamut_vector` and `gamut_component` of section 2.5.5.

Any quantity can carry the text attributes `gamut_frame` and
`gamut_component`, with or without `gamut_vector` (section 2.5.5), and for each of
its reference values the text attribute `gamut_reference_value_<word>`, the
name (section 2.5.8). Section 2.11.1 determines which text attributes a support `S`
carries for its frame and coordinates. `gamut_frame` names the frame and
`gamut_coordinates` lists the coordinate names joined by `/`.
In `gamut_origin` and the axes of a frame, *same* is the text
`gamut_same`, which no object can be called. A part that is not stated has no
attribute, never an empty one (X2).

The text attribute `long_name` holds a long name (section
2.1.1), where netCDF tools look for one, the text attribute `gamut_description` a description (2.1.2) and the
int64 attribute `gamut_order` a place (2.1.3). They may stand on `S`, `A`, `L`,
`Q`, `C` and `F` above and nowhere else.
For a changing or moving support it stands on `S`.

A label or label axis `L` whose categories stand in a table has the
text attribute `gamut_table` = `"1"` and no `gamut_labels`, and the
dataset `gamut_table_L` with its dimension `gamut_entry_L` exists. A table
that no such attribute declares is unknown content (X2). A mesh label with
neither attribute holds signed identifiers. For a label axis the table has as
many entries as the axis has positions (X5). The width of the text type is
2 to 4096 bytes (X4) and at least that of the longest entry. A shorter entry
is padded with NUL bytes, and the type says so (`H5T_STR_NULLPAD`). A reader removes NUL bytes at the end and nothing else, and
refuses an empty entry (X7). A NUL byte inside an entry is a control
character (X3).

For a moving support `S`, replace the fixed support and points with
the four entries below. D stands for the same coordinate dimension
as on fixed points. Each support has its own instance scale, even
when its length equals the row count.

| Name | Type and dimensions | Attributes |
|---|---|---|
| `S` | int64 `[S]`, coordinate variable: the site IDs | `gamut_kind` = `"moving"`, optional `gamut_group` |
| `gamut_instances_S` | int64 `[gamut_instances_S]`, coordinate variable: the instance IDs | `gamut_kind` = `"instances"` |
| `gamut_points_S` | float64 `[gamut_instances_S, S, D]` | `gamut_kind` = `"points"`, `units` |
| `gamut_selector_S` | int64 `[row]` | `gamut_kind` = `"selector"` |

For a position-field support `S`, replace the fixed support and
points with the entries below. The position fields are node quantities as
above. The dimension `D` exists only where a reference shape or another
support uses it. The number of directions equals the width of the reference
shape (X5).

| Name | Type and dimensions | Attributes |
|---|---|---|
| `S` | int64 `[S]`, coordinate variable: the site IDs | `gamut_kind` = `"position_fields"`, `gamut_position_vector` = the vector's name, required `gamut_coordinates` and optional `gamut_frame` (section 2.11.1) |
| `gamut_reference_S` (only with a reference shape) | float64 `[S, D]` | `gamut_kind` = `"points"`, `units` |

For any support `S` with cells, include all six entries below.
Substitute the support name for the final `S` in each name. Omit them
all for every other support.

| Object | Type and axes | `gamut_kind` |
|---|---|---|
| `gamut_cells_S` | int64 `[gamut_cells_S]`, coordinate variable of cell IDs | `"cells"` |
| `gamut_cell_types_S` | uint8 `[gamut_cells_S]` | `"cell_types"` |
| `gamut_cell_offsets_S` | int64 `[gamut_cell_boundary_S]` | `"cell_offsets"` |
| `gamut_cell_nodes_S` | int64 `[gamut_cell_entry_S]` | `"cell_nodes"` |
| `gamut_cell_boundary_S` | dimension without variable, length N + 1 | |
| `gamut_cell_entry_S` | dimension without variable, length of the site ID vector | |

For a changing support `S`, replace the fixed support, point and node
entries above with these entries. The node field and its optional reasons
keep the same attributes. Names ending in `_S` use the support name in
place of `S`.

| Object | Type and axes | Attributes |
|---|---|---|
| `S` | int64 `[S]`, coordinate variable of instance IDs | `gamut_kind` = `"changing"`, optional `gamut_group` |
| `gamut_ids_S` | int64 `[gamut_sites_S]` | `gamut_kind` = `"ids"` |
| `gamut_points_S` | float64 `[gamut_sites_S, D]` | `gamut_kind` = `"points"`, `units` |
| `gamut_geometry_S` | int64 `[gamut_boundary_S]` | `gamut_kind` = `"geometry"` |
| `gamut_selector_S` | int64 `[row]` | `gamut_kind` = `"selector"` |
| `gamut_offsets_S` | int64 `[gamut_row_boundary]` | `gamut_kind` = `"offsets"` |
| `gamut_reason_S` (only when an instance has no sites) | uint8 `[S]` | `gamut_kind` = `"reasons"` |
| `Q` | numeric `[gamut_samples_S, A1, ..., Ak]` | as for a node quantity above |

Each changing support defines three dimensions without variables.
`gamut_sites_S` counts stored sites, `gamut_boundary_S` counts instances
plus one and `gamut_samples_S` counts sampled sites. If any support
changes, define one shared dimension without a variable,
`gamut_row_boundary`, of length rows plus one.

For a changing support with cells, also include the six cell entries in
the preceding table. Cell IDs can repeat in different instances.
The following three entries accompany every such collection, even
when there are no cell fields.

| Object | Type and axes | `gamut_kind` |
|---|---|---|
| `gamut_cell_geometry_S` | int64 `[gamut_boundary_S]` | `"cell_geometry"` |
| `gamut_cell_starts_S` | int64 `[gamut_row_boundary]` | `"cell_starts"` |
| `gamut_cell_samples_S` | dimension without variable, length equal to the number of sampled cells | |

A changing cell quantity uses `[gamut_cell_samples_S, A1, ..., Ak]`
with the cell attributes above. Labels describe stored geometry.
Site labels on a changing support use `[gamut_sites_S]`. Cell labels
use `[gamut_cells_S]` for every support kind.

- Label codes use little-endian signed int32 by default. Use int64
  only with the matching explicit declaration. The optional group
  references in section 2.5.2 are text attributes.
- Store the role of a quantity, a field too (section 2.5.1), in `gamut_role` and its optional bounds in
  `gamut_lower` and `gamut_upper`. Bounds are little-endian IEEE float64
  attributes, scalar or a one-element vector from a netCDF writer.
- Store the names and descriptions in section 2.5.4 as text attributes
  on the result that declares the relationship. Store `gamut_q` in the
  same float64 encoding as bounds.
- Store `gamut_round_bits` as a little-endian int64 attribute on the
  result, scalar or a one-element vector from a netCDF writer.
- For each numeric quantity `Q`, omit `gamut_dtype` for float64.
  For float32 or int64, store that exact type name in `gamut_dtype`.
  The dataset must have the indicated element type, even for zero rows.
  A conflict fails X4. This lets readers that understand only float64
  refuse other encodings before interpreting the values.
- The following attribute encodings apply to Gamut attributes outside
  operator data (section 7.4). HDF5 and netCDF layout attributes have
  their own encodings below. Each text attribute holds
  well-formed UTF-8 (RFC 3629: no overlong form, surrogate or code point
  above U+10FFFF) with no NUL, in a scalar fixed-length string. Tagged
  UTF-8 with NUL padding, the text is the stored bytes less any number of trailing
  NULs, except in a keyed public note (section 3.1); this library sizes it to the text's byte length, or 1 for empty
  text, as a keyed public note requires (section 3.1). Tagged ASCII, the
  `NC_CHAR` form of section 3.1, the stored size is the byte length.
  Anything else, including a NUL inside the text, fails X4. Integer
  attributes are scalar little-endian int64; a reader also accepts the
  one-element vector of section 3.1. Dataset
  values are little-endian int32, int64, IEEE float32 or IEEE float64, with uint8
  for reason codes and cell types. There is no numeric conversion.
- A coordinate variable is a dimension scale whose `NAME` is its link name.
  A dimension without variable is a dimension scale whose `NAME` begins
  `This is a netCDF dimension but not a netCDF variable.`, as netCDF-C
  writes it. The scale is one-dimensional, numeric and fixed in length.
  It has no allocated data and no custom fill value. A reader refuses
  either with X6, since writing the dimension again would discard values.
  This library writes big-endian float32 for this empty scale and
  appends the length right-justified in ten columns to `NAME`. A reader
  accepts either byte order and checks only the prefix. The byte order
  of a scale with no values has no bearing on the variable it indexes.
- Every axis of every other dataset has exactly one dimension scale
  attached, and it is the one in the table, by object identity. A node
  quantity must use its support's scale in second position for fixed
  sites or its sample scale in first position for changing sites. A cell
  quantity uses the cell ID scale in second position for shared cells
  or the cell sample scale in first position for changing cells.
  Each fixed axis uses the scale named at that position in `gamut_axes`.
  Two supports or two axes of equal size are not interchangeable, and a
  declaration and attachments that disagree, even in order alone, are
  refused. A reason plane is decided the same way, against its quantity's
  declaration: the same extents and the same scales in the same order.
- A dataset `gamut_reason_X` records missing values of quantity `X`
  (section 2.6) or the reasons instances of changing support `X` have
  no sites (section 2.9). Any other use is unknown (X2).
- A list attribute (`gamut_labels`, `gamut_axes`) joins legal names with
  `/`, which no name holds, so it reads back as exactly one list. A label
  axis with no labels has `gamut_labels` = `""`; a quantity without fixed
  axes has no `gamut_axes`, never an empty one. A scalar quantity never
  has `gamut_axes` and an array quantity always has it. The positions of an index
  or label axis are stored so that netCDF tools see an ordinary coordinate
  variable; the reader checks them.
- A netCDF reader can report a zero-length dimension as unlimited. The
  file is a fixed snapshot even in that case. Updates create a new
  file (section 6).
- Study datasets store their values in the file, with layout and
  allocation as in section 3.2.
- Only the root may carry `_NCProperties` (X2), as scalar text in one of
  the encodings above (X4). It describes the producing libraries.
- A marked file must omit `REFERENCE_LIST` (X2). Section 9.2 covers
  unmarked files. HDF5 adds
  it when a scale is attached. A writer removes it, or attaches scales by
  writing `DIMENSION_LIST` alone. The list grows with every array on a
  dimension and outgrows the object header. netCDF, xarray and h5py read
  files without it.
- Only dimension scales carry `CLASS` and `NAME`.
  `CLASS` holds `DIMENSION_SCALE` and `NAME` holds the scale label. Each
  is a scalar fixed-length ASCII string with NUL termination and exactly
  one stored trailing NUL, as written by `H5DSset_scale` (X6).
  The reader uses the forward attachments on each variable to decide
  its axes.
- A dataset with dimensions that is not a scale carries the HDF5
  `DIMENSION_LIST` of its attached scales. A missing or wrong attachment,
  a `DIMENSION_LIST` on a scale, or a scale attribute on a constant
  fails X6. A scale attribute on the root or `CLASS`, `NAME` or
  `REFERENCE_LIST` on an ordinary variable fails X2.
- Section 3.1 specifies the dimension indices. Any other attribute,
  member, link kind or `gamut_kind` is unknown and refused.
- Read collections in the order of section 2.1.3. Objects may stand
  in the file in any order. A quantity's fixed axes, an axis's positions
  and a support's sites and cells keep their order.

### 3.1 Reading a netCDF writer's file

Each keyed public note occupies one root attribute named
`gamut_note_<key>`. Store a number as little-endian signed int64 or IEEE
float64, scalar or a one-element vector. Size nonempty text to its exact
UTF-8 byte length. Empty
text uses one NUL byte in a fixed-length UTF-8 string with NUL padding.
This is the only empty text encoding.

A netCDF writer may use `NC_CHAR` for text. The HDF5 attribute is then
a scalar fixed-length string tagged ASCII with NUL termination
(`H5T_STR_NULLTERM`) or NUL padding (`H5T_STR_NULLPAD`). Its
entire contents are UTF-8 bytes, with no NUL byte. Preserve leading and
trailing spaces. A variable-length `NC_STRING` is outside this encoding.
An integer attribute can also be a one-dimensional, one-element array of
little-endian int64. In particular a revision never passes through a float.

Some netCDF writers record dimension numbers as well as attaching HDF5
scales. Both declarations have to agree. A file has either no dimension
indices or the complete set for the root. Operator data (section 7.4)
carries none (X2).

- Every dimension scale at the root, including one without a coordinate
  variable, has a scalar `_Netcdf4Dimid`. These IDs are a permutation of
  0 through the number of root dimensions minus one.
- A constant has neither dimension attribute. Every variable with
  dimensions has a one-dimensional `_Netcdf4Coordinates` attribute,
  one ID per dimension in order. A coordinate variable names its own
  dimension. A scale without a variable has no such attribute. On a
  data variable netCDF-C may also repeat its first dimension number
  as `_Netcdf4Dimid`. If present it must agree with the first entry.
- Both attributes use little-endian signed int32. They occur only on the
  objects above. A wrong type or shape fails X4. Incomplete or conflicting
  dimension declarations fail X6, including a swap of two equal extents.

The numbers are local to this encoding. A copy may use different numbers
or omit both attributes. Dimension names, order and associations remain
the same.

### 3.2 Storage of a marked file

These rules apply to study data and the arrays inside operator data
(section 7.4). Section 9 gives the storage rules for unmarked files.

**Structures.** A writer sets both HDF5 version bounds to
`H5F_LIBVER_V110`. The file then has superblock version 3 and version 2
object headers, which carry checksums, and any HDF5 from 1.10 on reads it.
A reader checks the superblock version and the header version of every
object it uses, and refuses others with X5. A reader may leave a newer
array layout that its HDF5 opens unnoticed. Avoiding one is the writer's duty.

**Arrays.** "Array" means a dataset that holds values: every dataset of the
tables in section 3 except dimensions without a variable, and every array of
operator data.

| Array | Layout | Fill value |
|---|---|---|
| Scalar dataset (a constant or a frame) | Compact: in the object header | netCDF's default for its type, set by the writer, with the fill time "on allocation" or "if set" |
| Numeric, one or more dimensions, no extent 0 | Chunked, a single element included. A decoded chunk has at most 2²⁶ bytes. No chunk is longer than the array on any dimension. Every chunk of the grid is stored | netCDF's default for its type, set by the writer, with the fill time "on allocation" or "if set" |
| Text, no extent 0 (category tables, string lists of operator data) | As the row above | Not set. HDF5's own default reads as empty text |
| An array of section 3 with an extent 0 | Contiguous, with fixed extents and no filter. Nothing is stored | None, or netCDF's default for its type |
| An array of operator data with an extent 0 | Chunked, without a filter. Exactly the extents of 0 are unlimited, and those of their dimensions | None |

A dimension without a variable has a length and no stored value, no fill
value of its own and any layout (section 3). Extents are fixed except where
the table says otherwise.

netCDF's defaults are those of section 2.2 for float32, float64 and int64,
-2147483647 for int32, 255 for uint8 and -127 for int8. The fill value marks
places that were never written. A reader refuses it as data where X8
applies, 255 as a reason code or cell type (X12, X14) and an empty entry of a
table (X7). Operator data accepts every value, except in int8, whose values are booleans (section 7.4), so a reader sees only
missing chunks there, and writing whole chunks is the writer's duty.

**Filters.** The pipeline of a chunked array without an extent 0 is, in this
order, the optional HDF5 filter 2 (shuffle) with the size of the element
type, filter 1 (deflate) at level 0 to 9, and filter 3 (Fletcher32). Level 0
stores without compressing. Every stored chunk has passed every filter of
the pipeline: its filter mask is 0. The dataset creation option that leaves
partial edge chunks unfiltered is not set. Anything else fails X5, and a
chunk with another filter mask V3.

The pipeline is therefore filters 1, 3 or filters 2, 1, 3. A reader ignores
the flag that says whether HDF5 may skip a filter; the mask of each chunk
says whether it did.

**A stored chunk** is one zlib stream followed by the four bytes of its
Fletcher32 checksum, and nothing between or after them. The stream decodes
to exactly the size of a whole chunk, at the edge of the array too. Its
stored size, checksum included, is at most n + ⌊n / 100⌋ + 64 bytes for n
decoded bytes. A program that validates a file checks these three properties
(V3). A reader that leaves the decoding to HDF5 cannot see a violation of
the first and the third.

The checksum is HDF5's. Take the bytes of the zlib stream in pairs as 16-bit
numbers, the first byte of a pair the high one, and a last single byte as
the high byte of a pair with 0. Start two sums at 0. For each number add it
to the first sum, then add the first sum to the second. After each addition,
or as rarely as the sums' size allows, replace a sum *s* by (*s* mod 2¹⁶) +
⌊*s* / 2¹⁶⌋ until it is below 2¹⁶. A sum of 65535 is not reduced to 0. The
checksum is 2¹⁶ times the second sum plus the first, stored as four bytes,
the lowest first. The bytes `01 02 03` give the stored bytes `02 04 04 05`,
and `ff ff` gives `ff ff ff ff`.

**Attributes.** An attribute counts the bytes of its name and of its value
as stored, padding included. If an object has an attribute that is stored
outside its header, none of its attributes counts more than 3900 bytes (X5).
HDF5 moves the attributes of an object with more than eight of them out of
the header unless the writer prevents it (`H5Pset_attr_phase_change`), and
the long ones to a place without a checksum. A writer does well to keep
every attribute in the header. `H5Oget_native_info` shows whether an object
has attributes outside it: its `meta_size.attr` then counts an index or a
heap.

The references in `DIMENSION_LIST` have no checksum. The comparison with the
declarations, by object identity (section 3), is what protects them, and
comes before any value is returned.

`_FillValue` can be a key of operator data. It is never a layout attribute.

**Dimension numbers.** Where a netCDF writer records dimension numbers
(section 3.1), entry dimensions of category tables have them too. netCDF
writes structures older than this section requires, so its files are
unmarked files, or input for `gamut repack` (section 3.3).

### 3.3 Files from other writers

This section is informative. netCDF and default h5py cannot store
the structures of section 3.2. `gamut repack` reads a file that departs from
this document in the points below and writes a marked file. It checks every
value as in validating (section 4.1), and refuses any other departure.

A file that is already valid is accepted as it is. In another file it accepts

- any chunking, contiguous and compact storage, gzip, shuffle and Fletcher32
  in any order or none, older structures and `REFERENCE_LIST`;
- unlimited dimensions;
- `_FillValue` on an array, when it is netCDF's default for the type or NaN;
- category tables as characters `[entries, width]`, padded with NUL bytes,
  as fixed-length strings padded with NUL bytes or spaces, or as
  variable-length strings, and text attributes as variable-length
  strings;
- a missing `version_id`, or a missing marker.

There it refuses a numeric array with at least one value, constants
included, whose fill value is neither netCDF's default for its type nor, for
floating point, NaN, or whose fill time is "never", unless the caller names
the array as complete. A frame, whose value has no meaning, is not among them. Values that a program forgot to write could not be
told from zeros. It also refuses a missing chunk and netCDF's fill value in
an array.

Operator data may hold any number, the fill value too. An array there that
holds its fill value, or a list with an empty string, is refused as well unless
the caller names it as complete.
Damage from before the repack cannot be seen.

## 4. Rules

A refusal carries one of these identifiers (or of sections 6 to 8), the
path of what it refuses (`quantity/p`, `support/inlet`, `row`) and a
message. Four rules of `gamut/1` also apply: E1 for a `gamut/1` kind
(section 1.1) and, for model data (section 7.4), E18, E8 for a key that
is not a legal name and, in an unmarked file, E26 for groups nested too deep.

When validating the whole file, a conforming reader accepts every valid
file and refuses every invalid one, subject to version support (V1),
reader budgets for marked files (V2) and the exception for detecting
a newer array layout in section 3.2. Section 4.1 governs reads in steps.
When a file breaks several rules, the reader may refuse
it under any one of them. The reported identifier names a rule the
file breaks. Unless specified, as in section 1.2, the order of
evaluation is open. Entries that cite sections 2.7 and 2.8,
a builder or a caller's string concern library calls, not files.

V1 and V2 do not say that a file is invalid. V1 says that this reader is too
old for it. V2 says that reading takes more than the reader's budget
(section 5.1).

| Rule | Refused |
|---|---|
| X1 | not HDF5 that the reader's HDF5 opens, an absent or unsupported `format`, or a root with `gamut_draft` (section 1.1) |
| X2 | A precision declaration on an ineligible quantity or a count outside its range, an incomplete or conflicting relationship or component, an invalid or repeated direction, a component on a non-field without a frame, unknown or unexpected content (attribute, member, group, link, `gamut_kind`), an object reached by more than one link, a missing required object or an object that cannot be read. An invalid label or input role, a second status label, a run group on an input other than time, or unpaired bounds. An index axis with labels or units, a label axis with both or neither of `gamut_labels` and a table, or with units or coordinates. An empty `gamut_axes`, a scalar quantity with `gamut_axes`, or an array quantity without it. A reason array belonging to neither a quantity nor a changing support, or without `gamut_kind` set to `"reasons"` |
| X3 | an invalid method, target or derivative input, a direction outside the coordinate dimensions, or mismatched associations, axes or supports in a relationship or vector; a group reference that does not name a group label, an illegal, reserved, too long or duplicate name; an illegal, empty or too long label; a correspondence on a changing support, a reference to a name that does not exist, including a fixed axis that is not an axis; a quantity using one axis twice |
| X4 | a dataset or attribute not of its exact type |
| X5 | a wrong rank or extent, a value array or reason plane whose length does not match its axes, a block reaching past its quantity or a quantity finished short (section 2.8), a label axis whose labels and positions differ in number, or storage, allocation or fill values outside section 3.2 (section 9.2 for an unmarked file) |
| X6 | a missing, extra, mislabeled or wrong dimension scale, including a quantity or its reason plane attached to another support or axis than the quantity declares, or to its declared axes in another order; inconsistent or incomplete netCDF dimension indices |
| X7 | a negative standard deviation, a quantile probability outside (0, 1), an empty label dictionary or a code outside it, a lower bound greater than the upper bound, negative or duplicate row, instance, local cell or local site IDs; duplicate coordinates of an axis or labels of an axis; index or label axis positions other than 0 to n - 1 in order; correspondence IDs absent from their support or repeated on one side; a correspondence of a support with itself or with no pairs |
| X8 | a nonfinite number or a netCDF default fill value outside the operator data of section 7.4, except a missing quantity value |
| X9 | missing or invalid units, different units within one vector, or statistic units different from the target |
| X10 | metadata outside section 2.3 |
| X11 | a count above a format limit in section 5.1 (section 9.3 for an unmarked file), or a caller's string longer than 65536 bytes |
| X12 | a reason code outside 0 to 5, a missing value that is not NaN, a reason plane on an integer, on an input or with no missing value, a nonzero reason code for an instance with sites or a missing or zero reason for one without sites |
| X13 | invalid geometry offsets, instance selection or row offsets, a moving support without sites or a catalog inconsistent with its group codes (section 2.9) |
| X14 | invalid cell counts, offsets, type, number of sites or reference to a site, or a cell field or cell label on a support without cells, or a builder adding cells twice or attaching shared cells to a changing support (section 2.10); cells of an instance without sites |
| V1 | a file that needs a later version (section 1.2) |
| V2 | a marked file or a request beyond the reader's budget (section 5.1) |
| V3 | a missing or damaged chunk of a marked file, or a chunk not stored as section 3.2 says |

In a marked file, these rules also cover the following cases.

- X2 covers a marker for 3.0 or an unlisted version at or below the
  latest version the reader implements (section 1.2, step 5). Malformed
  marker names and future versions give V1. X2 also covers an attribute of section
  2.1.1, 2.4.1 or 2.5.7 on an object or in a kind of file that does not have
  it, a missing `version_id`, a table without its declaration or the reverse,
  and `REFERENCE_LIST`.
- X2, X3, X4, X5 and X9 also cover a position-field support without its
  position vector or directions, or whose position fields are not as section
  2.9.2 says.
- X2 also covers an origin or an axis of a frame without a parent, a cylindrical
  axis or a direction of another form than section 2.11 allows, a quantity naming a
  frame without a component, a support whose coordinate names are missing,
  present or ordered contrary to section 2.11.1, a frame on a
  position field, another direction on a quantity than that of the one it describes, and an empty
  attribute of a frame. X5 also covers a support that names more or fewer
  coordinates than its points have.
- X3 also covers parents that return to a frame, a parent, a frame, an origin, an
  axis or a reference value that names nothing of the kind it needs, `r` or `theta`
  where section 2.5.5 or 2.11.1 does not allow them or the frame has no
  cylindrical axis, different frames or reference values within one vector,
  a vector in a frame that has the name of an object or is called `same` or `gamut_same`,
  and a reference word that section 2.5.8 does not allow.
- X7 also covers axes of a frame of another length than 1, not perpendicular or
  left-handed, and a coordinate `r` below 0. X9 also covers an axis with other units than `1`.
- X3 also covers a long name with control characters or too many bytes, a
  description that is empty or has too many bytes,
  and a table entry with control characters or that is not UTF-8. A display
  name that is not UTF-8 is X4, as for every text attribute.
- X10 also covers `ancestor_row_counts` that section 2.4.1 does not allow,
  a malformed version id, one that is repeated in its list or stands in both
  `ancestor_version_ids` and `added_version_ids`, one that names the file itself, one without what
  section 2.4.1 requires beside it, another form of `created`, an empty or too
  long `written_with`, and an empty or too long marker text.
- X5 covers the size of a decoded chunk (section 3.2).
- X7 also covers an empty or repeated table entry and a negative `gamut_order`.
- For a marked file, exceeding a reader's budget, including its nesting
  budget, gives V2. A count above the format limits of section 5.1
  gives X11. The specific checks on storage and text still apply.

### 4.1 What a reader has checked

Validity is a property of the whole file. A reader can check a marked
file in steps. Identification (section 1.1) returns no content and needs
none of these steps. Before returning content, the reader completes the
steps in the table that the content needs. It says that it has not
validated the whole file.

A reader can also validate the whole file first. For an unmarked file
it must do so (section 9.2). For a marked file this library checks in
steps unless the caller asks for whole-file validation.

| Step | Checked | Rules |
|---|---|---|
| **Open** | The root, every object, link, attribute, type, extent, dimension, unit, role, name and reference, all that is said of frames and reference values, how each array is stored, `gamut_labels`, and for models and predictions the bindings. No array is read | X1 to X6, X9, X10, X11, the M rules, P1, P5, P7, V1. Of X7, X8, X12, X13 and X14 what the attributes, extents and present objects decide |
| **First use of rows** | All row IDs | X7, X8, V3 |
| **First use of a row label** | Its categories, and its codes for all rows | X3, X7, V3 |
| **First use of a support** | Rows as above, and the label of its group. Instance IDs, why instances have no sites, geometry offsets, cell boundaries, selectors, row offsets and the group link, whole. Site IDs, whole for a fixed or moving support. On a changing support the site IDs of an instance with the first of its sites, points, cells or values. Points, an `r` among them, cells and mesh labels when returned or needed, for the instances used, with all categories of a mesh label | X3, X5, X7, X8, X12, X13, X14, V3 |
| **First use of an axis or correspondence** | All of its positions, coordinates, categories or pairs, and for a correspondence the site IDs of both supports | X3, X7, X8, V3 |
| **Read** | Every value returned and its reason code, and that a position along `r` is not negative. In a model, every value of operator data returned | X7, X8, X12, V3, E18 |
| **Validate** | Every rule for every value and every chunk, the ones no other step reaches included, such as a reason plane of zeros or the numbers of the axes of a frame | All |

- A read of a quantity uses the rows, its support and its axes.
- The numbers of the axes of a frame are checked when the study is validated and by
  every operation that writes a study. Reading them as values does not check
  them.
- "First" is meant for each part: a check made for one instance, row or
  object says nothing about the next one reached.
- Before a program uses any chunk, also in a step that only prepares a read,
  it knows that the chunk is stored, that its filter mask is 0, that its
  checksum is right and that it decodes to a whole chunk (V3).
- A reader can do more than the steps need, and do it earlier.
- Before the first value of an array is returned, its attached dimensions
  have been compared with its declarations (X6).
- A failed check returns nothing. A failure of the file (any X or M rule,
  P1, P5, P7 or V3) also makes the reader refuse every later request for
  that object and for what uses it. What an earlier step has checked, such as the instance that
  each row selects, can still be returned. A wrong request and V2 have no such
  effect: the caller can correct the request or raise the budget and ask
  again.
- A step says nothing about content it did not reach. A damaged field does
  not stop a reader from returning an intact one, and neither does a damaged
  input or row label. A reader that uses a field together with its inputs reads
  those too, and is told then. A damaged row ID stops every row.
- Validating ends with *valid*, *invalid* or *not decided*. Not decided
  means that a budget stopped it (V2) before every rule was decided and that
  nothing invalid was found.
- A study is validated before it becomes the base or the batch of a revision
  or the query of a prediction, and a model before a request is prepared
  from it.

Checksums show accidental damage. They cannot show values that were wrong
when they were written, a deliberate change, or a chunk replaced by another
intact chunk of the same array.

## 5. Limits

Section 5.1 gives the limits of a marked file and the budgets of its
reader. Section 9.3 gives the limits of an unmarked file. A revision
(section 6) and a prediction (section 8) are each a new file.

### 5.1 Marked files

The following limits apply to a marked file. Section 4 gives the
rules for counts (X11), storage (including X5) and text.

| Limit | Value |
|---|---|
| any count, offset or total of values | 2⁶³ − 1 |
| dimensions of a quantity as stored | 10, at most 8 of them fixed axes |
| dimensions of an array in operator data | 32, HDF5's own |
| inputs and results of one operation | 256 each |
| keyed public notes | 65471 |
| attributes of one object | 65535 |
| decoded bytes of a stored chunk | 2²⁶ |
| bytes of a table entry or of a description | 4096 |
| bytes of a long name, of a method or of the marker's text | 1024 |
| names, units, inline labels, identities and notes | as in sections 2.1 to 2.5 |

One `gamut_labels` holds at most 256 labels of 1 to 64 bytes each.
A longer list uses a table.

Every sum and product of counts is checked before it is used. The product of
an array's nonzero extents is checked even when another extent is 0.

**Budgets.** A reader can limit the memory, the metadata, the dictionary
entries and the nesting it accepts. A caller can raise these budgets. Beyond
one the reader reports V2 with what the request needs and what the budget
is, and never calls the file invalid. Two readers so agree on every file
they decide. By default a reader handles every file and request within
the values of the table in section 9.3 and the operator data limits
there (counted as in section 7.4), chunks of 2²⁶ bytes and tables of
2²⁴ bytes, as far as the computer's memory allows. These are minimum
default budgets. They impose no additional format limits.

### 5.2 Library behavior

This library writes a new file for every change, with no append
in place, through a C interface. Of the budgets of section 5.1, a caller can
set the memory. The library reads operator data nested up to 64 levels
including `data` (section 7.4). Every call that reaches HDF5 holds the
library's one HDF5 lock, shared with the `gamut_*` calls of `gamut.h`.
HDF5 itself can hang on a damaged file. As for `gamut/1`, the defense is a
process boundary.

## 6. Revisions

A revision adds rows to a study by writing a new file
(`gamut_exchange_create_revision`). It composes a **base** and a **batch**, a
study of the new rows, into revision `r` of the base's lineage. The format keeps no log of
revisions: each file names its own revision, its direct parent and the
version ids of section 2.4.1.

**Join remarks.** This library can return the comparisons it reports
for new rows and late results. These remarks belong to one operation.
They are separate from marking notices and any notice about cleanup after
publication. The file does not store the remarks. They do not constitute
a complete record of the options the caller gave.

By default a comparison that needs a person's judgment is reported.
With `strict`, the same comparison stops the join before publication (R7),
even if the caller does not request a report. This applies to every source
of a multi-file append. Comparisons include a changed bound or type, taking
a role from only one study, rows in both studies with the same category
of a run group and a row match that lacks a cross-check.

An unstated convention can also require a comparison. When the incoming
data use a shared frame, follow its parents. Report a shared root without
a description and a shared child with neither a description nor a stated
axis. For ordinary results common to both files, report an unframed result
that neither describes. This excludes constants, inputs and quantities
that describe another quantity. For late results it applies to quantities
being filled. The library also reports missing reference values for
undescribed components in a frame that may need them, such as a coefficient.

Reporting the caller's explicit choice to fill absent columns, replace a
keyed note or confirm a source does not by itself stop a strict join.
A reminder to check whether a component needs a `moment_center` is
informational. A reference that the producer named but did not supply
is a comparison, as described in sections 6.1 and 6.4.
The other checks still apply. No option permits a contradiction.

### 6.1 The revision

- **Distribution marking.** The revision takes the common `marking` of
  the inputs. All must carry the same bytes or all must omit it (R2).
  The caller may instead give the output marking or name one
  input whose marking to take. Where markings differ, including when
  only one input has a marking, the caller must choose. Giving both
  options, naming an input with no distribution marking or choosing
  an empty or ASCII-whitespace-only marking is refused. This rule also applies
  to late results (section 6.4) and predictions (section 8.1). The choice
  applies to the whole output. It changes no input declaration.
- Metadata: the base's `file_id` and note; its keyed notes, with those that the caller states for the revision
  added or in the place of a note with the same key; its `source`, which the batch has the same; its `title`, `license` and `references`, which the batch
  leaves out or has the same; or those that the caller states for the revision (R2); `revision` = `r`; `parent_revision` = the base's revision. A base
  without `file_id` gets a new random one here, another one in each revision
  made from it, and one without `revision` counts as revision 1. The new
  id applies to the base for this operation. The parent need not have
  been saved under that id.
  The `file_id` and the revision of the batch are not carried. Its `version_id` is, in
  `added_version_ids` (section 2.4.1).
  A marked revision has its own `version_id`, and
  `ancestor_version_ids` where the base has a `version_id` (section 2.4.1).
- The revision is marked when its content or storage needs it. Either input
  may be marked or not.
- A quantity has the role `result` in the revision when the base or the batch
  says so and the other has no role for it. In the same way a row label that is `categorical` in one of the
  two agrees with one that is `design`, `condition` or `result` in the other, and
  has that role in the revision. Two roles that contradict each other are refused (R3).
  This library reports each such difference. When results are added
  (section 6.4) no row is, so a row label keeps the role of the base.
- Long names and descriptions stay as in the base. The batch has the same or
  none. Where it lacks one that the base has, this library reports that the
  base's now covers the batch's rows. It reports the same of the note, `title`, `license` and `references`.
- Rows: the base's row IDs in their order, then the batch's in theirs.
  IDs are never renumbered, so a row keeps its ID through the lineage.
- Frames with their descriptions, the frame and coordinates of each support, the frame, component
  and vector of each quantity, and its reference values are the same in both,
  absence included (R3). The base says nothing of them for the rows of a batch
  that is silent, or the reverse, and only its producer can. Origins and axes
  that vary by row are quantities, and grow as such.
- Position-field supports stay as in the base, with the same position
  vector and the same reference shape, or none in both. The reference shapes
  are compared as fixed points are. The position fields are quantities and
  grow as such.
- Fixed supports, axes and correspondences stay as in the base. Compare
  point and axis coordinates by numeric equality without tolerance.
  Positive and negative zero locate the same point or position. Keep the
  base's bits for existing points and every axis, and the batch's bits for
  new points. Copying a study preserves the stored bits, including the
  sign of zero.
- On fixed and moving supports compare cells by cell ID. Both inputs must have
  the same cell IDs with the same types and ordered site IDs. Even a
  cyclic shift changes that sequence. Keep the base's cell order.
- A moving support retains its stable site IDs in base order. Require
  the same group link, including absence. For every instance ID in
  both catalogs, compare positions by site ID as for fixed points.
  Keep the base catalog and append new instances in batch catalog order,
  including unused ones. Reorder their positions by site ID.
- A changing support keeps the base's catalog in order. Append each new
  instance once, in batch catalog order, including unused instances. For
  a shared instance ID, require the same sites and points by local site
  ID. Keep the base's site order for shared instances and the batch's
  order for new ones. Never combine distinct IDs by matching points.
  Both inputs must agree on the presence of cells and the group link.
  For each shared instance match cells by local ID and require identical
  types and ordered local site IDs. Keep the base's cell order there and
  the batch's order in new instances. Recompute the cell boundaries. A shared
  instance has sites in both, or the same reason why it has none. In the second case nothing but the
  ID says that the shape is the same, and where no group names it this library reports that. Where a
  support of one of the two studies has instances and none has a site, and that of the other has sites, the first says nothing of the coordinate count and the
  presence of cells, and the revision has those of the other. If both
  supports have instances and neither has a site, keep the base's coordinate
  count and declare an empty cell collection if either input declares one.
  Keep each instance's reason. No field gains a value on those instances.
- For either catalog keep each base selector and resolve each batch
  selector by instance ID in the combined catalog. On a changing support
  recompute row offsets in the combined row order.
- Row labels keep their roles, but for one that is only `categorical` in the base, as said above. Their categories are matched by
  name, and never by their codes. The revision has the base's dictionary and then the categories that only the batch
  has, in the batch's order, so every code of the base keeps its meaning. Append each batch
  row's category as its code there, in the order of the row IDs, stored as wide as the
  base's codes. The instance IDs of a support that names a group are the codes of its categories, so they change with
  those before the catalogs are compared. The revision is marked when the unmarked rules do not allow its
  dictionary. This holds for group labels too. Where a time names the label as its runs
  (section 2.5.1), this library reports the categories that both have rows of, since these are one run then.
- The revision keeps the base's producer order. Both studies must
  declare the same group references, including absence.
- Mesh labels must match in name, association and support, and have a dictionary in both or in
  neither. Match categories as those of row labels. Require the same category, or without a dictionary the same
  code, at each site or cell ID within a shared geometry. Keep the base order and
  append codes only for new instances of changing supports. Codes without a
  dictionary are int64 in the revision where either input has them so.
- Each constant retains one value. Require identical units, type and
  value bits, including the sign of zero. For every quantity, require the
  same input role, and bounds in both or in neither. The bounds can
  differ where the two ranges meet or overlap. Those of the revision run from the
  lower of the two lower ones to the higher of the two upper ones, and this
  library reports both ranges even if one contains the other. Two ranges
  with a gap between them are refused (R3), since nobody declared the
  gap. Require identical result relationships, including optional
  attributes. Keep the same vector name and direction on each component
  in the base and batch. Both
  sides must agree on the presence and value of `gamut_round_bits` (R3).
- A quantity has one element type in both. Where one of the two has no value at all, only reasons
  why, and both types are floating-point, the revision has the type of the other.
- Row-dependent quantities retain the base's values followed by the
  batch's values for its rows. For each row, align node quantities
  by site ID and cell quantities by cell ID independently. Move the
  whole block of fixed-axis values for each site or cell together.
- Reasons: a quantity missing a value in either input has a plane, the
  base's codes then the batch's, moved block by block with their values;
  the input without a plane contributes zeros. A quantity complete in both
  inputs has none. The inputs need not agree on which quantities miss
  values.
- By default both studies declare the same quantities. With
  `fill_missing_results`, a quantity may be absent from one side if
  the other explicitly declares it as a floating-point `result`. Keep
  its declaration, type and description. For the side without the
  quantity, use that side's rows, supports and fixed axes to determine
  its shape. Store NaN with reason 4 (unspecified) at each such position.
  A row with no sites on a changing support adds no node values. Keep
  every existing value and reason. Keep the base's places and assign
  places to new quantities in batch order where possible (section 2.1.3).
  Report which columns were filled and on which side. Reason 4 alone
  cannot distinguish a filled position from an unspecified gap in an input.
  This choice does not supply inputs, constants, labels, supports or
  axes. A vector present in both must have the same components, named
  alike. The union must satisfy all declaration and relationship rules.
  Refuse a second name for the same statistic of the same quantity and
  method (R3). The choice applies only to new rows, never to late results.
- A batch may include a value or shape without all the components of
  an axis, origin or reference value that it depends on (section 6.4).
  This library reports each such reference by name, the number of
  affected batch rows and one example. Count a row once per reference,
  even if several components are missing or several values depend on it.
  A moving or changing support counts where the row supplies a shape,
  even without a field. A row without a dependent value or shape does
  not count.

A new row may hold exactly the values of an existing one: rows are told
apart by ID, never by value.

What counts as equal depends on what is compared.

| Compared | In a revision or added results | In a request |
|---|---|---|
| Points, reference shapes, axis coordinates | By number, 0 equals -0 | By number, 0 equals -0 |
| Constants | Bit for bit | By number, with the same element type |
| A value that both hold, inputs and position fields included | Bit for bit | Not compared |
| Units, names, categories, descriptions | Byte for byte | Byte for byte |
| Bounds | By number, as this section and section 6.4 say | Not compared |
| What is said of frames, supports in them and reference values | Name for name, absence included, and of a frame its description too | What both say: name for name, and the constants so named by number |

### 6.2 Rules

Each input is first a valid study (section 2), and so is the result.

| Rule | Refused |
|---|---|
| R1 | `r` not greater than the base's revision; a base with `computed_from_version_id` (section 6.4) |
| R2 | an unresolved or invalid choice of distribution marking (section 6.1); a batch with a note, a keyed note, a long name or a description other than the base's, which the revision would drop, unless the caller states the keyed note of the revision; a batch with a `title`, `license`, `references` or `source` other than the base's, or without a `source` where the base has one, unless the caller states that of the revision; a batch with `computed_from_version_id` (section 6.4) |
| R3 | conflicting label declarations, another category or mesh code at the same ID, or group references (including group links that differ or appear on only one side for a moving or changing support), a support, axis, quantity, row label, mesh label or correspondence in one input and not the other (except for missing result columns as section 6.1 allows); a support of another kind, coordinate count (except as section 6.1 allows) or units, different site IDs on a fixed or moving support or within a shared instance, different positions on a fixed support or within a shared instance, different cell IDs, types or ordered sequences of site IDs on a fixed or moving support or in a shared instance, sites of a shared instance in one of the two alone, or another reason why it has none, disagreement on cell presence (except as section 6.1 allows); an axis of the other kind, with other units, or with other coordinates or labels, or the same in another order; a quantity with another input declaration (except bounds that differ as section 6.1 allows), precision declaration, element type (except as section 6.1 allows), units, another association, on another support, or with other fixed axes or the same in another order; a correspondence between other supports, in the other direction, or with another set of pairs of site IDs; another frame, frame or coordinates of a support, component or reference value, or one in only one of the two |
| R4 | a batch with no rows; a batch row ID that is a row of the base |
| R7 | a comparison required under section 6 when the caller requires a strict join |

The batch may list a support's sites, and a correspondence's pairs, in any
order. Match sites by ID within each fixed or moving support or shared instance
and pairs by their two IDs. Supports of equal size are never matched by position. Axes are
never realigned: each matches the base's position by position, as section
6.1 compares coordinates. A duplicate
row or site ID within the batch is refused as it is built (X7).

### 6.3 Publication

Nothing is written unless the inputs compose. For an unmarked revision
the library checks the limits of section 9.3 that grow with the union
(catalogs, sites, rows, samples, values and bytes). It uses the two inputs'
counts before building the revision and refuses a revision over those
limits (X11) before sizing anything for it.

All four operations use the same local publication procedure for a study,
revision, model or prediction.

1. Check the arguments and content before writing. Check for an existing
   destination. A concurrent writer can still take that path later.
2. Create a file exclusively beside the destination. Its name adds
   `.staging-` and eight hexadecimal digits, so allow room for 17 more
   bytes. Read the file back and compare the content, including the
   metadata, supports, axes and each quantity's axes and reasons.
   Compare each quantity's type and all its value bits, including signed
   zeros and NaN payloads. A payload gives no additional reason for
   missingness. For a contract, compare the operation names,
   types, descriptions, ordered inputs, result bindings and dictionaries.
   Compare values by type, shape and content, including all numeric bits.
3. Flush the file. Publish it in one step that refuses an occupied path.
   This uses a hard link on POSIX and a move without replacement and with
   write-through on Windows. Some POSIX filesystems, exFAT among them, have
   no hard links. There the writer takes the path with an empty file, which
   fails if the path is occupied, and moves the new file onto its own empty
   one. An interruption between the two leaves the empty file.
4. On POSIX remove the staging name and flush the containing directory.

Before step 3 succeeds, a failure publishes nothing from this call. The
writer attempts to remove its own incomplete copy. After publication the
call returns success, even if step 4 fails. A revision reports its added
row count only on success. A cleanup failure leaves a notice in the
success message beginning with `published;` and no rule. The notice may
be shortened to fit the message buffer.

An interruption can leave an unpublished, incomplete file under the staging
name or a second name for an already published file. The library does no
automatic recovery. Inspect the destination before retrying. A second call
cannot replace the file at an occupied path. The same `file_id` and revision
can still be declared at another path.

This library publishes to a local filesystem. On a network filesystem
the step may fail after it took effect, or report success for a link
the server did not keep, so after a failure the path may or may not hold
the file; a caller must look before it retries. The library makes no
promise for such filesystems.

"Flushed" means the file, and then the folder, were passed to `fsync`
(`FlushFileBuffers` and write-through on Windows) without an error. That
asks the system to write them to its storage; whether they survive a crash
or power loss depends on the system, the filesystem and the device, and the
library promises nothing beyond it. Neither input changes.

A prediction (section 8) has no parent and its rows are fixed; neither a
base nor a batch may be one (P7).

### 6.4 Adding results

Results can arrive after the study that they belong to. This operation takes
a base and a *results file*, another study that holds results for rows of the base. It writes revision `r` of the
base's lineage with those results added. No row is added or removed, and no
value that the base holds is changed. Either input may be marked or not. The
revision is marked.

**That the two belong together** (R5). Equal declarations and equal inputs
cannot show it: two studies of the same design have them too.

- The results file names the study it was computed from in
  `computed_from_version_id`. The base's `version_id` covers all its rows.
  An identifier in `ancestor_version_ids` covers only the first rows up to
  its count in `ancestor_row_counts`. A row outside that prefix is refused
  even if the caller states that the files belong together.
- An identifier in `added_version_ids` establishes a contribution. The file
  does not say which rows that version held. The caller must confirm that
  the results belong to the base. This library reports that confirmation.
- Without `computed_from_version_id`, or with another id, the operation is refused unless the
  caller states that the files belong together. Examples are results for a study that was corrected
  since, whose old version stands in `derived_from_version_ids`, and for one that went through a file for
  3.0, which has no version ids. This library reports when the join relies
  on the caller's confirmation and names the source version if given.

**What must agree** (R3). Everything that both files hold is compared as
section 6.1 compares it, with three differences. A row of the results file has no category that
the base's row label lacks, except of the role `status`. Every instance of a shared support is one of the base. The
bounds of an input are the base's or narrower ones, since the base's can have
grown. This library reports any difference in those bounds, as for new rows.
The revision keeps the base's `generalisation_group`. The results may
omit it. If present, it must match the base's. Either file can hold
objects that the other lacks.
Values of row inputs, constants and row labels, except a label of role
`status`, are equal for the shared rows, and points and cells for the shared
instances. On a changing or moving support each row selects the same
instance ID in both files. An input field that both hold is equal too, where
the results file has a row. A statement of the caller excuses no
disagreement. An instance that has no sites in the base gets none here. That is a limit of this
operation in this version, and not what the file says: of the codes only 5 says that there can be
none.

**Alignment.** Every row of the results file is a row of the base, and rows
are joined by row ID alone. Instances are matched by instance ID, sites and
cells each by their ID within the instance, axes by position. This holds for
new quantities as for present ones. Values move together with their reasons.

Row IDs determine the match. As a cross-check this library compares the
repeated scalar inputs and row labels other than status and result labels.
If another row in the base shares those values, it reports an ambiguous
pair even when only one of those rows is in the results file. Repeated
fields and arrays are checked against the stated row, but are not used
to search for other matches. If only those inputs are repeated across a
multi-row base, the library reports the missing scalar cross-check.
This check cannot establish the physical identity of a run.

**What is added.**

- A quantity that the base lacks, with its declarations, its frame and its
  reference values. It must be a
  result, and no constant but as said below. Rows of the base that the results file does not have get the
  reason code that the caller names. An int64 quantity, which cannot miss
  values, needs every row.
- A row label of the role `result` that the base lacks, with a code for every
  row of the base. A label misses no row, and later results cannot change a
  code. So add a label when every row has its category.
- Values for places where the base has a reason code other than 5. The code becomes 0.
- What the results file says of a value that both lack, where it says more. The place then has the later of the two
  codes in this order: 4, 1, 2, 3, 5. Nothing is known of a value that is missing for an unspecified
  cause; one that was not observed can have been tried since; one that is withheld is there; and one that
  is not applicable cannot be. Between what two files say, the order in which they arrive
  does not decide the code. The caller's reason for the rows that a new quantity lacks counts as said by the
  file that brings it. Code 5
  against a value or against code 3 is a contradiction, whichever file has it, and is refused (R6). This library
  reports the codes that change, the values that the base had withheld, the codes of the base that stay where the
  results file has another one than 4, and the values that stay where it has 2 or 3. Which of two codes stands belongs to this
  operation and not to the meaning of a file. A later version of it can choose otherwise, and every file keeps its
  meaning.
- Axes, correspondences and fixed and position-field supports with their mesh
  labels that the base lacks. The position fields of a new support are results,
  so they can lack rows as any new quantity can. A changing or moving support that the base lacks needs every
  row.
- Long names and descriptions (sections 2.1.1 and 2.1.2) for objects that have none.
- A frame that the base lacks. Its parent can be one of the base.
- A constant that the base lacks, where a new quantity or such a constant names it as
  a reference value, or a new frame names a vector that it is a component of.

**Frames** (R3). What section 6.1 says of frames, supports in them, components and reference values holds
here too, absence included: of a frame that both files have, its description and all its parts are the same,
and of a support that both have, its frame and coordinates. A results file that puts a quantity
in a frame of the base states the whole frame, with the values of its axes. A new component of a
vector that a frame or a quantity of the base names is refused.

**Values that belong to one result.** Half of a field from one run and the
rest from another are not a result, and neither is a value from one run with the standard
deviation from another. Nothing in the revision would show it.
So where a results file gives a value that the base lacks in a row of a quantity,
it also gives every value that the base has in that row of the quantity, of the
other components of its vector, and of whatever describes one of these (section 2.5.4). A quantity that
describes a value comes with that value. Where that value is missing at a place where the base has something else that
describes it, it comes with that too (R5). The same holds for what a
value depends on for its meaning, both ways and however many steps away: its reference values; the origins and axes of
its frame, of the frame of its support, and of their parents; what each of these depends on itself; and for a quantity
that describes another, what that one depends on, and what a quantity depends on by which it is a derivative. A shape that
a row has for itself depends on what places its frame, and comes with that. A coefficient comes with the pressure that it was divided by, and a pressure that the base lacks comes
with every coefficient of the base in that row that names it. Those are then
compared as any value is. That shows a mix-up where the values differ, and nothing more. On a position-field support that the base has, a file that gives a
position that the base lacks gives every position of that row, and one that gives such a value of
another field there gives every position that the base has in that row.
If newly supplied positions locate values already in the base, this library
names the fields whose values the results did not repeat.

If a newly supplied value or shape depends on an incomplete reference
in the results file, the same report and strict check as for new rows
apply (section 6.1). Repeating a value or shape already in the base
does not count as supplying it.

A value for a place that already has one is accepted when it has the same
bits, counted and reported, and refused otherwise (R6). The direction of an axis in a row may differ from
the base's by up to 1e-6 of its length, as rounding makes it. The base's stays, and this library reports that. The version of
the results file, which has other values, then does not stand in `added_version_ids`. A plane whose codes
are all 0 in the end is left out. The caller can also change, by category,
the status label of rows of the results file. Nothing else changes.

Where only one of the two gives a long name or a description of an object that both hold, it covers
the values of both afterwards. This library reports that, and the same of a note of the base.

The operation reports how many declared inputs, and row labels of other roles than
`status` and `result`, both files hold. With none, no declared input shows that a result is in its row. It also reports the category that the base's status label gives each
row that received values, so that the caller sees a row that still says it
failed.

| Rule | Refused |
|---|---|
| R1 | as in section 6.2: `r` not greater than the base's revision, a base that is itself a results file |
| R2 | an unresolved or invalid choice of distribution marking (section 6.1); a note or keyed note in the results file other than the base's, unless the caller states the keyed note of the revision; a `title`, `license`, `references` or `source` there other than the base's, or no `source` where the base has one, unless the caller states that of the revision |
| R3 | a disagreement on anything that both files hold |
| R5 | files not shown to belong together; a row that the base lacks; nothing to add, which is no new quantity or row label, no value of a result that is present, no code that changes and no status that changes; a new quantity that is an input, or a constant that nothing new names as said above; a row that the version it was computed from did not have, where that is an ancestor; part of a row, or of its shape, as said above; missing rows of a new int64 quantity, or of a new changing or moving support |
| R6 | another value where the base already has one; code 5 in one of the two against a value or code 3 in the other |
| R7 | a comparison required under section 6 when the caller requires a strict join |

## 7. Models

A model is a contract. It declares the inputs and results of each
operation and holds the data an application needs to interpret it.
The same declaration works for a single field, several fields on
different supports, or a mixture of fields, scalars, labels and arrays.

### 7.1 Identity

The root declares `gamut_content = "model"`. The required `file_id`
and `revision` identify the model. A marked model has a `version_id`
(section 2.4.1). It may carry `parent_revision`,
`note`, `marking`, descriptive text and keyed notes as in section 2.3.

Each operation has a name in the contract and an operator type chosen
by the application. The type is 1 to 255 bytes of UTF-8 without NUL.
Compare the bytes exactly. An unfamiliar type is valid. A reader never
resolves it as a command or path.

### 7.2 Interpreting model data

Document the meaning of the operation's entries and the version of
their encoding independently of the model revision. For example, a
producer can store an application-specific file as a uint8 array in
the operation's dictionary. Every byte value from 0 to 255 is data.

Only the application can decide whether it understands an operation
and whether its data are fit for use. Opening, checking or copying a
model never loads application code.

### 7.3 Rules

| Rule | Refused |
|---|---|
| M1 | A model opened as a study or a study opened as a model |
| M2 | An invalid operator type |
| M5 | A model missing `file_id` or `revision` |
| M6 | A model with an unsupported layout, unused declaration (a support no field uses, an axis no quantity uses, a nonconstant quantity or row label no operation binds), missing bounds, missing operations or data groups, invalid description or inconsistent bindings (section 7.4) |

Names, units, shapes, scales and limits are subject to the X rules.
M3 and M4 are not assigned.

### 7.4 Model contracts

Use the same quantity declarations as a study to specify what one or more
operations take and produce. The model supplies no observations. For
example, a profile of length one has shape `[0, 1]`. A scalar has shape
`[0]`. The zero is the number of observations in the file. The second
axis of the profile describes the input a caller must supply for each
observation.

The root has the metadata and identity of section 7.1. The group
`/gamut_operators` holds the operations. Its presence alone cannot
identify a model, since a prediction records its bindings in a group
of the same name (section 8.3). The other members follow section 3. Store `row` and the quantities that use it as contiguous
HDF5 datasets with a fixed row extent of zero. For example, `wall` with
three stations has current and maximum shape `[0, 3]`. The rules for
empty arrays inside `data` are different (below).

A contract can declare
quantities, fixed axes, fixed supports with or without cells, constants
and row labels that name a category. It can also declare position-field
supports (section 2.9.2) and frames, used or not (section 2.11). Each support has at least one site and
carries a field. A node field suffices: cells need no cell field. Every
axis is used by a quantity. There are no correspondences,
mesh labels, precision declarations, generalization group or prediction
attribution. Contracts and predictions have no moving or changing
supports. Models that choose the number of sites or cells need a later
version (section 1.2).

An operation names the inputs it takes, in order, and the results it
supplies. The bindings are the only authority on which quantities are
inputs and which are results (section 2.5.1). Each quantity apart from
constants is either taken by one or more operations or supplied by
exactly one. No result can feed an operation in the same contract.

- A row input has an input role and both bounds (section 2.5.1). A row
  result has no bounds and either no role or the role `result`. A label
  input has the role `categorical`, `design` or `condition` and an
  ordered dictionary. Every such label is taken by an operation.
  Keep unused categories.
- A field names its support, its association with sites or cells and any
  ordered axes. Its place in the operation declares whether it is an
  input or a result. A field result has no bounds and either no role
  or the role `result`. A field input has an input role and both bounds
  or has neither. The same support can carry several fields.
- Only a result can describe another result (section 2.5.4). An
  operation supplying a derivative must take the input named by
  `gamut_with_respect_to`.
- The position fields of a support are either all results, in a model
  that computes the shape, or all inputs, in a model that takes it. Different
  operations can supply different ones. When they are results, no operation
  takes a field on that support, because its geometry is not known yet. Put
  a field that is known on the undeformed shape on a fixed support of its own.
- A constant is available with the declarations. It appears in neither
  the input list nor the result bindings.
- The origin and axes of a frame and the reference values name constants or
  quantities that are inputs or results as all others are. A contract that cannot supply
  an origin or an axis leaves it unsaid.

For example, the shapes `[0, inlet]`, `[0, station]` and `[0, outlet]`
can all be `[0, 3]`. The first and last use site IDs on different
supports. The middle uses a fixed axis. No mapping between positions
follows from the extents.

The group has no attributes. It holds one or more groups,
each named for one operation. Operation names have their own namespace. The
naming rules of section 2.1 still reserve `row` and the prefix `gamut_`.
Each operation group has one child group, `data`, and the following text
attributes, stored as in section 3.

| Attribute | Meaning |
|---|---|
| `type` | Operator identity as in section 7.1. |
| `repr` | Optional description, 1 to 4096 bytes. |
| `inputs` | Distinct input names in the order the operation takes them. |
| `results` | Distinct result quantity names. |
| `outputs` | One output key for each result, paired by position. |

`inputs`, `results` and `outputs` each join 1 to 256 names with `/`. Output
keys are names as in section 2.1. Two results can share a key, for
example a prediction and its standard deviation. Reordering the pairs
leaves the binding unchanged. Reordering the inputs changes the contract.
Neither order follows from the order of datasets, or from any array
inside `data`.

Each `data` group holds a dictionary under the [model data
codec](../../SPEC.md#12-model-data-codec) of `gamut/1`, with the additions
below. An empty group specifies that the operation has no stored parameters.
No entry at its top level may use `type`, `inputs` or `repr`. Child groups
hold nested dictionaries. Each array has its own dimensions in the same
group. The dimension on zero-based axis *i* of array *A* is `gamut_A_d<i>`.
For example, a 2 by 2 array `weights` uses `gamut_weights_d0` and
`gamut_weights_d1` in that order. Neither dimension holds values. Only
the array's `DIMENSION_LIST` attribute is present. Section 3.2 gives
the storage rules, including the rule for an empty operator array.
For unmarked files see section 9.2.

A dictionary key is a name as section 9.3 of `gamut/1` defines it that does
not begin with `gamut_` (E8), of at most 128 bytes (X3). Any other name can be a
key, `row` included. Count `data` as the first level. For a marked file,
nesting deeper than the reader's budget gives V2 (section 5.1). A key
occurs only once per dictionary. A scalar key cannot
be an HDF5 or netCDF layout attribute (`CLASS`, `NAME`, `DIMENSION_LIST`,
`REFERENCE_LIST`, `DIMENSION_LABELS`, `_Netcdf4Dimid`,
`_Netcdf4Coordinates`, `_nc3_strict` or `_NCProperties`).

Store scalars as scalar attributes. Use little-endian numbers. For a string,
use fixed-length UTF-8 with NUL padding, sized to its bytes. Empty text
occupies one NUL. A null occupies the five bytes given in section 12 of
`gamut/1`. A string has at most 65504 − 8⌈(n + 1)/8⌉ bytes, where n is the
byte length of its key. A string list pads each item with NUL to the stored
width. This library stores the longest item's byte length, or 1 when every
item is empty. A reader also accepts a wider list. In a marked file the
stored width is at most 2²⁶ bytes, since an item fits one chunk (X11).

A stored array has one to 32 axes. The int8 encoding
represents a boolean for both scalars and arrays. Any value other than 0 or
1 fails E18, the `gamut/1` rule for model data the codec cannot represent.
An operation can also store a uint8 array. Every value from 0 to 255 is a
raw byte. A scalar cannot be uint8. A `gamut/1` model cannot represent
unsigned byte arrays.

The operator's dictionary has no missing-value convention. Preserve
every numeric bit, including the sign of zero, NaN payloads, infinities
and values equal to a netCDF default fill value. For example, the
int32 value −2147483647 is data. Disable automatic masking when reading
these arrays through netCDF. Only the application can interpret such
values. The model's declared quantities and bounds still obey X8.

Count dictionary entries and bytes across all operations together,
separately from the layout, for the budgets of section 5.1 or the
limits of section 9.3.
Count one entry for every key at every depth, including a key for an empty
array or a nested dictionary. Exclude the `data` groups themselves and
dimension scales.

Count each key's UTF-8 bytes and the following bytes for its value.

| Value | Bytes |
|---|---|
| Boolean | 1 |
| Integer or floating-point number | 8 |
| Null | 5 |
| Text | UTF-8 byte length, or 1 for empty text |
| Array or string list | Element count times stored element width, including padding |
| Dictionary | Its entries, counted once by these same rules |

The stored type, shape, input order, output bindings, category order
and stored values all belong to the model. An unknown type remains
inspectable.

Use `gamut_exchange_open_contract` and `gamut_exchange_contract_view`.
The view and all its members belong to the open handle. Inspect the
quantities and labels through its layout. Identity belongs to the model
alone. To write the entire contract to a new file, pass the view to
`gamut_exchange_create_contract` before releasing the handle. Opening or
copying a contract does not run it.

## 8. Predictions

A prediction is a study with a statement of origin. One model contract
and one query supply the declarations and input values. An application
supplies every result. For example, a temperature field on an inlet,
an ambient temperature and a material label can be the inputs for a wall
profile and a total force. The application may use a different evaluator
for each operation.

### 8.1 Matching the query

A request takes an open contract, a valid query study, an ordered list of
row IDs, and a new result `file_id` and revision
(`gamut_exchange_prepare_request`). Every refusal below is P2 unless it
names another rule.

- **Identity.** Both sources have a `file_id` and a `revision` (P1). Their
  pairs differ (P1). Two revisions of the same ID qualify. The result's
  `file_id` differs from both source IDs, whatever the revision (P5).
- **Versions.** The prediction records the `version_id` of each
  source that has one (section 8.3). The sources stay distinct by P1
  whatever their version ids.
- **Marking.** The request and prediction carry the common marking of the
  model and query, or none if both omit it. The caller may choose
  the output marking when preparing the request, as in section 6.1 (P4).
- **Rows.** Request at least one row of the query and each row at most
  once (P3). The request keeps the caller's order.
- **Inputs.** The inputs are the union of the `inputs` of all operations,
  each taken once. A prediction answers every result of every operation
  (section 8.2). Each input is a quantity or row label of the query with
  the same name.
- **Input quantities.** The query quantity has the contract's association,
  support name, ordered fixed axis names, element type and units. Its
  vector name, direction and frame are the contract's, or all are absent
  from both. It may omit the role. A role it gives equals the
  contract's. The role `result` counts as none here: what one model gives another can take.
  Its bounds are its own and are not compared. If the contract gives a field input no role, the
  query may give it any role, and the prediction has the
  contract's declaration. `gamut_round_bits` or `gamut_run_group` on the
  query quantity is refused, even where the study rules allow it. A
  relationship on it is not carried into the prediction, and this library reports that. Every
  value on the requested rows is present (P8). Missing values on other
  rows are ignored.
- **Input labels.** The query row label has the contract's role. Its categories are matched by name,
  whatever their order, code width or form (section 2.5.7). A requested row
  has a category that the contract has, and the request has the contract's code for it. The role `categorical` in the one agrees with
  `design` and `condition` in the other, and the role `result` in the query with each of
  them: what one model finds another can take.
- **Supports.** Each support of a field input has the contract's kind in the
  query, fixed or position-field. Its
  coordinate units, width and ordered site IDs equal the contract's. The
  points of a fixed support equal the contract's by numeric equality, without tolerance;
  positive and negative zero are equal, as in section 6.1. A position-field
  support has the contract's position vector, and its position fields are
  inputs. Another reference shape is no disagreement, since it gives no
  position. The library reports it, and the prediction has the contract's.
  The support has cells
  exactly when the contract's support has them, with the same cell IDs,
  types, offsets and site IDs in order. This applies even for a field on
  sites.
- **Frames.** Of each frame that both files have, of the frame and the
  coordinates of each support of an input, and of the reference values of each
  input, what both state is the same: names byte for byte, and of an origin, an axis
  or a reference value the constants so named by number, with the same
  element type, units, direction and frame. A name that is a constant in the one and varies by row in
  the other is a difference, as are two descriptions of one frame. No option of the request excuses one.
  Report what only one file states, including a description that only one
  gives for a shared frame. The rule for an undescribed root appears below.
  When publishing a prediction, compare the values the model computes
  with those the query gives for the same rows. This applies to what
  an input depends on (section 6.4) and to each shared frame that places
  a support or a quantity of the model, including its parents. For an
  origin or axis supplied in part as input, compare the rest of that
  vector too. An unused frame alone does not make a result an input.

  For an origin or a reference named by `moment_center`, report any
  numerical difference. Positive and negative zero agree. Compare
  integers without rounding them to floating point. For other references
  and for directions, report a difference when its length exceeds 1e-6
  times the larger length. For scalars use absolute values. Zero agrees
  only with zero. Use the components present in that row. A row
  missing any component is reported separately, even when the available
  components agree. The library reports the counts and a row of largest
  difference, absolute for positions and relative for other values.
  The library ranks distances in float64, reporting the first tied
  row in request order. This rounding never decides position equality.
  A reference that names a single component uses
  that scalar alone, even if a measurement refers to its whole vector.
  Strict mode refuses either a missing value or a
  difference outside this tolerance. The absence of the whole column
  makes no numerical claim.
  Inputs still bind by column name. For a vector used to define a frame
  or reference, match its components by vector name and unsigned direction
  and compare their signs. A conflict between the column name and this
  pairing, or a different set of directions for the same named vector,
  is a disagreement. So is using the same vector for different axes
  of the same frame.
- **Components without a frame.** A component that names no frame is compared
  as one along the frame of its support. If only one file gives the support
  a frame and its coordinates are `x`, `x/y` or `x/y/z`, the request assumes
  the same frame for both. Equal point coordinates alone cannot establish
  this. Report the assumption and refuse it in strict mode. For other
  coordinates, refuse a component that depends on this assumption.
- **Axes.** Each fixed axis of an input has the contract's kind, units and
  number of positions. Coordinates compare by numeric equality, with
  positive and negative zero equal. Labels compare byte for byte, in order.
- **Nothing else is realigned.** Sites, cells and axis positions
  are matched in stored order, never by value or extent.

The query as a whole is a valid study (section 4.1). The request ignores
everything else in it, except as said below. This includes quantities and labels no operation takes,
even when one shares a name with a result. It also includes mesh labels
and correspondences, supports and axes that no input uses, frames that the
contract does not have, the
generalization group, metadata other than `file_id`, `revision` and
`marking`, and any prediction attribution. Constants, and the supports and
axes used only by results, come from the contract.

The request is refused (P2) if the query gives a different value or direction
for a constant, or a different support or axis used only by results. With
`use_model_constants`, the caller explicitly chooses the contract's declarations
for these differences. The library reports them, even in strict mode. This
choice does not override the checks on inputs.

The library reports the following differences and refuses them in strict mode (P2):
inputs outside the contract's bounds, declared inputs and
constants of the query that the contract does not know or gives as results, constants of the contract that the query
does not state, a standard deviation, quantile or derivative that the query gives of an input (even under the name of a model output), reference shapes that differ, long names and
descriptions that differ or that only the query gives, those of the results' supports and axes included, what
only one of the two says of a frame, of the frame of a support or of what an input
was made with. For each frame common to the query and the contract, follow
the parents to the root. If neither file describes that root, report the
assumed orientation and refuse it in strict mode (P2).

It also reports, and never refuses, the status of the requested rows, inputs
that are results in the query, since what one model computes another can take, long names and descriptions that only
the contract gives, its note, and results that the query holds under the
names of the contract's with other units, another place or other words.
For these independent results, the report includes long names and
descriptions given by only one side, in either direction.
It reports unused categorical row labels and compares independent results
by vector and direction even when the columns have other names. A
difference in the reference values of a measurement is reported when
the answers are supplied. Where only the measurement depends on them,
that difference does not prevent publication, even in strict mode.

Each selected input has the contract's declaration, including a row input's
role and bounds, and the query's values for the requested rows, with
their element type and bits. Supports and axes keep the contract's stored
coordinates, including the sign of zero. Bounds describe the model domain.
Selection keeps observations outside them, and the prediction does not say so:
compare its inputs with their bounds.

### 8.2 The request and answers

`gamut_exchange_request_view` exposes the selected inputs as a read-only
study with the contract's declarations, the requested rows in caller
order, their supports and axes, and the contract's constants. It has no
file identity. The request also holds the three identities and a
description of each expected result, without values, in the quantity
order of the contract layout.
The request owns this snapshot. Both source files may be closed. An
application that needs the operation data must read them before
releasing the contract. The study has the contract's frames and
reference values. It lacks an origin, an axis and a reference value that an
operation computes. The prediction has them.

Publishing (`gamut_exchange_publish_prediction`) takes the row IDs and
exactly one answer for every result of every operation (P9). Answers may
arrive in any order within the call. Identify
each by its **result name**. An output key can serve several results.
Check each answer against the request before reading its values.

- Row IDs are in the requested order. For a field, supply the site or
  cell IDs in the order of the declared support. A row quantity has no
  entity IDs.
- Units, element type and each dimension's role, name and extent agree.
  Keep singleton and zero-length dimensions. The element count equals
  the product of the extents. Supply values in C order.
- Every value is present, finite and different from the netCDF default
  fill value for its type. Ordinary study rules still apply.

An application can correct a refused answer and retry on the same
request. A successful call publishes a complete study under section 6.3.
Neither source changes.

### 8.3 What the prediction records

The prediction has the result identity, requested rows, selected inputs,
constants, results and the supports and axes they use. All quantities
follow the contract. There are no missing values or reason planes.
The prediction has no parent revision. In a marked prediction the
application may supply a note, keyed notes, `title`, `source`,
`license` and `references`, for
example its own name and version in `source`. Its objects have the long
names, descriptions and places of the contract, and it has the frames
and reference values of the contract. A reader can inspect it and write
an unchanged copy. A builder cannot edit it or use it as either side
of a revision.

Record both sources with four root attributes. `gamut_model_id` and
`gamut_query_id` are text. `gamut_model_revision` and `gamut_query_revision`
are positive int64 values. In a marked prediction the text
attributes `gamut_model_version_id` and `gamut_query_version_id` name the
`version_id` of each source that has one. One that is absent is not recorded:
the source had none, or the prediction was once written for 3.0. Under `/gamut_operators/<name>`, keep each operation's `type`,
`inputs`, `results` and `outputs` as in section 7.4. Omit `repr` and the
`data` group. A prediction is a study, so it has no `gamut_content` marker.

The bindings identify the prediction's inputs and results, as in a
contract (section 2.5.1). An input keeps the role and bounds that the
contract gives it. A field without a role is an input when an operation takes
it, although the study rules alone would store it as a result.

A reader checks the record against the study without opening either
source. A study with attribution is valid only when all of the following
hold (P7 unless another rule is named):

- Each source `file_id` is 1 to 255 bytes of UTF-8 without NUL, and each
  source revision is at least 1. The two source pairs differ (P1).
- The study has its own `file_id` and `revision`, differing from both
  source IDs (P5), no parent revision and at least one row. For the
  metadata allowed on an unmarked prediction, see section 9.1.
- It declares only what a contract may declare (section 7.4): fixed and
  position-field supports, each with a site and a field; every axis used; row
  labels with a role that a label input can have; a quantity's role other than `result` only
  with both bounds. It has no correspondence, mesh
  label, generalization group, precision declaration or reason plane.
- Its bindings meet the binding rules of section 7.4 against the study's
  own quantities and labels. An invalid operator type is P7 here.

The record is the producer's claim. It cannot establish which software
ran, check the calculation, or detect values permuted behind unchanged
IDs. On success, `gamut_exchange_attribution_view` sets `*out` to a
borrowed pointer to the source pairs and bindings for a prediction, or to
NULL for an ordinary study.

### 8.4 Rules

| Rule | Refused |
|---|---|
| P1 | Missing query identity or identical source pairs |
| P2 | An absent input or disagreement in a declaration, support, axis, constant or label under section 8.1 |
| P3 | An empty row selection, an unknown row or a repeated row |
| P4 | An unresolved or invalid choice of distribution marking (section 6.1) |
| P5 | A result ID used by either source |
| P6 | A missing, nonfinite or default fill value in an answer |
| P7 | Attribution incompatible with the study, a builder edit, or a revision using a prediction |
| P8 | A missing value in a selected input |
| P9 | An absent, repeated or unexpected result, or a mismatch in units, type, dimensions, IDs, order or count |

An incomplete set of source attributes is a layout error (X2).
Apply the contract's format limits to the complete request, including
its expected results (X11). Use section 5.1 for a marked contract and
section 9.3 for an unmarked one. Check the resulting prediction under
its own file version.

## 9. Unmarked files (version 3.0)

Use section 1.2 to identify the file version before interpreting its
contents. For a file with no marker, the
[specification distributed with Gamut 3.0.2](https://github.com/bijective-systems-org/gamut/blob/d18bbd64d56e10b20ee6299cfced52e23b6dbd5f/formats/gamut2/SPEC.md)
governs file validity and meaning. Where this section expressly clarifies
that edition, follow the clarification. For an unmarked file these rules
take precedence over the 3.1 rules for reading and writing in sections 1 to 8.

The version of a source file does not select an earlier implementation
of a join or a prediction request. Apply sections 6 and 8 to the operation
and validate each input and the output under its own file version.

### 9.1 Declarations and values

- **Identity and metadata.** Ordinary `file_id`, `revision`, `parent_revision`
  and the metadata of section 2.3 retain their meanings. There are no
  version ids, origin lists, `created` or `written_with` (section 2.4.1).
  A prediction still names the model and query by file ID and revision
  and records the operation bindings. It has no parent revision, note,
  keyed notes, `title`, `source`, `license` or `references`.
- **Names and order.** Objects have no `long_name`, `gamut_description`
  or `gamut_order` (sections 2.1.1 to 2.1.3). An operation in a model
  can still have its `repr`. Readers list supports, axes, quantities,
  correspondences, row labels and mesh labels in byte order of their
  names. The 3.0 edition left the listing order of label collections
  open. Preserve the declared order of axes, positions, sites, cells
  and categories.
- **Units.** Version 3.0 required units but did not specify how to express
  a mixture of units within one array. Preserve the declaration.
  `1` means dimensionless. It is never evidence of mixed units.
- **Categories.** Only inline dictionaries are available. Use the
  `gamut_labels` rules of sections 2.5 and 2.5.2. A row label has role
  `group`, `categorical`, `split` or `status`. Only a `categorical`
  label can be a model input.
- **Roles.** A quantity can declare an input role only on a row scalar
  or array. A field has no role or bounds, even when bound as an input
  by an operation. There is no explicit `result` role. Version 3.0
  used `design` for what varies in the design and `condition` for the
  operating conditions. See section 2.5.1 for the ambiguity this leaves
  for numerical settings.
- **Relationships.** Statistics and derivatives describe results alone.
  The method of a statistic, if present, occupies 1 to 255 UTF-8 bytes.
  There are no reference values (section 2.5.8). The 3.0 file rules
  do not require a reader to report duplicate relationships.
- **Components.** Only a node or cell field can declare a component.
  It gives both `gamut_vector` and `gamut_component`, or neither.
  The component is `x`, `y` or `z`, without a sign, naming an existing
  coordinate of the support. There are no frames or named coordinates.
  The physical sign conventions and the order for returning a vector as
  an array in section 2.5.5 were not specified in version 3.0.
- **Geometry.** A support is fixed, moving or changing. Every instance
  of a changing support has at least one site. A fixed support may be
  empty. Contracts and predictions have only fixed supports, each
  with at least one site and a field. For a moving support, use the
  shape `[gamut_instances_S, S, D]` from the 3.0 layout table. The
  coordinate count is the last dimension. The reference to the second
  dimension in the 3.0 text applies only to two-dimensional arrays.
- **Missing values.** A reason plane belongs only to a quantity. Codes
  0 to 4 have the meanings of section 2.6. Any other code fails X12.

### 9.2 Storage and validation

A writer keeps to HDF5 version bounds `H5F_LIBVER_EARLIEST` through
`H5F_LIBVER_V110` for compatibility with HDF5 1.10. A reader need not
inspect structure versions. The version and layout checks of section 3.2
do not apply. A file that the reader's HDF5 cannot open fails X1.

- Study value datasets are contiguous, unfiltered, fixed in size and keep their
  values in the file. The HDF5 fill status (`H5Pfill_value_defined`) is
  undefined, default or user-defined. In the last case the fill must equal
  the netCDF default for the dataset's type (sections 2.2, 2.6 and 2.10.1).
  Any other explicit fill fails X5. A value dataset with one or more
  elements has its storage allocated (`H5Dget_space_status` gives
  allocated). Otherwise HDF5 can return fill values for a dataset
  that was never written. A contiguous dataset is allocated
  whole, so a region of an allocated one that was never written cannot be
  told from one written; the reader does not try.
- Operator arrays are unfiltered and store their values in the file.
  A nonempty one is contiguous with fixed extents and fully allocated
  storage. An empty one is chunked.
  Only its zero extents and their dimension scales are unlimited.
  Neither the array nor its scales can declare a custom fill value.
  A dimension without a variable can use chunks but holds no data.
- A dimension scale may carry `REFERENCE_LIST`, the reverse index of
  attached variables. Its entries pair an object reference with an
  integer, as HDF5 writes them (X6). Use the forward attachments to
  decide the axes.

Validate the whole file before returning any content. The storage
violations above fail X5, except where another rule is specified.
The absence of a version marker does not permit an extension to the
3.0 layout.

### 9.3 Limits

These limits are part of the format of an unmarked file. A writer never
exceeds them. A reader accepts every otherwise valid file within them and
refuses a file beyond them (X11). Names, units and metadata have the
lengths of sections 2.1 to 2.3.

This library reads an unmarked file into memory. The limits bound the content
of the file. Holding the decoded values can take more memory.

| Limit | Value |
|---|---|
| rows | 2²⁴ |
| site IDs per support, summed across instances for changing sites | 2²⁴ |
| stored cells per support | 2²⁴ |
| site references per support | 2²⁸ |
| instances per moving or changing support | 2²⁴ |
| product of nonzero extents of a moving support’s positions | 2²⁸ |
| sampled sites per changing support | 2²⁸ |
| sampled cells per changing support | 2²⁸ |
| supports, correspondences, axes | 64 each |
| positions per index or coordinate axis | 2²⁴ |
| labels per label axis | 256, each 1 to 64 bytes |
| fixed axes per quantity | 8 |
| row labels, mesh labels | 64 each |
| quantities | 1024 |
| values per array | 2²⁸ |
| product of an array's nonzero extents (for a quantity rows, sites or cells, and fixed axes) | 2²⁸, even when another extent is 0 |
| bytes of numeric content, counted as below | 2³¹ |
| dictionary entries across all operations (section 7.4) | 2¹⁶ |
| bytes of dictionary keys and values across all operations (section 7.4) | 2³¹ |
| root links | 4096 |
| attributes per object excluding keyed public notes and dictionary entries | 16 |
| keyed public notes at the root | 1024 |
| bytes of note keys and values together, counting UTF-8 bytes of text (0 for empty text) and 8 per number | 2²² |

A quantity has at most 10 axes. Its nonzero extents are multiplied with a
check at every step, so no count overflows whatever their number and
order. An extent of 0 leaves the quantity without values but bounds
nothing: the same nonzero product is refused wherever the 0 stands. The
row count is one extent of a dense quantity. For a changing support the
packed sample count replaces the row and site or cell extents. The bound also
applies when there are no rows. A builder decides the shape before it reads any value,
and a revision decides the shape with its added rows before it builds
anything.

The byte limit counts the numeric content of a study. Count 4 bytes per
float32 value, 8 per float64 or int64 value and 1 per reason code. Count
8 bytes per row ID, 8 per site ID, 8 per coordinate of its point, 8 per
axis position and 16 per pair. The four vectors of section 2.9 count
8 bytes per entry. On a moving support count site IDs once, every
coordinate of every instance, 8 bytes per instance ID and 8 per selector.
Cells count 8 bytes per ID, offset and site reference and 1 byte per type.
Count 8 bytes per row or mesh label code, including int32 codes. Mesh
labels count once regardless of row count. On a changing support with
cells also count 8 bytes per entry in the cell geometry and cell sample
offsets. Names, category text and metadata strings have separate limits.

The library applies the byte limit before writing a study, before building
a revision and as a file is read. Peak process memory can be higher because
the library, HDF5 and the caller each hold buffers of their own. A builder
keeps a study within the byte limit after every call. Setting the rows or
adding a support, axis or correspondence checks the caller's counts before
copying arrays. New rows replace the old ones in the count. The builder
checks a quantity's shape at declaration and checks the total again when
adding the quantity to the study (section 2.8). A refusal leaves the study
unchanged (X11).

A contract or prediction binds one to 64 operations. A contract's
dictionaries have at most 64 levels, including `data` (E26). An
operator array has one to eight dimensions. The product of its nonzero
extents is at most 2²⁸ (X11). The 2²⁶-byte limit on the stored width
of a string-list item does not apply. Count dictionary entries and
bytes, including string padding, as in section 7.4, separately from
the layout.
