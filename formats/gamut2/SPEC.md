# gamut/2: coupled-study exchange

Gamut 3.0.0 implements two file formats. This document defines `gamut/2`.
A caller chooses the format explicitly when creating a file. Reading a
`gamut/1` file leaves it in its original format (section 1.2).

**Definitions taken from `gamut/1`.** Where this document cites `gamut/1`,
it means the [SPEC.md](../../SPEC.md) distributed with this document in the
Gamut 3.0.0 release. It uses that edition's name characters (section 9.3,
without its reserved root names), model data codec (section 12), units
grammar (section 13) and cell types (section 15), and rules E1 and E18
(section 16). Later editions of that document do not change `gamut/2`.

**What is normative.** The file rules define which files are valid. Every
reader and writer follows them. They are sections 1 to 5, section 7,
section 8.3 and rules P1, P5 and P7 as section 8.3 applies them, except
for paragraphs on library calls.
Sections 6.1, 6.2, 8.1 and 8.2 and the other P rules define the revision
and prediction operations. They bind any implementation of those operations and add no
condition for a file to be valid. Paragraphs that name C calls or describe
builders, and section 6.3, describe this library and are informative.

## 1. What a file holds

A study has zero or more rows (cases), each identified by an int64 row ID.
The following declarations describe the rows and their observations.

- **supports** give the sites for a field. A fixed support has the same
  sites and positions in every row. A moving support keeps the sites
  and selects their positions per row (section 2.9.1). A changing
  support selects the sites themselves (section 2.9). Each site has an int64 ID and a point of
  one, two or three float64 coordinates. The coordinate count and unit
  belong to the support and apply to every instance, even in an empty
  catalog. Other supports can have different counts and units.
  Each kind can also declare cells (sections 2.9 and 2.10).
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
  file.
- **metadata** (all optional): a `file_id`, a `revision`, the
  `parent_revision` this file derives from directly, a `note`, a
  whole-file `marking`, descriptive fields and keyed public notes (section 2.3).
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

`gamut/2` is closed. This document lists every object, attribute, value and
limit that the format allows. A reader refuses anything else (X2, X11).
There are no minor versions.

This document defines validity and meaning. Any disagreement in the
library is an implementation error. For at least two years from the
release of Gamut 3.0.0, every file Gamut writes as `gamut/2` must also
open with the original 3.0.0 reader and have the same meaning there.
A change that a conforming reader would refuse or read differently
needs a new `format` value.
Examples are compression, a new statistic, a raised limit and contracts on
moving or changing supports.

A `gamut/1` reader refuses a `gamut/2` file under its major-version rule
(E1). A `gamut/2` reader refuses a `gamut/1` file with X1. This format
defines no conversion from `gamut/1`. A converted file is a new artifact
with its own identity, valid or invalid by this document alone. The
library's migration tool documents its own mapping, which is not part of
the format.

## 2. In-memory model and validation

One validation decides a study. The library applies it before every write
and after every read, so a file that reads is one the writer could have
written.

### 2.1 Names

Supports, axes, quantities, row and mesh labels and correspondences share a namespace with
each other and with `row`. A name is 1 to 128 bytes, uses the characters
that `gamut/1` section 9.3 allows, does not begin with `gamut_` (reserved
for layout), and is not `row`. The other root names that section reserves,
such as `mesh`, are legal here. A legal name never holds `/`, which joins
lists of names in one attribute (section 3).

### 2.2 Values

- Row IDs: int64, nonnegative, unique. They are never converted to
  floating point; IDs above 2⁵³ round-trip exactly.
- Site IDs are nonnegative int64, unique within a fixed or moving support or within
  one instance of a changing support. A fixed support may have no sites.
- Points and axis coordinates use float64. A quantity uses float64,
  float32 or int64, even when empty. Every present floating-point value
  must be finite. Preserve the sign of zero and every bit of an integer.
- Reserve the netCDF default fill value in each type. This keeps ordinary
  readers from masking a measurement. Neither float type may contain
  `0x1.ep+122` and int64 may never contain -9223372036854775806.
  A missing float is NaN with a reason (section 2.6).
- Units: 1 to 255 bytes, parsing by the units grammar of `gamut/1`
  section 13 (`1` for dimensionless). Wherever units must agree, they
  compare byte for byte. For example, `m/s` and `m s-1` differ.
- A node or cell quantity names an existing support. Its fixed axes are
  existing axes, at most 8, none twice. It holds the product of all its
  extents (rows, sites or cells, fixed axes) as values, and the product of its
  nonzero extents is at most 2²⁸ (section 5).
- A correspondence names two different fixed or moving supports and holds 1 or
  more pairs; every ID exists in its support, and no ID appears twice on
  the same side (the claim is a partial one-to-one map).

### 2.3 Metadata

- `file_id`: 1 to 255 bytes of UTF-8.
- `revision`: int64 >= 1; needs `file_id`.
- `parent_revision`: int64, 1 <= parent < revision; needs `revision`. It
  names a revision of the same `file_id`.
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
`gamut_note_<key>`. Section 5 bounds the whole set.

### 2.4 Identity

A `file_id` and revision identify one artifact by the producers'
convention only. The library refuses the collisions it can see locally (an
occupied path, the pairs it compares within one call, P1 and P5) and keeps
no registry, so it does not check global identity. Whoever declares an
identity on a new study or model is responsible for it.

A study read from a file is a snapshot of that file, and its handle is
read-only: the builders refuse it, with no rule, so it is not edited and
written again under the identity it was read with. It may be inspected,
written to a new file unchanged, and used as a revision's base or batch, a
query, or a model's layout. A study made empty and built stays changeable
until it is released.

### 2.5 Fixed axes

An axis is one named space of positions, numbered from 0 in the
producer's order. It means what its kind and positions say, never what its
length suggests: two axes of the same length are different axes, and an
axis of length 1 is still an axis.

- An index axis has 0 to 2²⁴ ordered positions numbered from zero.
  Use it for an array whose producer gives only a length. It carries
  neither coordinates nor labels, and has no units.
- A coordinate axis has 0 to 2²⁴ coordinates, float64 as section 2.2,
  unique (0 and -0 are equal), and units as section 2.2.
- A label axis has 0 to 256 labels, unique, each 1 to 64 bytes and a legal
  name as section 2.1 (it may begin `gamut_` or be `row`: a label names no
  object). It has no units.

A quantity's axes are identified by name; it cannot use one axis twice,
so two occurrences of the same space (a matrix over one component set, for
instance) need two axes. Any number of quantities share an axis, and an
axis no quantity uses is allowed.

### 2.5.1 Inputs

A producer can give a complete row quantity one role. Use `design` for
what varies in the design, `condition` for the operating conditions and
`time` for the time of an observation. Time has one value per row. The
other two roles allow a scalar or an array. Node and cell fields and
constants take no role. Declaring a role never selects a row for training.

An input with a role can have a lower and an upper bound in its own units.
Give both as float64 values meeting section 2.2 with lower ≤ upper, or
neither. For an array the bounds apply to each entry. They describe the
producer's domain. A reader returns observations outside that domain
unchanged.

In a study without prediction attribution, a row quantity with a role is
an input. Every other row-dependent quantity, including every node and
cell field, is stored as a result. This classification decides only
which declarations a quantity may carry. A result may have a reason plane
(section 2.6), a relationship (section 2.5.4) and a precision declaration
(section 2.5.6). An input has none of these. The classification says
nothing about how a model uses the quantity.

In a model contract and in a prediction, the operation bindings alone
decide which quantities are inputs and which are results (sections 7.4
and 8.3). A field that an operation takes is an input there. A row input
in a contract or prediction has its role and bounds. A field input has
neither.

### 2.5.2 Row labels and groups

Each row label has a name, a role and an ordered dictionary. Every row
has a code, the zero-based position of its entry in the dictionary.
A dictionary holds 1 to 256 distinct entries with the same name and
length rules as a label axis. Keep the order, including unused entries.
An empty study still declares the dictionary. A row label has no units.

| Role | What the producer declares |
|---|---|
| `group` | Observations that belong together, such as steps in one run |
| `categorical` | A category such as the solver or operating mode |
| `split` | Membership in a partition such as a training or test set |
| `status` | The state of an observation, such as converged or failed |

A study may have at most one status label. It may name a group label
in `generalisation_group` to identify the groups intended to be held out
together. A time input may name a group label in `gamut_run_group`.
The rows of a run need not be adjacent. The two group references may
differ. A split or status is a producer declaration. The library neither
assigns a partition nor filters the rows.

### 2.5.3 Study constants

A constant holds exactly one value even in a study with no rows. Its
rank is zero. It has units and a numeric type, with no support, fixed
axis, input role, bounds, relation or missing value. Use its typed value
directly. A request for a row block of a constant is invalid.

### 2.5.4 Relationships between results

A result (section 2.5.1) may describe another result by name in
`gamut_of`. In a model contract or a prediction, both must be bound as
results (section 7.4). The two results must be
distinct and have the same association, support and ordered axis names.
The target must have no relation of its own. Resolve names against the
whole study, regardless of declaration order. Use exactly one form.

- For a standard deviation, set `gamut_statistic` to `std`. Every
  present value must be nonnegative. For a
  quantile, set it to `quantile` and supply `gamut_q`, a probability
  strictly between 0 and 1. Only quantiles carry this attribute.
  Both statistics require the same units string as their target.
  Either may give a `gamut_method` of 1 to 255 UTF-8 bytes with no NUL,
  CR or LF.
- For a partial derivative, set `gamut_with_respect_to` to the name
  of an input with shape `[row]`. The producer supplies the derivative's
  units. No statistic, probability or method accompanies it.

The declaration records what the result describes. The reader checks
names, shapes and declarations. It never estimates the statistic,
differentiates values or infers a relationship from a name.

### 2.5.5 Vector components

A field may declare the vector it belongs to and its direction. For
example, a solver's `u` and `v` can name the same vector `velocity` and
the directions `x` and `y`. Each remains an ordinary field. To find a
component, look up the declaration, independently of field names and
storage order.

- Give both `gamut_vector` and `gamut_component`, or omit both. The
  vector name follows section 2.1. It groups fields within the study
  and does not refer to another object.
- Only node and cell fields may be components. In a model contract,
  bind each component by its quantity name as an input or a result
  (section 7.4). Use `x`, `y` or `z` for the first, second or third
  coordinate of the support.
  The coordinate must exist.
- Fields of one vector share a support, site or cell association,
  ordered list of fixed axes and units. Each direction may occur at
  most once. A vector may have just one component.
- Each field retains its own numeric type, missing reasons and result
  relationship. An uncertainty about `v` describes that field. It does
  not inherit `v`'s vector declaration.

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

- No plane means every value is present. A plane holds at least one
  nonzero code: an all-present quantity has one form, without a plane, so
  the reader refuses both an empty plane and one containing only zeros
  (X12). A builder given only zeros omits the plane.
- The plane is the one authority on which values are missing. A present
  value is as section 2.2 says (X8); a missing value is NaN, of any payload
  (X12); an infinity is never valid. A NaN with code 0, or with no plane,
  is refused, never read as missing (X8); a nonzero code beside a number is
  refused (X12). Values and reasons that disagree are refused, so neither
  is silently dropped.
- Any other code, including 255 (netCDF's default fill value for ubyte),
  is refused (X12).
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
before choosing a block call. All calls copy from a study in memory.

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
- A refused selection, or an output too small for the block, writes no
  output. The shape can be read alone to size the outputs.

### 2.8 Supplying a quantity in parts

Use `gamut_exchange_add_typed_quantity` for a whole row or node quantity.
A support name always declares a node field in this call. Supply a
cell field whole with `gamut_exchange_add_cell_quantity` (section 2.10).

Only float64 row and node quantities can be supplied in consecutive
blocks. The core holds the result in memory and publishes the same
file layout as a single array write.

1. `gamut_exchange_begin_quantity` checks the name, units, support, axes
   and shape, then returns the number of values required. The study's
   numeric byte limit includes those values (X11).
2. `gamut_exchange_write_values` supplies `[first, first + n)` in C order.
   A block may cross row or site boundaries. It starts at the number of
   values already accepted and contains at least one value. Gaps, overlaps
   and empty blocks are call errors. Writing past the end or giving a
   reason count other than 0 or `n` fails with X5.
3. Each value and reason must agree (X8, X12). A block without reasons
   declares every value present. The first missing value requires a
   reason plane for the whole quantity, including earlier blocks.
   The core checks the byte limit again before allocating it (X11).
4. `gamut_exchange_finish_quantity` adds the quantity only when the number
   of values supplied equals the declared count. A short write fails
   with X5. An empty quantity needs no blocks.

The builder accepts one pending quantity at a time. Until it finishes,
the only permitted operations are writing a block, finishing, discarding
the pending quantity (`gamut_exchange_discard_quantity`) or releasing
the builder. A rejected block leaves the previous values, reasons and
next position intact. Correct it and retry at the same position.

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
Every instance has at least one site. The final geometry offset equals
the stored site count. Catalogs can contain unused instances. Only a study
without rows can have an empty catalog.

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

#### Cells that change with the instance

A changing support may name a group as in section 2.9.1. Every instance
ID, used or not, is then a code in its dictionary, and the selected
instance ID equals the row's code in every row (X13). The group
selects the entire geometry, including any cells. Use
`gamut_exchange_add_changing_support_with_group` to name it and
`gamut_exchange_support_group` to read the link.

If the support declares cells, partition them by instance. Each cell
ID is unique in its own instance. Each site ID in its ordered list of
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
identifies the same site across all rows. Cells, mesh labels and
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
It does not imply a particular sampling point, average or integral.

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

Use `GAMUT_EXCHANGE_MESH_LABELS` to count and find these labels.
`gamut_exchange_mesh_label` gives the support and dimension role.
Supply both to `gamut_exchange_mesh_label_codes`. A category count of
zero means the label has no dictionary.

## 3. HDF5 layout

The file is HDF5 laid out as netCDF-4. A writer keeps to the HDF5 library
version bounds `H5F_LIBVER_EARLIEST` through `H5F_LIBVER_V110` to keep
the on-disk structures compatible with HDF5 1.10. A reader need not
inspect structure versions. A file that its HDF5 cannot open fails X1.

Each object has one hard link.
The root of an ordinary study contains only datasets. Its dimensions
share one namespace. A prediction also has a `/gamut_operators` group
for its bindings (section 8.3). Section 7.4 defines the contents of
that group in a model.

| Object | Type and axes | Attributes |
|---|---|---|
| `/` | | `format` = `"gamut/2"`; in a model, `gamut_content` = `"model"` (section 7.1); optional `file_id`, `revision`, `parent_revision`, `note`, `marking`, `title`, `source`, `license`, `references`, `generalisation_group`, `gamut_note_<key>`; in a prediction, the attribution of section 8.3 |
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

For each support, `D` is `gamut_x` (length 1), `gamut_xy` (length 2)
or `gamut_xyz` (length 3), including when there are no sites. The second
dimension of the points variable names the count. It cannot be replaced
by any dimension of the same length. Include each of these dimensions
exactly once if used and omit it otherwise. The names specify the number
and order of coordinates. They do not prescribe a coordinate frame.

Node and cell quantities may also carry the paired text attributes
`gamut_vector` and `gamut_component` of section 2.5.5.

For a moving support `S`, replace the fixed support and points with
the four entries below. D stands for the same coordinate dimension
as on fixed points. Each support has its own instance scale, even
when its length equals the row count.

| Name | Type and dimensions | Attributes |
|---|---|---|
| `S` | int64 `[S]`, site IDs | `gamut_kind` = `"moving"`, optional `gamut_group` |
| `gamut_instances_S` | int64 `[gamut_instances_S]`, instance IDs | `gamut_kind` = `"instances"` |
| `gamut_points_S` | float64 `[gamut_instances_S, S, D]` | `gamut_kind` = `"points"`, `units` |
| `gamut_selector_S` | int64 `[row]` | `gamut_kind` = `"selector"` |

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
- Store a row input's role in `gamut_role` and its optional bounds in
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
  UTF-8 with NUL padding, the text is the stored bytes less any trailing
  NULs; this library sizes it to the text's byte length, or 1 for empty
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
- A dataset `gamut_reason_X` is a reason plane only when `X` is a quantity;
  one beside any other name or none is unknown (X2).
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
- Only the root may carry `_NCProperties` (X2), as scalar text in one of
  the encodings above (X4). It describes the producing libraries.
- Only dimension scales carry `CLASS`, `NAME` and optional `REFERENCE_LIST`.
  `CLASS` holds `DIMENSION_SCALE` and `NAME` holds the scale label. Each
  is a scalar fixed-length ASCII string with NUL termination and exactly
  one stored trailing NUL, as written by `H5DSset_scale` (X6).
  `REFERENCE_LIST` is the HDF5 reverse index. The reader uses the forward
  attachments on each variable to decide its axes.
- A dataset with dimensions that is not a scale carries the HDF5
  `DIMENSION_LIST` of its attached scales. A missing or wrong attachment,
  a `DIMENSION_LIST` on a scale, or a scale attribute on a constant
  fails X6. A scale attribute on the root or `CLASS`, `NAME` or
  `REFERENCE_LIST` on an ordinary variable fails X2.
- Section 3.1 specifies the dimension indices. Any other attribute,
  member, link kind or `gamut_kind` is unknown and refused.
- Supports, axes, quantities and correspondences read back in byte order
  of their names; the writer takes them in any order. A quantity's fixed
  axes, an axis's positions and a support's sites and cells keep their order.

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

## 4. Rules

A refusal carries one of these identifiers (or of sections 6 to 8), the
path of what it refuses (`quantity/p`, `support/inlet`, `row`) and a
message. Four rules of `gamut/1` also apply: E1 for a `gamut/1` kind
(section 1.1) and, for model data (section 7.4), E18, E8 for a key that
is not a legal name and E26 for groups nested too deep.

A conforming reader accepts every valid file and refuses every invalid
one. A file that breaks several rules may be refused under any one of
them. No order of evaluation is defined, and the reported identifier
names one rule the file breaks. Entries that cite sections 2.7 and 2.8,
a builder or a caller's string concern library calls, not files.

| Rule | Refused |
|---|---|
| X1 | not HDF5 that the reader's HDF5 opens, an absent or unsupported `format`, or a root with `gamut_draft` (section 1.1) |
| X2 | a precision declaration on an ineligible quantity or a count outside its range, an incomplete or conflicting relationship or component, an invalid or repeated direction, a component on a non-field, unknown or unexpected content: attribute, member, group, link, `gamut_kind`, an object reached by more than one link, a missing required object, an object that cannot be read; an invalid label or input role, a second status label, a run group on an input other than time, or unpaired bounds, an index axis with labels or units, a label axis without `gamut_labels`, or with units or coordinates; an empty `gamut_axes`; a scalar quantity with `gamut_axes`, or an array quantity without it; a reason plane of no quantity, or not marked `"reasons"` |
| X3 | an invalid method, target or derivative input, a direction outside the coordinate dimensions, or mismatched associations, axes or supports in a relationship or vector; a group reference that does not name a group label, an illegal, reserved, too long or duplicate name; an illegal, empty or too long label; a correspondence on a changing support, a reference to a name that does not exist, including a fixed axis that is not an axis; a quantity using one axis twice |
| X4 | a dataset or attribute not of its exact type |
| X5 | a wrong rank or extent, a value array or reason plane whose length does not match its axes, a block reaching past its quantity or a quantity finished short (section 2.8), a label axis whose labels and positions differ in number, a resizable or chunked value dataset except an empty dictionary array (section 7.4), a compact, filtered or external value dataset, a nonempty value dataset whose storage is not allocated, a value dataset with another fill value (section 3) |
| X6 | a missing, extra, mislabeled or wrong dimension scale, including a quantity or its reason plane attached to another support or axis than the quantity declares, or to its declared axes in another order; inconsistent or incomplete netCDF dimension indices |
| X7 | a negative standard deviation, a quantile probability outside (0, 1), an empty label dictionary or a code outside it, a lower bound greater than the upper bound, negative or duplicate row, instance, local cell or local site IDs; duplicate coordinates of an axis or labels of an axis; index or label axis positions other than 0 to n - 1 in order; correspondence IDs absent from their support or repeated on one side; a correspondence of a support with itself or with no pairs |
| X8 | a nonfinite number or a netCDF default fill value outside the operator data of section 7.4, except a missing quantity value |
| X9 | missing or invalid units, different units within one vector, or statistic units different from the target |
| X10 | metadata outside section 2.3 |
| X11 | a count above the limits of section 5; a caller's string longer than 65536 bytes |
| X12 | a reason code outside 0 to 4; a missing value that is not NaN; a reason plane on an integer, on an input or with no missing value |
| X13 | invalid geometry offsets, instance selection or row offsets, a moving support without sites or a catalog inconsistent with its group codes (section 2.9) |
| X14 | invalid cell counts, offsets, type, number of sites or reference to a site, or a cell field or cell label on a support without cells, or a builder adding cells twice or attaching shared cells to a changing support (section 2.10) |

## 5. Limits

These limits are part of the format. A writer never exceeds them. A reader
accepts every otherwise valid file within them and refuses a file beyond
them (X11). Raising a limit requires a new marker (section 1.2). Names,
units and metadata have the lengths of sections 2.1 to 2.3.

This library reads a file into memory. The limits bound the content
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

There is no compression, and the only chunked value datasets are empty
arrays in an operator dictionary (section 7.4). A dimension without a
variable can use chunks but holds no data. A revision is a new file
(section 6), and so is a prediction (section 8). Section 7.4 gives the
budget for model contracts.

This library writes and reads a file whole, with no partial read or append
in place, through a C interface. Every call that reaches HDF5 holds the
library's one HDF5 lock, shared with the `gamut_*` calls of `gamut.h`.
HDF5 itself can hang on a damaged file; as for `gamut/1`, the defense is a
process boundary.

## 6. Revisions

A revision adds rows to a study by writing a new file
(`gamut_exchange_create_revision`). It composes a **base**, an identified
study, and a **batch**, a study of the new rows built without an identity,
into revision `r` of the base's lineage. The format keeps no log of
revisions: each file names its own revision and its direct parent, and
nothing more.

### 6.1 The revision

- Metadata: the base's `file_id`, note, keyed notes, description and marking; `revision` = `r`;
  `parent_revision` = the base's revision.
- Rows: the base's row IDs in their order, then the batch's in theirs.
  IDs are never renumbered, so a row keeps its ID through the lineage.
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
  the batch's order in new instances. Recompute the cell boundaries.
- For either catalog keep each base selector and resolve each batch
  selector by instance ID in the combined catalog. On a changing support
  recompute row offsets in the combined row order.
- Row labels keep their roles, code widths and ordered dictionaries.
  Append each batch code in the same order as the corresponding row ID.
  Both studies must declare the same group references, including absence.
- Mesh labels must match in name, association, support, code width and
  ordered dictionary, including absence. Require the same code at each
  site or cell ID within a shared geometry. Keep the base order and
  append codes only for new instances of changing supports.
- Each constant retains one value. Require identical units, type and
  value bits, including the sign of zero. For every quantity, require the
  same input role and bounds, the bounds bit for bit as in section 8.1,
  and identical result relationships, including optional attributes. Keep the same vector
  name and direction on each component in the base and batch. Both
  sides must agree on the presence and value of `gamut_round_bits` (R3).
- Row-dependent quantities retain the base's values followed by the
  batch's values for its rows. For each row, align node quantities
  by site ID and cell quantities by cell ID independently. Move the
  whole block of fixed-axis values for each site or cell together.
- Reasons: a quantity missing a value in either input has a plane, the
  base's codes then the batch's, moved block by block with their values;
  the input without a plane contributes zeros. A quantity complete in both
  inputs has none. The inputs need not agree on which quantities miss
  values.

A new row may hold exactly the values of an existing one: rows are told
apart by ID, never by value.

### 6.2 Rules

Each input is first a valid study (section 2), and so is the result.

| Rule | Refused |
|---|---|
| R1 | a base without `file_id` and `revision`; `r` not greater than the base's revision; a batch with an identity (`file_id`, and so any `revision` or `parent_revision`), even the base's own |
| R2 | a batch whose marking is not the base's (both absent, or byte for byte equal); a batch with a note, keyed notes or description, which the revision would drop |
| R3 | conflicting label declarations, mesh codes at the same ID or group references (including group links that differ or appear on only one side for a moving or changing support), a support, axis, quantity, row label, mesh label or correspondence in one input and not the other; a support of another kind, coordinate count or units, different site IDs on a fixed or moving support or within a shared instance, different positions on a fixed support or within a shared instance, different cell IDs, types or ordered sequences of site IDs on a fixed or moving support or in a shared instance, disagreement on cell presence; an axis of the other kind, with other units, or with other coordinates or labels, or the same in another order; a quantity with another input declaration, precision declaration, element type, units, another association, on another support, or with other fixed axes or the same in another order; a correspondence between other supports, in the other direction, or with another set of pairs of site IDs |
| R4 | a batch with no rows; a batch row ID that is a row of the base |

The batch may list a support's sites, and a correspondence's pairs, in any
order. Match sites by ID within each fixed or moving support or shared instance
and pairs by their two IDs. Supports of equal size are never matched by position. Axes are
never realigned: each matches the base's position by position, as section
6.1 compares coordinates. A duplicate
row or site ID within the batch is refused as it is built (X7).

### 6.3 Publication

Nothing is written unless the inputs compose. The limits of section 5 that
grow with the union (catalogs, sites, rows, samples, values and bytes)
are checked
for the revision from the two inputs' counts before it is built, and a
revision over them is refused (X11) without sizing anything for it.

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
   write-through on Windows.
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
library promises nothing beyond it. Publishing needs a filesystem with hard
links on systems other than Windows. Neither input changes.

A prediction (section 8) has no parent and its rows are fixed; neither a
base nor a batch may be one (P7).

## 7. Models

A model is a contract. It declares the inputs and results of each
operation and holds the data an application needs to interpret it.
The same declaration works for a single field, several fields on
different supports, or a mixture of fields, scalars, labels and arrays.

### 7.1 Identity

The root declares `gamut_content = "model"`. The required `file_id`
and `revision` identify the model. It may carry `parent_revision`,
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
and categorical row labels. Each support has at least one site and
carries a field. A node field suffices: cells need no cell field. Every
axis is used by a quantity. There are no correspondences,
mesh labels, precision declarations, generalization group or prediction
attribution. Contracts and predictions have no moving or changing
supports. Models over such supports, such as point-cloud surrogates, need
a new marker (section 1.2).

An operation names the inputs it takes, in order, and the results it
supplies. The bindings are the only authority on which quantities are
inputs and which are results (section 2.5.1). Each quantity apart from
constants is either taken by one or more operations or supplied by
exactly one. No result can feed an operation in the same contract.

- A row input has a role and both bounds (section 2.5.1). A row quantity
  without a role can only be a result, and one with a role only an input,
  so a result never carries a role or bounds. A label input has role
  `categorical` and an ordered dictionary. Every such label is taken by an
  operation. Keep unused categories.
- A field names its support, its association with sites or cells and any
  ordered axes. Its place in the operation declares whether it is an
  input or a result. It has no role or bounds. The same support can
  carry several fields.
- Only a result can describe another result (section 2.5.4). An
  operation supplying a derivative must take the input named by
  `gamut_with_respect_to`.
- A constant is available with the declarations. It appears in neither
  the input list nor the result bindings.

For example, the shapes `[0, inlet]`, `[0, station]` and `[0, outlet]`
can all be `[0, 3]`. The first and last use site IDs on different
supports. The middle uses a fixed axis. No mapping between positions
follows from the extents.

The group has no attributes. It holds 1 to 64 groups, each named for
one operation. Operation names have their own namespace. The naming rules
of section 2.1 still reserve `row` and the prefix `gamut_`. Each operation
group has one child group, `data`, and the following
text attributes, stored as in section 3.

| Attribute | Meaning |
|---|---|
| `type` | Operator identity as in section 7.1. |
| `repr` | Optional description, 1 to 4096 bytes. |
| `inputs` | Distinct input names in the order the operation takes them. |
| `results` | Distinct result quantity names. |
| `outputs` | One output key for each result, paired by position. |

The last three attributes each join 1 to 256 names with `/`. Output
keys are names as in section 2.1. Two results can share a key, for
example a prediction and its standard deviation. Reordering the pairs
leaves the binding unchanged. Reordering the inputs changes the contract.
Neither order follows from the order of datasets, or from any array
inside `data`.

Each `data` group holds a dictionary under the
[model data codec](../../SPEC.md#12-model-data-codec) of `gamut/1`, with the
additions below. An empty group
specifies that the operation has no stored parameters. No entry at its
top level may use `type`, `inputs` or `repr`. Child groups hold nested
dictionaries. Each array has its own dimensions in the same group. The
dimension on zero-based axis *i* of array *A* is `gamut_A_d<i>`. For
example, a 2 by 2 array `weights` uses `gamut_weights_d0` and
`gamut_weights_d1` in that order. Neither dimension holds values.
A dictionary array is unfiltered. A nonempty array is contiguous
with fixed extents and fully allocated storage. An empty array uses
chunked storage. Only its zero extents and their dimension scales are
unlimited. Neither an array nor its scales can declare a custom fill
value. Only the array's `DIMENSION_LIST` attribute is present.

Dictionary keys have at most 128 bytes. There are at most 64 levels
including `data`. A key occurs only once per dictionary. A scalar key
cannot be an HDF5 or netCDF layout attribute (`CLASS`, `NAME`,
`DIMENSION_LIST`, `REFERENCE_LIST`, `DIMENSION_LABELS`,
`_Netcdf4Dimid`, `_Netcdf4Coordinates`, `_nc3_strict` or `_NCProperties`).

Store scalars as scalar attributes. Use little-endian numbers. For a
string, use fixed-length UTF-8 with NUL padding, sized to its bytes.
Empty text occupies one NUL. A null occupies the five bytes given in
section 12 of `gamut/1`. A string has at most 65504 − 8⌈(n + 1)/8⌉
bytes, where n is the byte length of its key. A string list pads each
item with NUL to the stored width. This library stores the longest
item's byte length, or 1 when every item is empty; a reader also accepts
a wider list.

A stored array has one to eight axes. The int8 encoding represents a
boolean for both scalars and arrays. Any value other than 0 or 1 fails
E18, the `gamut/1` rule for model data the codec cannot represent.
An operation can also store a uint8 array. Every value from 0 to 255
is a raw byte. A scalar cannot be uint8. A `gamut/1` model cannot
represent unsigned byte arrays.

The operator's dictionary has no missing-value convention. Preserve
every numeric bit, including the sign of zero, NaN payloads, infinities
and values equal to a netCDF default fill value. For example, the
int32 value −2147483647 is data. Disable automatic masking when reading
these arrays through netCDF. Only the application can interpret such
values. The model's declared quantities and bounds still obey X8.

The product of an array's nonzero extents is at most 2²⁸. Across all
operations together, allow at most 65536 dictionary entries and 2³¹
bytes of keys and values (X11), separate from the layout. Count one
entry for every key at every depth, including a key for an empty array
or a nested dictionary. Exclude the `data` groups themselves and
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
- **Marking.** Both sources have the same marking, byte for byte, or
  both omit it (P4). The prediction carries that marking.
- **Rows.** Request at least one row of the query and each row at most
  once (P3). The request keeps the caller's order.
- **Inputs.** The inputs are the union of the `inputs` of all operations,
  each taken once. A prediction answers every result of every operation
  (section 8.2). Each input is a quantity or row label of the query with
  the same name.
- **Input quantities.** The query quantity has the contract's association,
  support name, ordered fixed axis names, element type and units. Its
  vector name and direction are the contract's, or both are absent from
  both. It may omit the role and bounds. A role it gives equals the
  contract's. Bounds it gives equal the contract's, both endpoints and the
  sign of zero included. A field input in the query therefore has no
  bounds. A relationship, `gamut_round_bits` or `gamut_run_group` on the
  query quantity is refused, even where the study rules allow it. Every
  value on the requested rows is present (P8). Missing values on other
  rows are ignored.
- **Input labels.** The query row label has the contract's role, code
  width and ordered categories.
- **Supports.** Each support of a field input is fixed in the query. Its
  coordinate units, width and ordered site IDs equal the contract's. Its
  points equal the contract's by numeric equality, without tolerance;
  positive and negative zero are equal, as in section 6.1. It has cells
  exactly when the contract's support has them, with the same cell IDs,
  types, offsets and site IDs in order. This applies even for a field on
  sites.
- **Axes.** Each fixed axis of an input has the contract's kind, units and
  number of positions. Coordinates compare by numeric equality, with
  positive and negative zero equal. Labels compare byte for byte, in order.
- **Nothing is realigned.** Sites, cells, axis positions and categories
  are matched in stored order, never by value or extent.

The request ignores everything else in the query, which carries no
further obligation. This includes quantities and labels no operation takes,
even when one shares a name with a result. It also includes mesh labels
and correspondences, supports and axes that no input uses, the
generalization group, metadata other than `file_id`, `revision` and
`marking`, and any prediction attribution. Constants, and the supports and
axes used only by results, come from the contract.

Each selected input has the contract's declaration, including a row input's
role and bounds, and the query's values for the requested rows, with
their element type and bits. Supports and axes keep the contract's stored
coordinates, including the sign of zero. Bounds describe the model domain.
Selection keeps observations outside them.

### 8.2 The request and answers

`gamut_exchange_request_view` exposes the selected inputs as a read-only
study with the contract's declarations, the requested rows in caller
order, their supports and axes, and the contract's constants. It has no
file identity. The request also holds the three identities and a
description of each expected result, without values, in the quantity
order of the contract layout.
The request owns this snapshot. Both source files may be closed. An
application that needs the operation data must read them before
releasing the contract.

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
The prediction has no parent revision, note, keyed notes or descriptive
metadata. A reader can inspect it and write an unchanged copy. A builder
cannot edit it or use it as either side of a revision.

Record both sources with four root attributes. `gamut_model_id` and
`gamut_query_id` are text. `gamut_model_revision` and
`gamut_query_revision` are positive int64 values. Under
`/gamut_operators/<name>`, keep each operation's `type`, `inputs`,
`results` and `outputs` as in section 7.4. Omit `repr` and the `data`
group. A prediction is a study, so it has no `gamut_content` marker.

The bindings identify the prediction's inputs and results, as in a
contract (section 2.5.1). A row input keeps its role and bounds. A field
input has neither, and is an input although the study rules alone would
store it as a result.

A reader checks the record against the study without opening either
source. A study with attribution is valid only when all of the following
hold (P7 unless another rule is named):

- Each source `file_id` is 1 to 255 bytes of UTF-8 without NUL, and each
  source revision is at least 1. The two source pairs differ (P1).
- The study has its own `file_id` and `revision`, differing from both
  source IDs (P5), no parent revision, note, keyed notes or descriptive
  metadata, and at least one row.
- It declares only what a contract may declare (section 7.4): fixed
  supports, each with a site and a field; every axis used; categorical row
  labels; a role only with both bounds. It has no correspondence, mesh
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
| P2 | An absent input or disagreement in a declaration, support, axis or label under section 8.1 |
| P3 | An empty row selection, an unknown row or a repeated row |
| P4 | Different markings, including a marking on only one source |
| P5 | A result ID used by either source |
| P6 | A missing, nonfinite or default fill value in an answer |
| P7 | Attribution incompatible with the study, a builder edit, or a revision using a prediction |
| P8 | A missing value in a selected input |
| P9 | An absent, repeated or unexpected result, or a mismatch in units, type, dimensions, IDs, order or count |

An incomplete set of source attributes is a layout error (X2).
The limits in section 5 apply to the complete request including its
expected results (X11).
