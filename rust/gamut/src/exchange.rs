//! The gamut/2 coupled-study exchange: studies, model contracts and
//! predictions, over the core the rest of the crate uses for gamut/1.
//! [`identify`] names the reader a file needs.
//!
//! A [`Study`] owns an in-memory study, a [`Contract`] an open model
//! contract, a [`Request`] a prepared request and [`Numbers`] an operation's
//! data dictionary; each releases its handle when it is dropped. A
//! [`StudyView`] or [`NumbersView`] is only ever borrowed from its owner, and
//! the borrow cannot outlive it: a study derefs to its view, a contract lends
//! its layout and numbers, a request its selected inputs. A request owns
//! what it holds and outlives the contract and the query it was prepared
//! from.
//!
//! A refused call returns an [`Error`] with the format's rule ("X12", "P9")
//! and path. This module refuses, with no rule, only what C cannot see: a
//! string holding a NUL byte, which C would cut short; values whose shape is
//! not the one the core plans for them, or a moving support's points not
//! arranged [instances, sites, dimensions]; a correspondence's site IDs in
//! lists of different lengths, which C reads at one count; a mesh label's
//! dictionary of no categories, which C reads as no dictionary; a dictionary
//! entry read as another kind or element type. The core decides everything
//! else.
//!
//! Values keep their element type (f64, f32 or i64), and a row or mesh
//! label's codes their width (i32 or i64). Values travel in C order with their shape, the
//! last dimension fastest; row, site and cell IDs are exact i64. Nothing is converted, reshaped, reordered or filled in. The
//! library computes no prediction: the application reads a request,
//! computes, and returns answers for the core to check and publish.
//!
//! Names follow the exchange's C++ interface. Calls not covered here are
//! reached through `gamut_sys::exchange` with `handle` or `handle_mut`; the
//! handle stays owned by its object. An object is used by one thread at a
//! time.

use std::cell::UnsafeCell;
use std::collections::BTreeMap;
use std::ffi::{CStr, CString};
use std::fmt;
use std::marker::PhantomData;
use std::ops::Deref;
use std::os::raw::{c_char, c_int, c_void};
use std::ptr;

use gamut_sys as sys;
use sys::exchange as x;

use crate::{
    blank, c, c_all, call, count, int, pointers, read_exact, text, Array, Element, Error, Result,
    Strings,
};

const NAME_SIZE: usize = x::GAMUT_EXCHANGE_NAME_SIZE as usize;
const TEXT_SIZE: usize = x::GAMUT_EXCHANGE_TEXT_SIZE as usize;
const DISPLAY_SIZE: usize = x::GAMUT_EXCHANGE_DISPLAY_SIZE as usize;
const DESCRIPTION_SIZE: usize = x::GAMUT_EXCHANGE_DESCRIPTION_SIZE as usize;
const CATEGORY_SIZE: usize = x::GAMUT_EXCHANGE_CATEGORY_SIZE as usize;

// --- options -----------------------------------------------------------------

/// How one call writes or reads a file; what is not set stays at its default.
///
/// ```no_run
/// use gamut::exchange::{self, Options};
/// let study = exchange::open_with("runs.gamut", &Options::new().memory(8_000_000_000))?;
/// study.create_with("for-an-older-reader.gamut", &Options::new().for_reader("3.0"))?;
/// # Ok::<(), gamut::Error>(())
/// ```
#[derive(Debug, Clone, Default)]
pub struct Options {
    set: BTreeMap<&'static str, String>,
}

impl Options {
    pub fn new() -> Options {
        Options::default()
    }

    /// The version to write: "3.1", or "3.0" for a reader that has Gamut 3.0.
    pub fn for_reader(self, version: &str) -> Options {
        self.with("for_reader", version.into())
    }

    /// The gzip level of a new file, 0 to 9; 4 unless set.
    pub fn compression(self, level: u8) -> Options {
        self.with("compression", level.to_string())
    }

    /// Whether the bytes of the values are ordered before they are
    /// compressed, which makes most of them smaller; true unless set.
    pub fn shuffle(self, shuffle: bool) -> Options {
        self.with("shuffle", u8::from(shuffle).to_string())
    }

    /// Checks the whole file as it opens and reads it into memory. Without
    /// it the values stay in the file and each is checked before it is
    /// returned.
    pub fn check_all(self) -> Options {
        self.with("check", "all".into())
    }

    /// The bytes that values read from a file may take together; half of the
    /// computer's memory unless set.
    pub fn memory(self, bytes: u64) -> Options {
        self.with("memory", bytes.to_string())
    }

    /// Takes the contract's constants, and the supports and axes of results,
    /// where a query states others. Without it such a query is refused.
    pub fn model_values(self) -> Options {
        self.with("model_values", "1".into())
    }

    /// Refuses what a request would otherwise only remark on
    /// ([`Request::remarks`]), such as an input outside its bounds.
    pub fn strict(self) -> Options {
        self.with("strict", "1".into())
    }

    fn with(mut self, key: &'static str, value: String) -> Options {
        self.set.insert(key, value);
        self
    }

    // As C takes them: NULL when none is set.
    fn given(&self) -> Result<Given> {
        let mut given = Given(ptr::null_mut());
        if !self.set.is_empty() {
            call(|e| unsafe { x::gamut_exchange_options_new(&mut given.0, e) })?;
        }
        for (key, value) in &self.set {
            let (key, value) = (c(key)?, c(value)?);
            call(|e| unsafe {
                x::gamut_exchange_options_set(given.0, key.as_ptr(), value.as_ptr(), e)
            })?;
        }
        Ok(given)
    }
}

struct Given(*mut x::gamut_exchange_options);

impl Drop for Given {
    fn drop(&mut self) {
        unsafe { x::gamut_exchange_options_release(self.0) }
    }
}

/// The version this process writes from now on where a call's options do not
/// say: "3.1", or "3.0" for receivers that have Gamut 3.0.
pub fn set_for_reader(version: &str) -> Result<()> {
    let version = c(version)?;
    call(|e| unsafe { x::gamut_exchange_set_for_reader(version.as_ptr(), e) })
}

// --- element types -----------------------------------------------------------

mod value {
    pub trait Sealed {}
    impl Sealed for f64 {}
    impl Sealed for f32 {}
    impl Sealed for i64 {}
}

/// An element type a quantity holds, kept bit for bit: f64, f32 or i64.
pub trait Value: Element + value::Sealed {
    #[doc(hidden)]
    fn values(v: &[Self]) -> Values<'_>;
}
impl Value for f64 {
    fn values(v: &[f64]) -> Values<'_> {
        Values::Float64(v)
    }
}
impl Value for f32 {
    fn values(v: &[f32]) -> Values<'_> {
        Values::Float32(v)
    }
}
impl Value for i64 {
    fn values(v: &[i64]) -> Values<'_> {
        Values::Int64(v)
    }
}

mod code {
    pub trait Sealed {}
    impl Sealed for i32 {}
    impl Sealed for i64 {}
}

/// The width a row or mesh label stores its codes in, kept as given: i32 or
/// i64.
pub trait Code: Element + code::Sealed {}
impl Code for i32 {}
impl Code for i64 {}

/// The element type of a quantity or a result.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub enum Dtype {
    Float64,
    Float32,
    Int64,
}

impl Dtype {
    fn of(code: c_int) -> Result<Dtype> {
        match code {
            sys::GAMUT_FLOAT64 => Ok(Dtype::Float64),
            sys::GAMUT_FLOAT32 => Ok(Dtype::Float32),
            sys::GAMUT_INT64 => Ok(Dtype::Int64),
            _ => Err(unknown("element type", code)),
        }
    }
}

/// An answer's values, borrowed in the element type the application computed
/// them in: `(&values).into()` from a `Vec` or a slice of f64, f32 or i64.
#[derive(Debug, Clone, Copy, PartialEq)]
pub enum Values<'a> {
    Float64(&'a [f64]),
    Float32(&'a [f32]),
    Int64(&'a [i64]),
}

impl<'a, T: Value> From<&'a [T]> for Values<'a> {
    fn from(v: &'a [T]) -> Values<'a> {
        T::values(v)
    }
}
impl<'a, T: Value> From<&'a Vec<T>> for Values<'a> {
    fn from(v: &'a Vec<T>) -> Values<'a> {
        T::values(v)
    }
}

impl Values<'_> {
    // The element type, count and address as gamut_exchange_answer takes them.
    fn raw(self) -> (c_int, i64, *const c_void) {
        match self {
            Values::Float64(v) => (sys::GAMUT_FLOAT64, count(v.len()), v.as_ptr().cast()),
            Values::Float32(v) => (sys::GAMUT_FLOAT32, count(v.len()), v.as_ptr().cast()),
            Values::Int64(v) => (sys::GAMUT_INT64, count(v.len()), v.as_ptr().cast()),
        }
    }
}

/// Why a value is missing (SPEC.md 2.6), one per value. A missing value is
/// NaN beside its reason; a present one is finite. `Unspecified` says the
/// value is certainly missing and gives no cause.
#[repr(u8)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub enum Reason {
    Present = x::GAMUT_EXCHANGE_PRESENT as u8,
    NotObserved = x::GAMUT_EXCHANGE_NOT_OBSERVED as u8,
    Failed = x::GAMUT_EXCHANGE_FAILED as u8,
    Withheld = x::GAMUT_EXCHANGE_WITHHELD as u8,
    Unspecified = x::GAMUT_EXCHANGE_UNSPECIFIED as u8,
}

impl Reason {
    fn of(code: u8) -> Result<Reason> {
        [
            Reason::Present,
            Reason::NotObserved,
            Reason::Failed,
            Reason::Withheld,
            Reason::Unspecified,
        ]
        .into_iter()
        .find(|&r| r as u8 == code)
        .ok_or_else(|| unknown("reason code", c_int::from(code)))
    }
}

// --- what a study holds -------------------------------------------------------

/// The collections of a study, for [`StudyView::names`].
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub enum Collection {
    Supports,
    Quantities,
    Correspondences,
    Axes,
    RowLabels,
    MeshLabels,
}

impl Collection {
    fn code(self) -> c_int {
        match self {
            Collection::Supports => x::GAMUT_EXCHANGE_SUPPORTS,
            Collection::Quantities => x::GAMUT_EXCHANGE_QUANTITIES,
            Collection::Correspondences => x::GAMUT_EXCHANGE_CORRESPONDENCES,
            Collection::Axes => x::GAMUT_EXCHANGE_AXES,
            Collection::RowLabels => x::GAMUT_EXCHANGE_ROW_LABELS,
            Collection::MeshLabels => x::GAMUT_EXCHANGE_MESH_LABELS,
        }
    }
}

/// What a dimension of a quantity is.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub enum Role {
    /// The rows.
    Row,
    /// The sites of a fixed or moving support.
    Site,
    /// A fixed axis.
    Axis,
    /// The sites a changing support's rows select, packed in row order.
    Sample,
    /// The cells of a fixed or moving support.
    Cell,
    /// The cells a changing support's rows select, packed in row order.
    CellSample,
}

impl Role {
    fn code(self) -> c_int {
        match self {
            Role::Row => x::GAMUT_EXCHANGE_ROW_DIMENSION,
            Role::Site => x::GAMUT_EXCHANGE_SITE_DIMENSION,
            Role::Axis => x::GAMUT_EXCHANGE_AXIS_DIMENSION,
            Role::Sample => x::GAMUT_EXCHANGE_SAMPLE_DIMENSION,
            Role::Cell => x::GAMUT_EXCHANGE_CELL_DIMENSION,
            Role::CellSample => x::GAMUT_EXCHANGE_CELL_SAMPLE_DIMENSION,
        }
    }
    fn of(code: c_int) -> Result<Role> {
        match code {
            x::GAMUT_EXCHANGE_ROW_DIMENSION => Ok(Role::Row),
            x::GAMUT_EXCHANGE_SITE_DIMENSION => Ok(Role::Site),
            x::GAMUT_EXCHANGE_AXIS_DIMENSION => Ok(Role::Axis),
            x::GAMUT_EXCHANGE_SAMPLE_DIMENSION => Ok(Role::Sample),
            x::GAMUT_EXCHANGE_CELL_DIMENSION => Ok(Role::Cell),
            x::GAMUT_EXCHANGE_CELL_SAMPLE_DIMENSION => Ok(Role::CellSample),
            _ => Err(unknown("dimension role", code)),
        }
    }
}

impl fmt::Display for Role {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str(match self {
            Role::Row => "rows",
            Role::Site => "sites",
            Role::Axis => "axis",
            Role::Sample => "samples",
            Role::Cell => "cells",
            Role::CellSample => "cell samples",
        })
    }
}

/// One dimension of a quantity or a result: what it is, its name ("row", the
/// support's or the axis's) and its extent.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Dimension {
    pub role: Role,
    pub name: String,
    pub extent: usize,
}

fn shape_of(dimensions: &[Dimension]) -> Vec<usize> {
    dimensions.iter().map(|d| d.extent).collect()
}

/// Any quantity: its units, its support (none for a constant or row values),
/// its element type and its dimensions (none for a constant).
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Description {
    pub units: String,
    pub support: Option<String>,
    pub dtype: Dtype,
    pub dimensions: Vec<Dimension>,
}

impl Description {
    pub fn shape(&self) -> Vec<usize> {
        shape_of(&self.dimensions)
    }
}

/// The shape the core requires of a quantity's values before any is
/// supplied: what each dimension is, and its extent.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Plan {
    pub roles: Vec<Role>,
    pub shape: Vec<usize>,
    pub n_values: usize,
}

/// Values as stored, in C order, with their shape and a reason for each.
#[derive(Debug, Clone, PartialEq)]
pub struct Block<T> {
    pub shape: Vec<usize>,
    pub values: Vec<T>,
    pub reasons: Vec<Reason>,
    pub n_missing: usize,
}

impl<T> Block<T> {
    fn from_core(
        shape: Vec<usize>,
        values: Vec<T>,
        reasons: Vec<u8>,
        n_missing: i64,
    ) -> Result<Block<T>> {
        let reasons = reasons.into_iter().map(Reason::of).collect::<Result<_>>()?;
        Ok(Block {
            shape,
            values,
            reasons,
            n_missing: size(n_missing)?,
        })
    }
}

/// The rows requested of a changing support, in the request's order: row k
/// takes the instance `instance_ids[k]` and the positions
/// `row_offsets[k]..row_offsets[k + 1]` of the packed dimension, its sites
/// for [`StudyView::selection`] and a node field, its cells for a cell field.
#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub struct Selection {
    pub instance_ids: Vec<i64>,
    pub row_offsets: Vec<i64>,
}

/// A block of a field on a changing support, with the selection that copied
/// it: its first dimension is the requested rows' samples or cell samples.
#[derive(Debug, Clone, PartialEq)]
pub struct ChangingBlock<T> {
    pub block: Block<T>,
    pub selection: Selection,
}

/// Positions `start..start + count` of the dimension named `dimension`.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Span<'a> {
    pub dimension: &'a str,
    pub start: usize,
    pub count: usize,
}

/// A fixed support: site IDs in stored order, points as sites x dimensions.
#[derive(Debug, Clone, PartialEq)]
pub struct Support {
    pub units: String,
    pub dimensions: usize,
    pub site_ids: Vec<i64>,
    pub points: Vec<f64>,
}

/// What varies between the rows of a support: nothing, the positions of
/// its sites, or the sites themselves.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub enum SupportKind {
    /// Read with [`StudyView::support`].
    Fixed,
    /// Read with [`StudyView::moving_support`].
    Moving,
    /// Read with [`StudyView::catalog`].
    Changing,
    /// The positions are fields. Read with [`StudyView::position_field_support`].
    PositionFields,
}

impl SupportKind {
    fn of(code: c_int) -> Result<SupportKind> {
        match code {
            x::GAMUT_EXCHANGE_FIXED_SUPPORT => Ok(SupportKind::Fixed),
            x::GAMUT_EXCHANGE_MOVING_SUPPORT => Ok(SupportKind::Moving),
            x::GAMUT_EXCHANGE_CHANGING_SUPPORT => Ok(SupportKind::Changing),
            x::GAMUT_EXCHANGE_POSITION_FIELD_SUPPORT => Ok(SupportKind::PositionFields),
            _ => Err(unknown("support kind", code)),
        }
    }
}

/// Any support, to choose its reader: its kind, units and coordinates per
/// site. Only a moving or changing support has `n_instances` instances;
/// `n_sites` counts the site IDs stored; `n_samples`, on a
/// changing support alone, the sites its rows select in all.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct SupportInfo {
    pub kind: SupportKind,
    pub units: String,
    pub dimensions: usize,
    pub n_instances: usize,
    pub n_sites: usize,
    pub n_samples: usize,
}

/// A moving support: one set of site IDs and, per instance, a position for
/// each, points of shape [instances, sites, dimensions] in C order. Row r
/// takes the positions at catalog position `selectors[r]`. With a group,
/// that instance's ID is the row's code in the group's row label.
#[derive(Debug, Clone, PartialEq)]
pub struct MovingSupport {
    pub units: String,
    pub shape: Vec<usize>,
    pub instance_ids: Vec<i64>,
    pub site_ids: Vec<i64>,
    pub points: Vec<f64>,
    pub selectors: Vec<i64>,
    pub group: Option<String>,
}

/// A support whose sites have other positions in each row, which are the
/// components of `vector`, fields of the study. `reference`, sites x
/// dimensions in C order, is a shape to compare with and no row's.
#[derive(Debug, Clone, PartialEq)]
pub struct PositionFieldSupport {
    pub units: String,
    pub dimensions: usize,
    pub vector: String,
    pub site_ids: Vec<i64>,
    pub reference: Option<Vec<f64>>,
}

/// A changing support's catalog: instance k, with the ID `instance_ids[k]`,
/// holds the sites `site_ids[geometry[k]..geometry[k + 1]]`, points as
/// sites x dimensions in C order. A site ID has meaning within its instance
/// alone. With a group, each row's code in it is the ID of the instance the
/// row selects.
#[derive(Debug, Clone, PartialEq)]
pub struct Catalog {
    pub units: String,
    pub dimensions: usize,
    pub instance_ids: Vec<i64>,
    pub geometry: Vec<i64>,
    pub site_ids: Vec<i64>,
    pub points: Vec<f64>,
    pub group: Option<String>,
}

/// The cells of a support that is not changing, in stored order: cell k, with the
/// ID `ids[k]` and the VTK type `types[k]`, joins the site IDs
/// `node_ids[offsets[k]..offsets[k + 1]]` in order.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Cells {
    pub ids: Vec<i64>,
    pub types: Vec<u8>,
    pub offsets: Vec<i64>,
    pub node_ids: Vec<i64>,
}

impl Cells {
    // Buffers for n cells joining refs site IDs.
    fn sized(n: usize, refs: usize) -> Result<Cells> {
        Ok(Cells {
            ids: buffer(&[n])?,
            types: buffer(&[n])?,
            offsets: buffer(&[n + 1])?,
            node_ids: buffer(&[refs])?,
        })
    }
}

/// The cells of a changing support in catalog order: instance i owns the
/// cells `instance_offsets[i]..instance_offsets[i + 1]`. Cell and node IDs
/// are local to their instance.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct ChangingCells {
    pub cells: Cells,
    pub instance_offsets: Vec<i64>,
}

/// One instance of a support alone: its ID (none without instances), its
/// sites, their points [sites, dimensions] in C order and its cells with
/// offsets from 0, none for a point set.
#[derive(Debug, Clone, PartialEq, Default)]
pub struct Geometry {
    pub instance: Option<i64>,
    pub site_ids: Vec<i64>,
    pub points: Vec<f64>,
    pub cells: Option<Cells>,
}

/// What [`StudyView::add_results`] may be told beside the results.
#[derive(Debug, Clone, Default)]
pub struct Adding<'a> {
    /// States that the results belong to the study, where they do not name it
    /// by the text computed_from_version_id.
    pub belong: bool,
    /// Why a new quantity misses the rows that the results lack.
    pub missing: Option<Reason>,
    /// Rows of the results and the category that the status label gives them
    /// from now on.
    pub status: &'a [(i64, &'a str)],
}

/// What adding results wrote: the values the study did not have, those it had
/// and was given again, and the notice after publication.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Added {
    pub values: i64,
    pub repeated: i64,
    /// Inputs and row labels that both hold and that agree. With none, only
    /// the row IDs say that a result is in its row.
    pub compared: i64,
    pub notice: String,
}

/// A label's codes in the width they are stored with: a row label's one per
/// row in row order, a mesh label's one per site or cell in its support's
/// order.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Codes {
    Int32(Vec<i32>),
    Int64(Vec<i64>),
}

/// A row label: its role, its ordered dictionary, and for each row the
/// position of its category in the dictionary.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct RowLabel {
    pub role: String,
    pub categories: Vec<String>,
    pub codes: Codes,
}

/// A mesh label: the support it labels, its sites ([`Role::Site`]) or its
/// cells ([`Role::Cell`]), and a code for each stored site or cell in the
/// support's order, catalog order on a changing support. With categories
/// each code is the position of its category in the ordered dictionary;
/// with none (`None`), a signed identifier.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct MeshLabel {
    pub support: String,
    pub dimension: Role,
    pub categories: Option<Vec<String>>,
    pub codes: Codes,
}

/// A fixed axis.
#[derive(Debug, Clone, PartialEq)]
pub enum Axis {
    Coordinates {
        units: String,
        coordinates: Vec<f64>,
    },
    Labels(Vec<String>),
    /// Positions 0 to the length less one.
    Index(usize),
}

/// An input declaration: "design", "condition" or "time", with the bounds
/// the input lies in when declared. No value is checked against them.
#[derive(Debug, Clone, PartialEq)]
pub struct Input {
    pub role: String,
    pub bounds: Option<(f64, f64)>,
}

/// The value of a keyed note: text, possibly empty, an int64 or a float64,
/// each kept exactly.
#[derive(Debug, Clone, PartialEq)]
pub enum Note {
    Text(String),
    Int64(i64),
    Float64(f64),
}

/// The result a quantity describes, `of`, and how: a statistic, "std" or
/// "quantile" with q, its probability, and optionally the method that
/// obtained it; or with_respect_to, the scalar input of a derivative. A part
/// not declared is `None`; "" is a part given, which the core refuses.
#[derive(Debug, Clone, Default, PartialEq)]
pub struct Relation {
    pub of: String,
    pub statistic: Option<String>,
    pub q: Option<f64>,
    pub method: Option<String>,
    pub with_respect_to: Option<String>,
}

/// A field's place in a vector: the vector's name and the coordinate axis,
/// "x", "y" or "z", of its component.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Component {
    pub vector: String,
    pub axis: String,
}

/// The claim that site `from_sites[k]` of `from_support` is site
/// `to_sites[k]` of `to_support`. Pairs relate sites by ID; supports of
/// equal size are never matched by position.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Correspondence {
    pub from_support: String,
    pub to_support: String,
    pub from_sites: Vec<i64>,
    pub to_sites: Vec<i64>,
}

/// A file_id and revision, by the producers' convention one artifact.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Identity {
    pub file_id: String,
    pub revision: i64,
}

/// One operation of a model contract: the inputs it takes, in order, and
/// each result it supplies with the application's output key. Read from a
/// contract it borrows the contract's numbers; an attribution carries
/// neither numbers nor repr.
#[derive(Debug, Clone)]
pub struct Operation<'a> {
    pub name: String,
    pub type_: String,
    pub inputs: Vec<String>,
    /// (result, output key) pairs.
    pub results: Vec<(String, String)>,
    pub repr: Option<String>,
    pub numbers: Option<&'a NumbersView>,
}

impl<'a> Operation<'a> {
    /// An operation without numbers or repr.
    pub fn new(
        name: &str,
        type_: &str,
        inputs: &[&str],
        results: &[(&str, &str)],
    ) -> Operation<'a> {
        Operation {
            name: name.into(),
            type_: type_.into(),
            inputs: inputs.iter().map(|&s| s.into()).collect(),
            results: results.iter().map(|&(r, k)| (r.into(), k.into())).collect(),
            repr: None,
            numbers: None,
        }
    }
}

/// What a prediction from a contract claims made it, a claim no reader
/// verifies: the model's and the query's identities, and each operation's
/// binding in name order.
#[derive(Debug, Clone)]
pub struct Attribution {
    pub model: Identity,
    pub query: Identity,
    pub operations: Vec<Operation<'static>>,
}

// --- studies -------------------------------------------------------------------

/// A study read through a borrow: `&StudyView`, from a [`Study`], a
/// contract's layout or a request's inputs. It holds the reads and the calls
/// that publish a study unchanged or use it as a layout.
#[derive(Debug)]
pub struct StudyView {
    _opaque: PhantomData<UnsafeCell<*mut ()>>,
}

// How a block is read: row values or a node field on fixed or moving sites,
// a cell field on the named fixed or moving support, or a node or cell field
// packed on the named changing support.
#[derive(Clone, Copy)]
enum BlockReader<'a> {
    Dense,
    Cells(&'a str),
    Changing(&'a str),
    ChangingCells(&'a str),
}

impl StudyView {
    // The view of a study the core keeps valid for 'a.
    unsafe fn from_ptr<'a>(s: *const x::gamut_exchange) -> &'a StudyView {
        &*s.cast::<StudyView>()
    }

    /// The study, for the calls of exchange.h this module does not cover.
    pub fn handle(&self) -> *const x::gamut_exchange {
        (self as *const StudyView).cast()
    }

    fn find(&self, what: Collection, name: &str) -> Result<i64> {
        let name = c(name)?;
        let mut index = 0;
        call(|e| unsafe {
            x::gamut_exchange_find(self.handle(), what.code(), name.as_ptr(), &mut index, e)
        })?;
        Ok(index)
    }

    // --- reading ---------------------------------------------------------------

    /// file_id, title, license, source, references, note, marking,
    /// computed_from_version_id, derived_from_version_ids or
    /// trained_on_version_ids, when set;
    /// format_version, version_id, ancestor_version_ids, created and writer;
    /// in a prediction model_version_id and query_version_id.
    pub fn text(&self, key: &str) -> Result<Option<String>> {
        let key = c(key)?;
        let mut buffer = vec![0u8; TEXT_SIZE];
        let (mut length, mut present) = (0, 0);
        call(|e| unsafe {
            x::gamut_exchange_get_text(
                self.handle(),
                key.as_ptr(),
                buffer.as_mut_ptr().cast(),
                buffer.len(),
                &mut length,
                &mut present,
                e,
            )
        })?;
        buffer.truncate(length);
        Ok((present != 0).then(|| String::from_utf8_lossy(&buffer).into_owned()))
    }

    /// The name for people of a support, axis, quantity, label or
    /// correspondence, when it has one.
    pub fn display_name(&self, name: &str) -> Result<Option<String>> {
        let name = c(name)?;
        let mut buffer = vec![0u8; DISPLAY_SIZE];
        let (mut length, mut present) = (0, 0);
        call(|e| unsafe {
            x::gamut_exchange_display_name(
                self.handle(),
                name.as_ptr(),
                buffer.as_mut_ptr().cast(),
                buffer.len(),
                &mut length,
                &mut present,
                e,
            )
        })?;
        Ok((present != 0).then(|| string(&buffer)))
    }

    /// What an object is, in the producer's words.
    pub fn description(&self, name: &str) -> Result<Option<String>> {
        let name = c(name)?;
        let mut buffer = vec![0u8; DESCRIPTION_SIZE];
        let (mut length, mut present) = (0, 0);
        call(|e| unsafe {
            x::gamut_exchange_description(
                self.handle(),
                name.as_ptr(),
                buffer.as_mut_ptr().cast(),
                buffer.len(),
                &mut length,
                &mut present,
                e,
            )
        })?;
        Ok((present != 0).then(|| string(&buffer)))
    }

    /// Whether every value of the study has been checked.
    pub fn checked(&self) -> Result<bool> {
        let mut all = 0;
        call(|e| unsafe { x::gamut_exchange_checked(self.handle(), &mut all, e) })?;
        Ok(all != 0)
    }

    /// The revision and the parent revision, each when declared.
    pub fn revision(&self) -> Result<(Option<i64>, Option<i64>)> {
        let (mut has, mut revision, mut has_parent, mut parent) = (0, 0, 0, 0);
        call(|e| unsafe {
            x::gamut_exchange_get_revision(
                self.handle(),
                &mut has,
                &mut revision,
                &mut has_parent,
                &mut parent,
                e,
            )
        })?;
        Ok((
            (has != 0).then_some(revision),
            (has_parent != 0).then_some(parent),
        ))
    }

    /// The keyed notes; the unkeyed note and the marking are read with
    /// [`StudyView::text`].
    pub fn notes(&self) -> Result<BTreeMap<String, Note>> {
        let s = self.handle();
        let mut n = 0;
        call(|e| unsafe { x::gamut_exchange_note_count(s, &mut n, e) })?;
        let mut text = vec![0u8; TEXT_SIZE];
        (0..n)
            .map(|i| {
                let mut key = [0u8; NAME_SIZE];
                let (mut kind, mut integer, mut real) = (0, 0, 0.0);
                call(|e| unsafe {
                    x::gamut_exchange_note_at(
                        s,
                        i,
                        key.as_mut_ptr().cast(),
                        NAME_SIZE,
                        &mut kind,
                        text.as_mut_ptr().cast(),
                        text.len(),
                        &mut integer,
                        &mut real,
                        e,
                    )
                })?;
                let value = match kind {
                    x::GAMUT_EXCHANGE_NOTE_TEXT => Note::Text(string(&text)),
                    x::GAMUT_EXCHANGE_NOTE_INT64 => Note::Int64(integer),
                    x::GAMUT_EXCHANGE_NOTE_FLOAT64 => Note::Float64(real),
                    _ => return Err(unknown("note kind", kind)),
                };
                Ok((string(&key), value))
            })
            .collect()
    }

    pub fn row_count(&self) -> Result<usize> {
        let mut n = 0;
        call(|e| unsafe { x::gamut_exchange_rows(self.handle(), ptr::null_mut(), 0, &mut n, e) })?;
        size(n)
    }

    /// The row IDs in order.
    pub fn rows(&self) -> Result<Vec<i64>> {
        let mut ids = buffer(&[self.row_count()?])?;
        let mut n = 0;
        call(|e| unsafe {
            x::gamut_exchange_rows(self.handle(), out(&mut ids), count(ids.len()), &mut n, e)
        })?;
        Ok(ids)
    }

    /// The names in a collection; a study read from a file lists them in byte
    /// order.
    pub fn names(&self, what: Collection) -> Result<Vec<String>> {
        let s = self.handle();
        let mut n = 0;
        call(|e| unsafe { x::gamut_exchange_count(s, what.code(), &mut n, e) })?;
        (0..n)
            .map(|i| {
                let mut name = [0u8; NAME_SIZE];
                let p = name.as_mut_ptr().cast::<c_char>();
                call(|e| unsafe {
                    match what {
                        Collection::Supports => x::gamut_exchange_support_info(
                            s,
                            i,
                            p,
                            NAME_SIZE,
                            ptr::null_mut(),
                            0,
                            ptr::null_mut(),
                            ptr::null_mut(),
                            ptr::null_mut(),
                            ptr::null_mut(),
                            e,
                        ),
                        Collection::Quantities => x::gamut_exchange_quantity_info(
                            s,
                            i,
                            p,
                            NAME_SIZE,
                            ptr::null_mut(),
                            0,
                            ptr::null_mut(),
                            0,
                            ptr::null_mut(),
                            ptr::null_mut(),
                            e,
                        ),
                        Collection::Correspondences => x::gamut_exchange_correspondence(
                            s,
                            i,
                            p,
                            NAME_SIZE,
                            ptr::null_mut(),
                            0,
                            ptr::null_mut(),
                            0,
                            ptr::null_mut(),
                            e,
                        ),
                        Collection::Axes => x::gamut_exchange_axis(
                            s,
                            i,
                            p,
                            NAME_SIZE,
                            ptr::null_mut(),
                            ptr::null_mut(),
                            0,
                            ptr::null_mut(),
                            e,
                        ),
                        Collection::RowLabels => x::gamut_exchange_row_label(
                            s,
                            i,
                            p,
                            NAME_SIZE,
                            ptr::null_mut(),
                            0,
                            ptr::null_mut(),
                            ptr::null_mut(),
                            ptr::null_mut(),
                            e,
                        ),
                        Collection::MeshLabels => x::gamut_exchange_mesh_label(
                            s,
                            i,
                            p,
                            NAME_SIZE,
                            ptr::null_mut(),
                            0,
                            ptr::null_mut(),
                            ptr::null_mut(),
                            ptr::null_mut(),
                            ptr::null_mut(),
                            e,
                        ),
                    }
                })?;
                Ok(string(&name))
            })
            .collect()
    }

    /// Any quantity's units, support, element type and dimensions.
    pub fn describe(&self, name: &str) -> Result<Description> {
        let (s, index) = (self.handle(), self.find(Collection::Quantities, name)?);
        let (mut units, mut support) = ([0u8; NAME_SIZE], [0u8; NAME_SIZE]);
        let (mut rank, mut dtype) = (0, 0);
        call(|e| unsafe {
            x::gamut_exchange_quantity_info(
                s,
                index,
                ptr::null_mut(),
                0,
                units.as_mut_ptr().cast(),
                NAME_SIZE,
                support.as_mut_ptr().cast(),
                NAME_SIZE,
                &mut rank,
                ptr::null_mut(),
                e,
            )
        })?;
        call(|e| unsafe { x::gamut_exchange_quantity_dtype(s, index, &mut dtype, e) })?;
        let dimensions = (0..rank)
            .map(|d| {
                let mut dimension = [0u8; NAME_SIZE];
                let (mut role, mut length) = (0, 0);
                call(|e| unsafe {
                    x::gamut_exchange_quantity_dimension(
                        s,
                        index,
                        d,
                        &mut role,
                        dimension.as_mut_ptr().cast(),
                        NAME_SIZE,
                        &mut length,
                        e,
                    )
                })?;
                Ok(Dimension {
                    role: Role::of(role)?,
                    name: string(&dimension),
                    extent: size(length)?,
                })
            })
            .collect::<Result<_>>()?;
        Ok(Description {
            units: string(&units),
            support: Some(string(&support)).filter(|s| !s.is_empty()),
            dtype: Dtype::of(dtype)?,
            dimensions,
        })
    }

    /// Every value of a constant, row quantity or node field on a fixed or
    /// moving support, as stored: T is its element type.
    pub fn typed_values<T: Value>(&self, name: &str) -> Result<Block<T>> {
        let (s, index) = (self.handle(), self.find(Collection::Quantities, name)?);
        let shape = self.describe(name)?.shape();
        let (mut n, mut missing) = (0, 0);
        call(|e| unsafe {
            x::gamut_exchange_quantity_typed_values(
                s,
                index,
                T::DTYPE,
                ptr::null_mut(),
                0,
                ptr::null_mut(),
                0,
                &mut n,
                &mut missing,
                e,
            )
        })?;
        let mut values = buffer::<T>(&[size(n)?])?;
        let mut reasons = buffer::<u8>(&[values.len()])?;
        let capacity = n;
        call(|e| unsafe {
            x::gamut_exchange_quantity_typed_values(
                s,
                index,
                T::DTYPE,
                out(&mut values).cast(),
                capacity,
                out(&mut reasons),
                capacity,
                &mut n,
                &mut missing,
                e,
            )
        })?;
        Block::from_core(shape, values, reasons, missing)
    }

    /// The value of a constant, as stored: T is its element type.
    pub fn constant<T: Value>(&self, name: &str) -> Result<T> {
        if !self.describe(name)?.dimensions.is_empty() {
            return Err(Error::new(
                "",
                format!("{name} has dimensions; it is not a constant"),
            ));
        }
        let values = self.typed_values::<T>(name)?.values;
        values
            .first()
            .copied()
            .ok_or_else(|| Error::new("", format!("{name} holds no value")))
    }

    /// Row values or a node field on a fixed or moving support, for the rows
    /// whose IDs `rows` holds, in that order. A span selects positions of a
    /// dimension other than the rows; the others are read whole. The block
    /// keeps every dimension, even an empty or single one.
    pub fn block<T: Value>(
        &self,
        name: &str,
        rows: &[i64],
        spans: &[Span<'_>],
    ) -> Result<Block<T>> {
        Ok(self
            .read_block(name, BlockReader::Dense, rows, spans)?
            .block)
    }

    /// A cell field on `support`, the fixed or moving support it must be on,
    /// for the rows whose IDs `rows` holds, in that order. A span naming the
    /// support selects cells by position in [`StudyView::cells`]' order.
    pub fn cell_block<T: Value>(
        &self,
        name: &str,
        support: &str,
        rows: &[i64],
        spans: &[Span<'_>],
    ) -> Result<Block<T>> {
        Ok(self
            .read_block(name, BlockReader::Cells(support), rows, spans)?
            .block)
    }

    /// A node field on `support`, the changing support it must be on, for
    /// the rows whose IDs `rows` holds, in that order. Each row brings all
    /// its sampled sites, so a span selects a fixed axis only.
    pub fn changing_block<T: Value>(
        &self,
        name: &str,
        support: &str,
        rows: &[i64],
        spans: &[Span<'_>],
    ) -> Result<ChangingBlock<T>> {
        self.read_block(name, BlockReader::Changing(support), rows, spans)
    }

    /// A cell field on `support`, the changing support it must be on, as
    /// [`StudyView::changing_block`], with its own offsets in cell samples.
    pub fn changing_cell_block<T: Value>(
        &self,
        name: &str,
        support: &str,
        rows: &[i64],
        spans: &[Span<'_>],
    ) -> Result<ChangingBlock<T>> {
        self.read_block(name, BlockReader::ChangingCells(support), rows, spans)
    }

    // A block as `how` reads it; the selection is empty unless packed.
    fn read_block<T: Value>(
        &self,
        name: &str,
        how: BlockReader<'_>,
        rows: &[i64],
        spans: &[Span<'_>],
    ) -> Result<ChangingBlock<T>> {
        let (s, index) = (self.handle(), self.find(Collection::Quantities, name)?);
        let support = match how {
            BlockReader::Dense => None,
            BlockReader::Cells(on) => Some(on),
            BlockReader::Changing(on) => Some(on),
            BlockReader::ChangingCells(on) => Some(on),
        };
        let support = support.map(c).transpose()?;
        let on = support.as_ref().map_or(ptr::null(), |s| s.as_ptr());
        let packed = !matches!(how, BlockReader::Dense | BlockReader::Cells(_));
        let reader = if matches!(how, BlockReader::ChangingCells(_)) {
            x::gamut_exchange_changing_cell_block
        } else {
            x::gamut_exchange_typed_block
        };
        let mut rank = 0;
        call(|e| unsafe {
            x::gamut_exchange_quantity_info(
                s,
                index,
                ptr::null_mut(),
                0,
                ptr::null_mut(),
                0,
                ptr::null_mut(),
                0,
                &mut rank,
                ptr::null_mut(),
                e,
            )
        })?;
        let rank = size(rank)?;
        let names = spans
            .iter()
            .map(|span| c(span.dimension))
            .collect::<Result<Vec<_>>>()?;
        let spans = spans
            .iter()
            .zip(&names)
            .map(|(span, name)| {
                Ok(x::gamut_exchange_span {
                    dimension: name.as_ptr(),
                    start: extent(span.start)?,
                    count: extent(span.count)?,
                })
            })
            .collect::<Result<Vec<_>>>()?;
        // The shape first, with no buffers, then the values, and the selection
        // of a packed block, into buffers of exactly that size.
        let read = |values: &mut [T], reasons: &mut [u8], ids: &mut [i64], offsets: &mut [i64]| {
            let mut extents = vec![0; rank];
            let (mut n, mut missing) = (0, 0);
            call(|e| unsafe {
                if let BlockReader::Cells(_) = how {
                    return x::gamut_exchange_cell_block(
                        s,
                        index,
                        on,
                        rows.as_ptr(),
                        count(rows.len()),
                        spans.as_ptr(),
                        count(spans.len()),
                        extents.as_mut_ptr(),
                        count(rank),
                        T::DTYPE,
                        out(values).cast(),
                        count(values.len()),
                        out(reasons),
                        count(reasons.len()),
                        &mut n,
                        &mut missing,
                        e,
                    );
                }
                reader(
                    s,
                    index,
                    on,
                    rows.as_ptr(),
                    count(rows.len()),
                    spans.as_ptr(),
                    count(spans.len()),
                    extents.as_mut_ptr(),
                    count(rank),
                    T::DTYPE,
                    out(values).cast(),
                    count(values.len()),
                    out(reasons),
                    count(reasons.len()),
                    out(ids),
                    count(ids.len()),
                    out(offsets),
                    count(offsets.len()),
                    &mut n,
                    &mut missing,
                    e,
                )
            })
            .map(|()| (extents, n, missing))
        };
        let (_, n, _) = read(&mut [], &mut [], &mut [], &mut [])?;
        let mut values = buffer::<T>(&[size(n)?])?;
        let mut reasons = buffer::<u8>(&[values.len()])?;
        // Zero rows still take the one offset; values of no extent still
        // take the selection.
        let mut selection = Selection::default();
        if packed {
            selection.instance_ids.resize(rows.len(), 0);
            selection.row_offsets.resize(rows.len() + 1, 0);
        }
        let (extents, _, missing) = read(
            &mut values,
            &mut reasons,
            &mut selection.instance_ids,
            &mut selection.row_offsets,
        )?;
        let shape = extents.into_iter().map(size).collect::<Result<_>>()?;
        Ok(ChangingBlock {
            block: Block::from_core(shape, values, reasons, missing)?,
            selection,
        })
    }

    /// A fixed support without the cells of a mesh. [`Self::geometry`] and
    /// [`Self::row_geometry`] give sites, points and cells together.
    pub fn support(&self, name: &str) -> Result<Support> {
        let (s, index) = (self.handle(), self.find(Collection::Supports, name)?);
        let mut units = [0u8; NAME_SIZE];
        let (mut n, mut dimensions) = (0, 0);
        call(|e| unsafe {
            x::gamut_exchange_support(
                s,
                index,
                ptr::null_mut(),
                0,
                units.as_mut_ptr().cast(),
                NAME_SIZE,
                &mut n,
                e,
            )
        })?;
        call(|e| unsafe { x::gamut_exchange_support_dimensions(s, index, &mut dimensions, e) })?;
        let mut site_ids = buffer(&[size(n)?])?;
        let mut points = buffer(&[site_ids.len(), size(dimensions)?])?;
        call(|e| unsafe {
            x::gamut_exchange_support_sites_nd(
                s,
                index,
                dimensions,
                out(&mut site_ids),
                count(site_ids.len()),
                out(&mut points),
                count(points.len()),
                e,
            )
        })?;
        Ok(Support {
            units: string(&units),
            dimensions: size(dimensions)?,
            site_ids,
            points,
        })
    }

    /// The cells of a fixed or moving support; none for a point set.
    pub fn cells(&self, support: &str) -> Result<Option<Cells>> {
        let (s, index) = (self.handle(), self.find(Collection::Supports, support)?);
        let (mut n, mut refs) = (0, 0);
        call(|e| unsafe { x::gamut_exchange_cell_counts(s, index, &mut n, &mut refs, e) })?;
        if n == 0 {
            return Ok(None);
        }
        let mut cells = Cells::sized(size(n)?, size(refs)?)?;
        call(|e| unsafe {
            x::gamut_exchange_cells(
                s,
                index,
                out(&mut cells.ids),
                count(cells.ids.len()),
                out(&mut cells.types),
                count(cells.types.len()),
                out(&mut cells.offsets),
                count(cells.offsets.len()),
                out(&mut cells.node_ids),
                count(cells.node_ids.len()),
                e,
            )
        })?;
        Ok(Some(cells))
    }

    /// Any support, to choose its reader.
    pub fn support_info(&self, name: &str) -> Result<SupportInfo> {
        self.support_at(self.find(Collection::Supports, name)?)
    }

    fn support_at(&self, index: i64) -> Result<SupportInfo> {
        let s = self.handle();
        let mut units = [0u8; NAME_SIZE];
        let (mut kind, mut instances, mut sites, mut samples, mut dimensions) = (0, 0, 0, 0, 0);
        call(|e| unsafe {
            x::gamut_exchange_support_info(
                s,
                index,
                ptr::null_mut(),
                0,
                units.as_mut_ptr().cast(),
                NAME_SIZE,
                &mut kind,
                &mut instances,
                &mut sites,
                &mut samples,
                e,
            )
        })?;
        call(|e| unsafe { x::gamut_exchange_support_dimensions(s, index, &mut dimensions, e) })?;
        Ok(SupportInfo {
            kind: SupportKind::of(kind)?,
            units: string(&units),
            dimensions: size(dimensions)?,
            n_instances: size(instances)?,
            n_sites: size(sites)?,
            n_samples: size(samples)?,
        })
    }

    /// A moving support.
    pub fn moving_support(&self, name: &str) -> Result<MovingSupport> {
        let (s, index) = (self.handle(), self.find(Collection::Supports, name)?);
        let about = self.support_at(index)?;
        let dimensions = extent(about.dimensions)?;
        // A changing catalog is no rectangle: the core refuses any other kind
        // before buffers are sized for it.
        call(|e| unsafe {
            x::gamut_exchange_moving_support(
                s,
                index,
                dimensions,
                ptr::null_mut(),
                0,
                ptr::null_mut(),
                0,
                ptr::null_mut(),
                0,
                ptr::null_mut(),
                0,
                ptr::null_mut(),
                ptr::null_mut(),
                0,
                e,
            )
        })?;
        let mut m = MovingSupport {
            shape: vec![about.n_instances, about.n_sites, about.dimensions],
            instance_ids: buffer(&[about.n_instances])?,
            site_ids: buffer(&[about.n_sites])?,
            points: buffer(&[about.n_instances, about.n_sites, about.dimensions])?,
            selectors: buffer(&[self.row_count()?])?,
            units: about.units,
            group: None,
        };
        let mut group = [0u8; NAME_SIZE];
        let mut has_group = 0;
        call(|e| unsafe {
            x::gamut_exchange_moving_support(
                s,
                index,
                dimensions,
                out(&mut m.instance_ids),
                count(m.instance_ids.len()),
                out(&mut m.site_ids),
                count(m.site_ids.len()),
                out(&mut m.points),
                count(m.points.len()),
                out(&mut m.selectors),
                count(m.selectors.len()),
                &mut has_group,
                group.as_mut_ptr().cast(),
                NAME_SIZE,
                e,
            )
        })?;
        m.group = (has_group != 0).then(|| string(&group));
        Ok(m)
    }

    /// The vector and reference shape of a support whose positions are fields.
    /// [`StudyView::row_geometry`] gives the shape of a row.
    pub fn position_field_support(&self, name: &str) -> Result<PositionFieldSupport> {
        let (s, index) = (self.handle(), self.find(Collection::Supports, name)?);
        let about = self.support_at(index)?;
        let dimensions = extent(about.dimensions)?;
        let mut vector = [0u8; NAME_SIZE];
        let mut has_reference = 0;
        // The core refuses any other kind before buffers are sized for it.
        call(|e| unsafe {
            x::gamut_exchange_position_field_support(
                s,
                index,
                dimensions,
                vector.as_mut_ptr().cast(),
                NAME_SIZE,
                ptr::null_mut(),
                0,
                &mut has_reference,
                ptr::null_mut(),
                0,
                e,
            )
        })?;
        let mut site_ids = buffer(&[about.n_sites])?;
        let referenced = usize::from(has_reference != 0);
        let mut points = buffer(&[about.n_sites, about.dimensions, referenced])?;
        call(|e| unsafe {
            x::gamut_exchange_position_field_support(
                s,
                index,
                dimensions,
                ptr::null_mut(),
                0,
                out(&mut site_ids),
                count(site_ids.len()),
                ptr::null_mut(),
                out(&mut points),
                count(points.len()),
                e,
            )
        })?;
        Ok(PositionFieldSupport {
            units: about.units,
            dimensions: about.dimensions,
            vector: string(&vector),
            site_ids,
            reference: (has_reference != 0).then_some(points),
        })
    }

    /// The sites, points and cells that a row has on any support. Where the
    /// positions are fields, a row with a missing one is refused.
    pub fn row_geometry(&self, name: &str, row: i64) -> Result<Geometry> {
        let index = self.find(Collection::Supports, name)?;
        let about = self.support_at(index)?;
        match about.kind {
            SupportKind::Fixed => self.geometry(name, 0),
            SupportKind::Moving | SupportKind::Changing => {
                self.geometry(name, self.row_instances(name, &[row])?[0])
            }
            SupportKind::PositionFields => {
                let mut site_ids = buffer(&[about.n_sites])?;
                let mut points = buffer::<f64>(&[about.n_sites, about.dimensions])?;
                let dimensions = extent(about.dimensions)?;
                // The site IDs alone: a damaged reference shape is none of the row's.
                call(|e| unsafe {
                    x::gamut_exchange_position_field_support(
                        self.handle(),
                        index,
                        dimensions,
                        ptr::null_mut(),
                        0,
                        out(&mut site_ids),
                        count(site_ids.len()),
                        ptr::null_mut(),
                        ptr::null_mut(),
                        0,
                        e,
                    )
                })?;
                call(|e| unsafe {
                    x::gamut_exchange_row_positions(
                        self.handle(),
                        index,
                        row,
                        dimensions,
                        points.as_mut_ptr(),
                        count(points.len()),
                        e,
                    )
                })?;
                Ok(Geometry { instance: None, site_ids, points, cells: self.cells(name)? })
            }
        }
    }

    /// A changing support's catalog.
    pub fn catalog(&self, name: &str) -> Result<Catalog> {
        let (s, index) = (self.handle(), self.find(Collection::Supports, name)?);
        let about = self.support_at(index)?;
        let dimensions = extent(about.dimensions)?;
        let mut k = Catalog {
            dimensions: about.dimensions,
            instance_ids: buffer(&[about.n_instances])?,
            geometry: buffer(&[about.n_instances + 1])?,
            site_ids: buffer(&[about.n_sites])?,
            points: buffer(&[about.n_sites, about.dimensions])?,
            units: about.units,
            group: None,
        };
        call(|e| unsafe {
            x::gamut_exchange_support_catalog_nd(
                s,
                index,
                dimensions,
                out(&mut k.instance_ids),
                count(k.instance_ids.len()),
                out(&mut k.geometry),
                count(k.geometry.len()),
                out(&mut k.site_ids),
                count(k.site_ids.len()),
                out(&mut k.points),
                count(k.points.len()),
                e,
            )
        })?;
        let mut group = [0u8; NAME_SIZE];
        let mut has_group = 0;
        call(|e| unsafe {
            x::gamut_exchange_support_group(
                s,
                index,
                &mut has_group,
                group.as_mut_ptr().cast(),
                NAME_SIZE,
                e,
            )
        })?;
        k.group = (has_group != 0).then(|| string(&group));
        Ok(k)
    }

    /// The instance each row whose ID `rows` holds selects on a changing
    /// support, in that order, even one that holds no field. A field's block
    /// carries its own selection.
    pub fn selection(&self, support: &str, rows: &[i64]) -> Result<Selection> {
        let index = self.find(Collection::Supports, support)?;
        let mut picked = Selection {
            instance_ids: vec![0; rows.len()],
            row_offsets: vec![0; rows.len() + 1],
        };
        call(|e| unsafe {
            x::gamut_exchange_support_selection(
                self.handle(),
                index,
                rows.as_ptr(),
                count(rows.len()),
                out(&mut picked.instance_ids),
                count(picked.instance_ids.len()),
                out(&mut picked.row_offsets),
                count(picked.row_offsets.len()),
                ptr::null_mut(),
                e,
            )
        })?;
        Ok(picked)
    }

    /// The instance ID that each of the rows has on a moving or changing
    /// support.
    pub fn row_instances(&self, support: &str, rows: &[i64]) -> Result<Vec<i64>> {
        let index = self.find(Collection::Supports, support)?;
        let mut instances = vec![0; rows.len()];
        call(|e| unsafe {
            x::gamut_exchange_row_instances(
                self.handle(),
                index,
                rows.as_ptr(),
                count(rows.len()),
                out(&mut instances),
                count(rows.len()),
                e,
            )
        })?;
        Ok(instances)
    }

    /// One instance of a moving or changing support, read alone. A fixed
    /// support is one instance, whatever `instance` is.
    /// [`StudyView::row_instances`] gives the instance of a row.
    pub fn geometry(&self, name: &str, instance: i64) -> Result<Geometry> {
        let (s, index) = (self.handle(), self.find(Collection::Supports, name)?);
        let about = self.support_at(index)?;
        let (mut sites, mut n, mut refs) = (0, 0, 0);
        call(|e| unsafe {
            x::gamut_exchange_instance_info(s, index, instance, &mut sites, &mut n, &mut refs, e)
        })?;
        let mut has_cells = c_int::from(n > 0);
        if about.kind == SupportKind::Changing {
            call(|e| unsafe {
                x::gamut_exchange_changing_cell_info(
                    s,
                    index,
                    &mut has_cells,
                    ptr::null_mut(),
                    ptr::null_mut(),
                    ptr::null_mut(),
                    e,
                )
            })?;
        }
        let dimensions = extent(about.dimensions)?;
        let mut cells = Cells::sized(size(n)?, size(refs)?)?;
        let mut geometry = Geometry {
            instance: (about.kind != SupportKind::Fixed).then_some(instance),
            site_ids: buffer(&[size(sites)?])?,
            points: buffer(&[size(sites)?, about.dimensions])?,
            cells: None,
        };
        call(|e| unsafe {
            x::gamut_exchange_instance(
                s,
                index,
                instance,
                dimensions,
                out(&mut geometry.site_ids),
                sites,
                out(&mut geometry.points),
                count(geometry.points.len()),
                out(&mut cells.ids),
                out(&mut cells.types),
                n,
                out(&mut cells.offsets),
                count(cells.offsets.len()),
                out(&mut cells.node_ids),
                refs,
                e,
            )
        })?;
        geometry.cells = (has_cells != 0).then_some(cells);
        Ok(geometry)
    }

    /// The cells of a changing support; none when it declares none.
    pub fn changing_cells(&self, support: &str) -> Result<Option<ChangingCells>> {
        let (s, index) = (self.handle(), self.find(Collection::Supports, support)?);
        let (mut has_cells, mut n, mut refs) = (0, 0, 0);
        call(|e| unsafe {
            x::gamut_exchange_changing_cell_info(
                s,
                index,
                &mut has_cells,
                &mut n,
                &mut refs,
                ptr::null_mut(),
                e,
            )
        })?;
        if has_cells == 0 {
            return Ok(None);
        }
        let mut changing = ChangingCells {
            cells: Cells::sized(size(n)?, size(refs)?)?,
            instance_offsets: buffer(&[self.support_at(index)?.n_instances + 1])?,
        };
        let (bounds, cells) = (&mut changing.instance_offsets, &mut changing.cells);
        call(|e| unsafe {
            x::gamut_exchange_changing_cells(
                s,
                index,
                out(bounds),
                count(bounds.len()),
                out(&mut cells.ids),
                count(cells.ids.len()),
                out(&mut cells.types),
                count(cells.types.len()),
                out(&mut cells.offsets),
                count(cells.offsets.len()),
                out(&mut cells.node_ids),
                count(cells.node_ids.len()),
                e,
            )
        })?;
        Ok(Some(changing))
    }

    pub fn axis(&self, name: &str) -> Result<Axis> {
        let (s, index) = (self.handle(), self.find(Collection::Axes, name)?);
        let mut units = [0u8; NAME_SIZE];
        let (mut kind, mut length) = (0, 0);
        call(|e| unsafe {
            x::gamut_exchange_axis(
                s,
                index,
                ptr::null_mut(),
                0,
                &mut kind,
                units.as_mut_ptr().cast(),
                NAME_SIZE,
                &mut length,
                e,
            )
        })?;
        match kind {
            x::GAMUT_EXCHANGE_COORDINATES => {
                let mut coordinates = buffer(&[size(length)?])?;
                call(|e| unsafe {
                    x::gamut_exchange_axis_coordinates(s, index, out(&mut coordinates), length, e)
                })?;
                Ok(Axis::Coordinates {
                    units: string(&units),
                    coordinates,
                })
            }
            x::GAMUT_EXCHANGE_LABELS => (0..length)
                .map(|k| {
                    let mut label = [0u8; CATEGORY_SIZE];
                    call(|e| unsafe {
                        x::gamut_exchange_axis_label(
                            s,
                            index,
                            k,
                            label.as_mut_ptr().cast(),
                            CATEGORY_SIZE,
                            ptr::null_mut(),
                            e,
                        )
                    })?;
                    Ok(string(&label))
                })
                .collect::<Result<_>>()
                .map(Axis::Labels),
            x::GAMUT_EXCHANGE_INDEX => Ok(Axis::Index(size(length)?)),
            _ => Err(unknown("axis kind", kind)),
        }
    }

    /// Whether the file says that the quantity is a result. `false` where it
    /// does not say, and for an input or a constant.
    pub fn is_result(&self, name: &str) -> Result<bool> {
        let index = self.find(Collection::Quantities, name)?;
        let mut result = 0;
        call(|e| unsafe {
            x::gamut_exchange_quantity_is_result(self.handle(), index, &mut result, e)
        })?;
        Ok(result != 0)
    }

    /// The input declaration of a quantity, when it has one.
    pub fn input(&self, name: &str) -> Result<Option<Input>> {
        let index = self.find(Collection::Quantities, name)?;
        let mut role = [0u8; NAME_SIZE];
        let (mut declared, mut has_bounds, mut lower, mut upper) = (0, 0, 0.0, 0.0);
        call(|e| unsafe {
            x::gamut_exchange_quantity_input(
                self.handle(),
                index,
                &mut declared,
                role.as_mut_ptr().cast(),
                NAME_SIZE,
                &mut has_bounds,
                &mut lower,
                &mut upper,
                e,
            )
        })?;
        Ok((declared != 0).then(|| Input {
            role: string(&role),
            bounds: (has_bounds != 0).then_some((lower, upper)),
        }))
    }

    /// The BitRound mantissa count the producer declared for a result, when
    /// declared. No value is rounded or checked against it.
    pub fn round_bits(&self, name: &str) -> Result<Option<i64>> {
        let index = self.find(Collection::Quantities, name)?;
        let (mut present, mut bits) = (0, 0);
        call(|e| unsafe {
            x::gamut_exchange_quantity_round_bits(self.handle(), index, &mut present, &mut bits, e)
        })?;
        Ok((present != 0).then_some(bits))
    }

    /// The result a quantity describes, when it declares one.
    pub fn relation(&self, name: &str) -> Result<Option<Relation>> {
        let index = self.find(Collection::Quantities, name)?;
        let (mut of, mut statistic) = ([0u8; NAME_SIZE], [0u8; NAME_SIZE]);
        let (mut method, mut with_respect_to) = ([0u8; DISPLAY_SIZE], [0u8; NAME_SIZE]);
        let (mut present, mut has_q, mut q) = (0, 0, 0.0);
        call(|e| unsafe {
            x::gamut_exchange_quantity_relation(
                self.handle(),
                index,
                &mut present,
                of.as_mut_ptr().cast(),
                NAME_SIZE,
                statistic.as_mut_ptr().cast(),
                NAME_SIZE,
                method.as_mut_ptr().cast(),
                DISPLAY_SIZE,
                &mut has_q,
                &mut q,
                with_respect_to.as_mut_ptr().cast(),
                NAME_SIZE,
                e,
            )
        })?;
        // C writes "" for a part not declared; the core never holds an empty one.
        let part = |buffer: &[u8]| Some(string(buffer)).filter(|s| !s.is_empty());
        Ok((present != 0).then(|| Relation {
            of: string(&of),
            statistic: part(&statistic),
            q: (has_q != 0).then_some(q),
            method: part(&method),
            with_respect_to: part(&with_respect_to),
        }))
    }

    /// A field's vector component, when it declares one.
    pub fn component(&self, name: &str) -> Result<Option<Component>> {
        let index = self.find(Collection::Quantities, name)?;
        let (mut vector, mut axis) = ([0u8; NAME_SIZE], [0u8; NAME_SIZE]);
        let mut present = 0;
        call(|e| unsafe {
            x::gamut_exchange_quantity_component(
                self.handle(),
                index,
                &mut present,
                vector.as_mut_ptr().cast(),
                NAME_SIZE,
                axis.as_mut_ptr().cast(),
                NAME_SIZE,
                e,
            )
        })?;
        Ok((present != 0).then(|| Component {
            vector: string(&vector),
            axis: string(&axis),
        }))
    }

    /// The group label a time input names as its run group, when it names
    /// one.
    pub fn run_group(&self, name: &str) -> Result<Option<String>> {
        let index = self.find(Collection::Quantities, name)?;
        let mut label = [0u8; NAME_SIZE];
        let mut present = 0;
        call(|e| unsafe {
            x::gamut_exchange_quantity_run_group(
                self.handle(),
                index,
                &mut present,
                label.as_mut_ptr().cast(),
                NAME_SIZE,
                e,
            )
        })?;
        Ok((present != 0).then(|| string(&label)))
    }

    /// The group label the study names as its generalisation group, when it
    /// names one.
    pub fn generalisation_group(&self) -> Result<Option<String>> {
        let mut label = [0u8; NAME_SIZE];
        let mut present = 0;
        call(|e| unsafe {
            x::gamut_exchange_get_generalisation_group(
                self.handle(),
                &mut present,
                label.as_mut_ptr().cast(),
                NAME_SIZE,
                e,
            )
        })?;
        Ok((present != 0).then(|| string(&label)))
    }

    /// A correspondence, its pairs in stored order.
    pub fn correspondence(&self, name: &str) -> Result<Correspondence> {
        let (s, index) = (self.handle(), self.find(Collection::Correspondences, name)?);
        let (mut from, mut to) = ([0u8; NAME_SIZE], [0u8; NAME_SIZE]);
        let mut n = 0;
        call(|e| unsafe {
            x::gamut_exchange_correspondence(
                s,
                index,
                ptr::null_mut(),
                0,
                from.as_mut_ptr().cast(),
                NAME_SIZE,
                to.as_mut_ptr().cast(),
                NAME_SIZE,
                &mut n,
                e,
            )
        })?;
        let mut pairs = Correspondence {
            from_support: string(&from),
            to_support: string(&to),
            from_sites: buffer(&[size(n)?])?,
            to_sites: buffer(&[size(n)?])?,
        };
        call(|e| unsafe {
            x::gamut_exchange_correspondence_pairs(
                s,
                index,
                out(&mut pairs.from_sites),
                out(&mut pairs.to_sites),
                n,
                e,
            )
        })?;
        Ok(pairs)
    }

    /// A row label, its codes in the width they are stored with.
    pub fn row_label(&self, name: &str) -> Result<RowLabel> {
        let (s, index) = (self.handle(), self.find(Collection::RowLabels, name)?);
        let mut role = [0u8; NAME_SIZE];
        let (mut n_categories, mut dtype, mut n) = (0, 0, 0);
        call(|e| unsafe {
            x::gamut_exchange_row_label(
                s,
                index,
                ptr::null_mut(),
                0,
                role.as_mut_ptr().cast(),
                NAME_SIZE,
                &mut n_categories,
                &mut dtype,
                &mut n,
                e,
            )
        })?;
        let categories = categories(n_categories, |k, category, e| unsafe {
            x::gamut_exchange_row_label_category(
                s,
                index,
                k,
                category,
                CATEGORY_SIZE,
                ptr::null_mut(),
                e,
            )
        })?;
        let codes = label_codes(dtype, n, &|width, codes, capacity, n, e| unsafe {
            x::gamut_exchange_row_label_codes(s, index, width, codes, capacity, n, e)
        })?;
        Ok(RowLabel {
            role: string(&role),
            categories,
            codes,
        })
    }

    /// A mesh label, its codes in the width they are stored with.
    pub fn mesh_label(&self, name: &str) -> Result<MeshLabel> {
        let (s, index) = (self.handle(), self.find(Collection::MeshLabels, name)?);
        let mut support = [0u8; NAME_SIZE];
        let (mut dimension, mut n_categories, mut dtype, mut n) = (0, 0, 0, 0);
        call(|e| unsafe {
            x::gamut_exchange_mesh_label(
                s,
                index,
                ptr::null_mut(),
                0,
                support.as_mut_ptr().cast(),
                NAME_SIZE,
                &mut dimension,
                &mut n_categories,
                &mut dtype,
                &mut n,
                e,
            )
        })?;
        let categories = categories(n_categories, |k, category, e| unsafe {
            x::gamut_exchange_mesh_label_category(
                s,
                index,
                k,
                category,
                CATEGORY_SIZE,
                ptr::null_mut(),
                e,
            )
        })?;
        // C counts no categories for a label without a dictionary.
        let categories = (!categories.is_empty()).then_some(categories);
        // The core gives the codes for the support and dimension it labels.
        let codes = label_codes(dtype, n, &|width, codes, capacity, n, e| unsafe {
            x::gamut_exchange_mesh_label_codes(
                s,
                index,
                support.as_ptr().cast(),
                dimension,
                width,
                codes,
                capacity,
                n,
                e,
            )
        })?;
        Ok(MeshLabel {
            support: string(&support),
            dimension: Role::of(dimension)?,
            categories,
            codes,
        })
    }

    /// What a prediction from a contract claims made it; none for any other
    /// study.
    pub fn attribution(&self) -> Result<Option<Attribution>> {
        let mut a = ptr::null();
        call(|e| unsafe { x::gamut_exchange_attribution_view(self.handle(), &mut a, e) })?;
        if a.is_null() {
            return Ok(None);
        }
        // Valid while this study lives; everything is copied out.
        let a = unsafe { &*a };
        let operations = unsafe { slice(a.operations, a.n_operations) }
            .iter()
            .map(|op| unsafe { binding(op) })
            .collect();
        Ok(Some(Attribution {
            model: Identity {
                file_id: unsafe { owned(a.model_id) },
                revision: a.model_revision,
            },
            query: Identity {
                file_id: unsafe { owned(a.query_id) },
                revision: a.query_revision,
            },
            operations,
        }))
    }

    // --- new files -------------------------------------------------------------
    // Each publishes a new file and never replaces one. It returns the core's
    // notice after publication: "" or a cleanup notice beginning
    // "published; ". A refusal publishes nothing.

    pub fn create(&self, path: &str) -> Result<String> {
        self.create_with(path, &Options::new())
    }

    /// [`StudyView::create`] with options.
    pub fn create_with(&self, path: &str, options: &Options) -> Result<String> {
        let (path, given) = (c(path)?, options.given()?);
        published(|e| unsafe {
            x::gamut_exchange_create_with(self.handle(), path.as_ptr(), given.0, e)
        })
    }

    /// Revision `revision` of this study with what `results`, a study without
    /// file_id, holds for some of its rows: quantities this study lacks and
    /// values it is missing. Nothing it holds changes. Look at the status of
    /// the rows filled in, which can still say that a run failed.
    pub fn add_results(
        &self,
        results: &StudyView,
        revision: i64,
        path: &str,
        how: &Adding<'_>,
        options: &Options,
    ) -> Result<Added> {
        let (path, given) = (c(path)?, options.given()?);
        let rows: Vec<i64> = how.status.iter().map(|s| s.0).collect();
        let names: Vec<&str> = how.status.iter().map(|s| s.1).collect();
        let names = c_all(&names)?;
        let categories = pointers(&names);
        let (mut values, mut repeated, mut compared) = (0, 0, 0);
        let notice = published(|e| unsafe {
            x::gamut_exchange_add_results(
                self.handle(),
                results.handle(),
                revision,
                path.as_ptr(),
                c_int::from(how.belong),
                how.missing.map_or(0, |reason| reason as c_int),
                rows.as_ptr(),
                categories.as_ptr(),
                count(rows.len()),
                given.0,
                &mut values,
                &mut repeated,
                &mut compared,
                e,
            )
        })?;
        Ok(Added {
            values,
            repeated,
            compared,
            notice,
        })
    }

    /// Revision `revision` of this study with batch's rows after its own:
    /// the number of rows batch added, and the notice.
    pub fn create_revision(
        &self,
        batch: &StudyView,
        revision: i64,
        path: &str,
    ) -> Result<(i64, String)> {
        self.create_revision_with(batch, revision, path, &Options::new())
    }

    /// [`StudyView::create_revision`] with options.
    pub fn create_revision_with(
        &self,
        batch: &StudyView,
        revision: i64,
        path: &str,
        options: &Options,
    ) -> Result<(i64, String)> {
        let (path, given) = (c(path)?, options.given()?);
        let mut appended = 0;
        let notice = published(|e| unsafe {
            x::gamut_exchange_create_revision_with(
                self.handle(),
                batch.handle(),
                revision,
                path.as_ptr(),
                given.0,
                &mut appended,
                e,
            )
        })?;
        Ok((appended, notice))
    }

    /// A model contract whose layout is this study, of no rows and no
    /// identity of its own, with the operations in any order.
    pub fn create_contract(
        &self,
        model_id: &str,
        revision: i64,
        parent: Option<i64>,
        operations: &[Operation<'_>],
        path: &str,
    ) -> Result<String> {
        self.create_contract_with(
            model_id,
            revision,
            parent,
            operations,
            path,
            &Options::new(),
        )
    }

    /// [`StudyView::create_contract`] with options.
    pub fn create_contract_with(
        &self,
        model_id: &str,
        revision: i64,
        parent: Option<i64>,
        operations: &[Operation<'_>],
        path: &str,
        options: &Options,
    ) -> Result<String> {
        let (model_id, path, given) = (c(model_id)?, c(path)?, options.given()?);
        let strings = operations
            .iter()
            .map(|op| {
                let (results, keys): (Vec<&str>, Vec<&str>) = op
                    .results
                    .iter()
                    .map(|(r, k)| (r.as_str(), k.as_str()))
                    .unzip();
                Ok((
                    c(&op.name)?,
                    c(&op.type_)?,
                    op.repr.as_deref().map(c).transpose()?,
                    c_all(&op.inputs)?,
                    c_all(&results)?,
                    c_all(&keys)?,
                ))
            })
            .collect::<Result<Vec<_>>>()?;
        let lists: Vec<_> = strings
            .iter()
            .map(|s| (pointers(&s.3), pointers(&s.4), pointers(&s.5)))
            .collect();
        let ops: Vec<_> = operations
            .iter()
            .zip(strings.iter().zip(&lists))
            .map(|(op, ((name, type_, repr, ..), (inputs, results, keys)))| {
                x::gamut_exchange_operation {
                    name: name.as_ptr(),
                    type_: type_.as_ptr(),
                    repr: repr.as_ref().map_or(ptr::null(), |r| r.as_ptr()),
                    inputs: inputs.as_ptr(),
                    n_inputs: count(inputs.len()),
                    results: results.as_ptr(),
                    outputs: keys.as_ptr(),
                    n_outputs: count(results.len()),
                    numbers: op.numbers.map_or(ptr::null(), NumbersView::handle),
                }
            })
            .collect();
        let spec = x::gamut_exchange_contract_spec {
            layout: self.handle(),
            file_id: model_id.as_ptr(),
            revision,
            has_parent: c_int::from(parent.is_some()),
            parent_revision: parent.unwrap_or(0),
            operations: ops.as_ptr(),
            n_operations: count(ops.len()),
        };
        published(|e| unsafe {
            x::gamut_exchange_create_contract_with(&spec, path.as_ptr(), given.0, e)
        })
    }
}

/// A study this object owns: a new one to build, or one read from a file,
/// a snapshot the builders refuse. It derefs to its [`StudyView`].
pub struct Study {
    s: *mut x::gamut_exchange,
}

// exchange.h: a handle is used by one thread at a time.
unsafe impl Send for Study {}

impl Drop for Study {
    fn drop(&mut self) {
        unsafe { x::gamut_exchange_release(self.s) }
    }
}

impl Deref for Study {
    type Target = StudyView;
    fn deref(&self) -> &StudyView {
        unsafe { StudyView::from_ptr(self.s) }
    }
}

impl Study {
    /// An empty study: no rows, supports, quantities or metadata.
    pub fn new() -> Result<Study> {
        let mut s = ptr::null_mut();
        call(|e| unsafe { x::gamut_exchange_new(&mut s, e) })?;
        Ok(Study { s })
    }

    /// An empty study built straight into the new file at `path`, for one
    /// larger than memory: values supplied in parts go to the disk as they
    /// come, and [`StudyView::create`] with the same path finishes and
    /// publishes it.
    pub fn at(path: &str, options: &Options) -> Result<Study> {
        let (path, given) = (c(path)?, options.given()?);
        let mut s = ptr::null_mut();
        call(|e| unsafe { x::gamut_exchange_new_at(path.as_ptr(), given.0, &mut s, e) })?;
        Ok(Study { s })
    }

    /// Checks every value of the study.
    pub fn validate(&mut self) -> Result<()> {
        call(|e| unsafe { x::gamut_exchange_validate(self.s, e) })
    }

    /// The study, for the builders of exchange.h this module does not cover.
    pub fn handle_mut(&mut self) -> *mut x::gamut_exchange {
        self.s
    }

    // --- building --------------------------------------------------------------
    // Each piece is checked as it is added; a refused piece leaves the study
    // as it was.

    /// file_id, title, license, source, references, note or marking; `None`
    /// removes it.
    pub fn set_text(&mut self, key: &str, value: Option<&str>) -> Result<()> {
        let (key, value) = (c(key)?, value.map(c).transpose()?);
        let value = value.as_ref().map_or(ptr::null(), |v| v.as_ptr());
        call(|e| unsafe { x::gamut_exchange_set_text(self.s, key.as_ptr(), value, e) })
    }

    /// Replaces every keyed note; an empty map clears them. A key never sets
    /// the marking or other [`StudyView::text`].
    pub fn set_notes(&mut self, notes: &BTreeMap<String, Note>) -> Result<()> {
        with_notes(notes, |given, n, e| unsafe {
            x::gamut_exchange_set_notes(self.s, given, n, e)
        })
    }

    pub fn set_revision(&mut self, revision: i64, parent: Option<i64>) -> Result<()> {
        call(|e| unsafe {
            x::gamut_exchange_set_revision(
                self.s,
                revision,
                c_int::from(parent.is_some()),
                parent.unwrap_or(0),
                e,
            )
        })
    }

    /// The row IDs, set before any quantity but a constant.
    pub fn set_rows(&mut self, ids: &[i64]) -> Result<()> {
        call(|e| unsafe { x::gamut_exchange_set_rows(self.s, ids.as_ptr(), count(ids.len()), e) })
    }

    /// A fixed support: site IDs, and points as sites x dimensions in C order
    /// in one unit.
    pub fn add_support(
        &mut self,
        name: &str,
        units: &str,
        dimensions: usize,
        site_ids: &[i64],
        points: &[f64],
    ) -> Result<()> {
        let (name, units, dimensions) = (c(name)?, c(units)?, extent(dimensions)?);
        call(|e| unsafe {
            x::gamut_exchange_add_support_nd(
                self.s,
                name.as_ptr(),
                units.as_ptr(),
                dimensions,
                site_ids.as_ptr(),
                count(site_ids.len()),
                points.as_ptr(),
                count(points.len()),
                e,
            )
        })
    }

    /// Cells, once, on a fixed or moving support: cell k, with the ID
    /// `cell_ids[k]` and the VTK type `types[k]`, joins the site IDs
    /// `node_ids[offsets[k]..offsets[k + 1]]` in order, whatever their
    /// positions in the support.
    pub fn set_cells(
        &mut self,
        support: &str,
        cell_ids: &[i64],
        types: &[u8],
        offsets: &[i64],
        node_ids: &[i64],
    ) -> Result<()> {
        let support = c(support)?;
        call(|e| unsafe {
            x::gamut_exchange_set_cells(
                self.s,
                support.as_ptr(),
                cell_ids.as_ptr(),
                count(cell_ids.len()),
                types.as_ptr(),
                count(types.len()),
                offsets.as_ptr(),
                count(offsets.len()),
                node_ids.as_ptr(),
                count(node_ids.len()),
                e,
            )
        })
    }

    /// A name for people, such as "L/D", for a support, axis, quantity, label
    /// or correspondence; `None` removes it.
    pub fn set_display_name(&mut self, name: &str, display: Option<&str>) -> Result<()> {
        let (name, display) = (c(name)?, display.map(c).transpose()?);
        call(|e| unsafe {
            x::gamut_exchange_set_display_name(self.s, name.as_ptr(), or_null(&display), e)
        })
    }

    /// What a support, axis, quantity, label or correspondence is, in words of
    /// at most 4096 bytes. Say what its name and units leave open: a sign
    /// convention, gauge or absolute pressure, a coordinate frame, what a mean
    /// or a standard deviation was taken over.
    pub fn set_description(&mut self, name: &str, description: Option<&str>) -> Result<()> {
        let (name, description) = (c(name)?, description.map(c).transpose()?);
        call(|e| unsafe {
            x::gamut_exchange_set_description(self.s, name.as_ptr(), or_null(&description), e)
        })
    }

    /// A moving support whose positions are supplied an instance at a time:
    /// `support` as for [`Study::add_moving_support`], its `points` empty, and
    /// `points(k)` the points [sites, dimensions] of its instance k.
    pub fn add_moving_support_in_parts(
        &mut self,
        name: &str,
        support: &MovingSupport,
        mut points: impl FnMut(usize) -> Vec<f64>,
    ) -> Result<()> {
        let m = support;
        if m.shape.len() != 3 || !m.points.is_empty() {
            return Err(Error::new(
                "",
                format!("{name}: a support supplied in parts has a shape of [instances, sites, dimensions] and no points of its own"),
            ));
        }
        let (c_name, units, dimensions) = (c(name)?, c(&m.units)?, extent(m.shape[2])?);
        let group = m.group.as_deref().map(c).transpose()?;
        call(|e| unsafe {
            x::gamut_exchange_begin_moving_support(
                self.s,
                c_name.as_ptr(),
                units.as_ptr(),
                dimensions,
                m.instance_ids.as_ptr(),
                count(m.instance_ids.len()),
                m.site_ids.as_ptr(),
                count(m.site_ids.len()),
                m.selectors.as_ptr(),
                count(m.selectors.len()),
                or_null(&group),
                e,
            )
        })?;
        self.by_instance(&m.instance_ids, |k| Geometry {
            points: points(k),
            ..Geometry::default()
        })
    }

    /// A changing support supplied an instance at a time: `catalog` as for
    /// [`Study::add_changing_support`], its sites and points empty, and
    /// `instance(k)` the sites, points and cells of its instance k, the cell
    /// offsets from 0. `cells` gives the first cell of each instance and one
    /// past the last, as [`ChangingCells`]' instance_offsets, and the node IDs
    /// of all cells together; none for a support without cells.
    pub fn add_changing_support_in_parts(
        &mut self,
        name: &str,
        catalog: &Catalog,
        selectors: &[i64],
        cells: Option<(&[i64], usize)>,
        instance: impl FnMut(usize) -> Geometry,
    ) -> Result<()> {
        let k = catalog;
        let (c_name, units, dimensions) = (c(name)?, c(&k.units)?, extent(k.dimensions)?);
        let group = k.group.as_deref().map(c).transpose()?;
        let (bounds, refs) = cells.unwrap_or((&[], 0));
        call(|e| unsafe {
            x::gamut_exchange_begin_changing_support(
                self.s,
                c_name.as_ptr(),
                units.as_ptr(),
                dimensions,
                k.instance_ids.as_ptr(),
                count(k.instance_ids.len()),
                k.geometry.as_ptr(),
                count(k.geometry.len()),
                if cells.is_some() {
                    bounds.as_ptr()
                } else {
                    ptr::null()
                },
                count(bounds.len()),
                count(refs),
                selectors.as_ptr(),
                count(selectors.len()),
                or_null(&group),
                e,
            )
        })?;
        self.by_instance(&k.instance_ids, instance)
    }

    // Supplies each instance of the support just begun; a failure drops it.
    fn by_instance(&mut self, ids: &[i64], mut part: impl FnMut(usize) -> Geometry) -> Result<()> {
        let s = self.s;
        let mut supply = || {
            for (k, &id) in ids.iter().enumerate() {
                let g = part(k);
                let none = Cells {
                    ids: vec![],
                    types: vec![],
                    offsets: vec![],
                    node_ids: vec![],
                };
                let cells = g.cells.as_ref().unwrap_or(&none);
                if cells.ids.len() != cells.types.len() {
                    return Err(Error::new(
                        "",
                        format!("instance {id} has another number of cell IDs than of types"),
                    ));
                }
                call(|e| unsafe {
                    x::gamut_exchange_write_instance(
                        s,
                        id,
                        g.site_ids.as_ptr(),
                        count(g.site_ids.len()),
                        g.points.as_ptr(),
                        count(g.points.len()),
                        cells.ids.as_ptr(),
                        cells.types.as_ptr(),
                        count(cells.ids.len()),
                        cells.offsets.as_ptr(),
                        count(cells.offsets.len()),
                        cells.node_ids.as_ptr(),
                        count(cells.node_ids.len()),
                        e,
                    )
                })?;
            }
            call(|e| unsafe { x::gamut_exchange_finish_support(s, e) })
        };
        let done = supply();
        if done.is_err() {
            unsafe { x::gamut_exchange_discard_support(s, ptr::null_mut()) };
        }
        done
    }

    /// A support whose positions differ from row to row and are fields: for a
    /// shape that a model computes or takes, or one measured with an
    /// uncertainty. Then add one field per direction in the support's units and
    /// name each with [`Study::set_component`].
    pub fn add_position_field_support(
        &mut self,
        name: &str,
        support: &PositionFieldSupport,
    ) -> Result<()> {
        let p = support;
        let (name, units, vector) = (c(name)?, c(&p.units)?, c(&p.vector)?);
        let dimensions = extent(p.dimensions)?;
        call(|e| unsafe {
            x::gamut_exchange_add_position_field_support(
                self.s,
                name.as_ptr(),
                units.as_ptr(),
                dimensions,
                p.site_ids.as_ptr(),
                count(p.site_ids.len()),
                p.reference.as_ref().map_or(ptr::null(), |r| r.as_ptr()),
                p.reference.as_ref().map_or(0, |r| count(r.len())),
                vector.as_ptr(),
                e,
            )
        })
    }

    /// A moving support, once the rows are set, as [`StudyView::moving_support`]
    /// reads it. `shape` must be [instances, sites, dimensions] for the IDs
    /// given.
    pub fn add_moving_support(&mut self, name: &str, support: &MovingSupport) -> Result<()> {
        let m = support;
        let (shape, instances, sites) = (&m.shape, m.instance_ids.len(), m.site_ids.len());
        // The flat points cannot show whether instances or sites come first.
        if shape.len() != 3 || shape[0] != instances || shape[1] != sites {
            return Err(Error::new(
                "",
                format!("{name}: points of shape {shape:?} given, [{instances}, {sites}, dimensions] required for instances, sites, coordinates; nothing is reshaped"),
            ));
        }
        let (name, units, dimensions) = (c(name)?, c(&m.units)?, extent(m.shape[2])?);
        let group = m.group.as_deref().map(c).transpose()?;
        call(|e| unsafe {
            x::gamut_exchange_add_moving_support(
                self.s,
                name.as_ptr(),
                units.as_ptr(),
                dimensions,
                m.instance_ids.as_ptr(),
                count(m.instance_ids.len()),
                m.site_ids.as_ptr(),
                count(m.site_ids.len()),
                m.points.as_ptr(),
                count(m.points.len()),
                m.selectors.as_ptr(),
                count(m.selectors.len()),
                group.as_ref().map_or(ptr::null(), |g| g.as_ptr()),
                e,
            )
        })
    }

    /// A changing support, once the rows are set: a catalog, as
    /// [`StudyView::catalog`] reads it, and the catalog position each row
    /// selects, in row order.
    pub fn add_changing_support(
        &mut self,
        name: &str,
        catalog: &Catalog,
        selectors: &[i64],
    ) -> Result<()> {
        let k = catalog;
        let (name, units, dimensions) = (c(name)?, c(&k.units)?, extent(k.dimensions)?);
        let group = k.group.as_deref().map(c).transpose()?;
        call(|e| unsafe {
            x::gamut_exchange_add_changing_support_with_group(
                self.s,
                name.as_ptr(),
                units.as_ptr(),
                dimensions,
                k.instance_ids.as_ptr(),
                count(k.instance_ids.len()),
                k.geometry.as_ptr(),
                count(k.geometry.len()),
                k.site_ids.as_ptr(),
                count(k.site_ids.len()),
                k.points.as_ptr(),
                count(k.points.len()),
                selectors.as_ptr(),
                count(selectors.len()),
                group.as_ref().map_or(ptr::null(), |g| g.as_ptr()),
                e,
            )
        })
    }

    /// Cells, once, on a changing support: instance i owns the cells
    /// `instance_offsets[i]..instance_offsets[i + 1]`, and cell k joins the
    /// site IDs `node_ids[offsets[k]..offsets[k + 1]]` of its own instance.
    /// Cell and node IDs are local to their instance.
    pub fn set_changing_cells(
        &mut self,
        support: &str,
        instance_offsets: &[i64],
        cell_ids: &[i64],
        types: &[u8],
        offsets: &[i64],
        node_ids: &[i64],
    ) -> Result<()> {
        let support = c(support)?;
        call(|e| unsafe {
            x::gamut_exchange_set_changing_cells(
                self.s,
                support.as_ptr(),
                instance_offsets.as_ptr(),
                count(instance_offsets.len()),
                cell_ids.as_ptr(),
                count(cell_ids.len()),
                types.as_ptr(),
                count(types.len()),
                offsets.as_ptr(),
                count(offsets.len()),
                node_ids.as_ptr(),
                count(node_ids.len()),
                e,
            )
        })
    }

    pub fn add_coordinate_axis(
        &mut self,
        name: &str,
        units: &str,
        coordinates: &[f64],
    ) -> Result<()> {
        let (name, units) = (c(name)?, c(units)?);
        call(|e| unsafe {
            x::gamut_exchange_add_coordinate_axis(
                self.s,
                name.as_ptr(),
                units.as_ptr(),
                coordinates.as_ptr(),
                count(coordinates.len()),
                e,
            )
        })
    }

    pub fn add_label_axis(&mut self, name: &str, labels: &[&str]) -> Result<()> {
        let (name, labels) = (c(name)?, c_all(labels)?);
        let p = pointers(&labels);
        call(|e| unsafe {
            x::gamut_exchange_add_label_axis(self.s, name.as_ptr(), p.as_ptr(), count(p.len()), e)
        })
    }

    pub fn add_index_axis(&mut self, name: &str, length: usize) -> Result<()> {
        let (name, length) = (c(name)?, extent(length)?);
        call(|e| unsafe { x::gamut_exchange_add_index_axis(self.s, name.as_ptr(), length, e) })
    }

    /// A quantity to plan and add: row values unless `.on(support)` or
    /// `.on_cells(support)`, then the fixed axes given to `.axes(..)`.
    pub fn quantity<'a>(&'a mut self, name: &'a str, units: &'a str) -> NewQuantity<'a> {
        NewQuantity {
            study: self,
            name,
            units,
            support: None,
            cells: false,
            axes: &[],
        }
    }

    /// One value for the whole study, kept bit for bit.
    pub fn add_constant<T: Value>(&mut self, name: &str, units: &str, value: T) -> Result<()> {
        let (name, units) = (c(name)?, c(units)?);
        call(|e| unsafe {
            x::gamut_exchange_add_constant(
                self.s,
                name.as_ptr(),
                units.as_ptr(),
                T::DTYPE,
                (&value as *const T).cast(),
                e,
            )
        })
    }

    /// The input declaration of a quantity: role "design", "condition" or
    /// "time", with optional bounds; `None` clears it.
    pub fn declare_input(
        &mut self,
        name: &str,
        role: Option<&str>,
        bounds: Option<(f64, f64)>,
    ) -> Result<()> {
        let (name, role) = (c(name)?, role.map(c).transpose()?);
        let role = role.as_ref().map_or(ptr::null(), |r| r.as_ptr());
        let (lower, upper) = bounds.unwrap_or_default();
        call(|e| unsafe {
            x::gamut_exchange_declare_input(
                self.s,
                name.as_ptr(),
                role,
                c_int::from(bounds.is_some()),
                lower,
                upper,
                e,
            )
        })
    }

    /// States that a quantity is a result, in place of an input
    /// declaration; `false` states nothing.
    pub fn declare_result(&mut self, name: &str, result: bool) -> Result<()> {
        let name = c(name)?;
        call(|e| unsafe {
            x::gamut_exchange_declare_result(self.s, name.as_ptr(), c_int::from(result), e)
        })
    }

    /// Records a result's BitRound mantissa count; `None` clears it. No value
    /// is rounded.
    pub fn set_round_bits(&mut self, name: &str, bits: Option<i64>) -> Result<()> {
        let name = c(name)?;
        call(|e| unsafe {
            x::gamut_exchange_set_round_bits(
                self.s,
                name.as_ptr(),
                c_int::from(bits.is_some()),
                bits.unwrap_or(0),
                e,
            )
        })
    }

    /// Declares the result a quantity describes, replacing any relation it
    /// had; `None` clears it.
    pub fn set_relation(&mut self, name: &str, relation: Option<&Relation>) -> Result<()> {
        let none = Relation::default();
        let r = relation.unwrap_or(&none);
        let (name, of) = (c(name)?, relation.map(|r| c(&r.of)).transpose()?);
        let statistic = r.statistic.as_deref().map(c).transpose()?;
        let method = r.method.as_deref().map(c).transpose()?;
        let with_respect_to = r.with_respect_to.as_deref().map(c).transpose()?;
        call(|e| unsafe {
            x::gamut_exchange_set_relation(
                self.s,
                name.as_ptr(),
                or_null(&of),
                or_null(&statistic),
                or_null(&method),
                c_int::from(r.q.is_some()),
                r.q.unwrap_or(0.0),
                or_null(&with_respect_to),
                e,
            )
        })
    }

    /// Names a field's vector and component axis; `None` clears both.
    pub fn set_component(&mut self, name: &str, component: Option<&Component>) -> Result<()> {
        let name = c(name)?;
        let (vector, axis) = match component {
            Some(k) => (Some(c(&k.vector)?), Some(c(&k.axis)?)),
            None => (None, None),
        };
        call(|e| unsafe {
            x::gamut_exchange_set_component(
                self.s,
                name.as_ptr(),
                or_null(&vector),
                or_null(&axis),
                e,
            )
        })
    }

    /// Names a group label as a time input's run group; `None` clears it.
    pub fn set_run_group(&mut self, name: &str, label: Option<&str>) -> Result<()> {
        let (name, label) = (c(name)?, label.map(c).transpose()?);
        call(|e| unsafe {
            x::gamut_exchange_set_run_group(self.s, name.as_ptr(), or_null(&label), e)
        })
    }

    /// Pair k claims that site `from_sites[k]` of from_support is site
    /// `to_sites[k]` of to_support.
    pub fn add_correspondence(
        &mut self,
        name: &str,
        from_support: &str,
        to_support: &str,
        from_sites: &[i64],
        to_sites: &[i64],
    ) -> Result<()> {
        // C reads both lists at one count.
        if from_sites.len() != to_sites.len() {
            return Err(Error::new(
                "",
                format!(
                    "{name}: {} from site IDs and {} to site IDs given; each pair holds one of each",
                    from_sites.len(),
                    to_sites.len()
                ),
            ));
        }
        let (name, from, to) = (c(name)?, c(from_support)?, c(to_support)?);
        call(|e| unsafe {
            x::gamut_exchange_add_correspondence(
                self.s,
                name.as_ptr(),
                from.as_ptr(),
                to.as_ptr(),
                from_sites.as_ptr(),
                to_sites.as_ptr(),
                count(from_sites.len()),
                e,
            )
        })
    }

    /// A row label, once the rows are set: role "group", "categorical" (or
    /// "design", "condition" and "result", which say more of a category),
    /// "split" or "status", an ordered dictionary, and for each row the
    /// position of its category, stored in the width C.
    pub fn add_row_label<C: Code>(
        &mut self,
        name: &str,
        role: &str,
        categories: &[&str],
        codes: &[C],
    ) -> Result<()> {
        let (name, role, categories) = (c(name)?, c(role)?, c_all(categories)?);
        let p = pointers(&categories);
        call(|e| unsafe {
            x::gamut_exchange_add_row_label(
                self.s,
                name.as_ptr(),
                role.as_ptr(),
                p.as_ptr(),
                count(p.len()),
                C::DTYPE,
                codes.as_ptr().cast(),
                count(codes.len()),
                e,
            )
        })
    }

    /// A mesh label on the sites ([`Role::Site`]) or the cells
    /// ([`Role::Cell`]) of `support`: a code for each stored site or cell in
    /// the support's order, catalog order on a changing support, stored in
    /// the width C. With categories each code is the position of its
    /// category in the ordered dictionary; with none (`None`), a signed
    /// identifier.
    pub fn add_mesh_label<C: Code>(
        &mut self,
        name: &str,
        support: &str,
        dimension: Role,
        codes: &[C],
        categories: Option<&[&str]>,
    ) -> Result<()> {
        // C reads a dictionary of no categories as no dictionary.
        if categories.is_some_and(<[&str]>::is_empty) {
            return Err(Error::new(
                "",
                format!("{name}: a dictionary of no categories given; give at least one, or None for signed identifiers"),
            ));
        }
        let (name, support) = (c(name)?, c(support)?);
        let categories = c_all(categories.unwrap_or_default())?;
        let p = pointers(&categories);
        call(|e| unsafe {
            x::gamut_exchange_add_mesh_label(
                self.s,
                name.as_ptr(),
                support.as_ptr(),
                dimension.code(),
                p.as_ptr(),
                count(p.len()),
                C::DTYPE,
                codes.as_ptr().cast(),
                count(codes.len()),
                e,
            )
        })
    }

    /// Names a group label as the study's generalisation group; `None`
    /// clears it.
    pub fn set_generalisation_group(&mut self, label: Option<&str>) -> Result<()> {
        let label = label.map(c).transpose()?;
        call(|e| unsafe { x::gamut_exchange_set_generalisation_group(self.s, or_null(&label), e) })
    }
}

/// Opens a study file as a study the builders refuse. The values stay in the
/// file, open until the study is dropped, and each is checked before it is
/// returned; [`Study::validate`] checks the rest.
pub fn open(path: &str) -> Result<Study> {
    open_with(path, &Options::new())
}

/// [`open`] with options, such as [`Options::check_all`] to check the whole
/// file first.
pub fn open_with(path: &str, options: &Options) -> Result<Study> {
    let (path, given) = (c(path)?, options.given()?);
    let mut s = ptr::null_mut();
    call(|e| unsafe { x::gamut_exchange_open_with(path.as_ptr(), given.0, &mut s, e) })?;
    Ok(Study { s })
}

/// A quantity being declared, from [`Study::quantity`].
#[must_use = "a quantity is added by add or add_with_reasons"]
pub struct NewQuantity<'a> {
    study: &'a mut Study,
    name: &'a str,
    units: &'a str,
    support: Option<&'a str>,
    cells: bool,
    axes: &'a [&'a str],
}

// A declaration as C takes it.
struct Declared {
    name: CString,
    units: CString,
    support: Option<CString>,
    axes: Vec<CString>,
}

impl Declared {
    fn support(&self) -> *const c_char {
        self.support.as_ref().map_or(ptr::null(), |s| s.as_ptr())
    }
}

impl<'a> NewQuantity<'a> {
    /// On the sites of `support`, or the samples of a changing one.
    pub fn on(self, support: &'a str) -> NewQuantity<'a> {
        NewQuantity {
            support: Some(support),
            cells: false,
            ..self
        }
    }

    /// On the cells of `support`, in [`StudyView::cells`]' order, or the cell
    /// samples of a changing one.
    pub fn on_cells(self, support: &'a str) -> NewQuantity<'a> {
        NewQuantity {
            support: Some(support),
            cells: true,
            ..self
        }
    }

    /// Fixed axes, after the rows and any sites.
    pub fn axes(self, axes: &'a [&'a str]) -> NewQuantity<'a> {
        NewQuantity { axes, ..self }
    }

    /// The shape the core requires of values of type T, checked as adding the
    /// quantity would check its declaration, without changing the study.
    pub fn plan<T: Value>(&self) -> Result<Plan> {
        self.planned::<T>(&self.declared()?)
    }

    /// Adds the quantity with every value present. shape must be the plan's.
    pub fn add<T: Value>(self, shape: &[usize], values: &[T]) -> Result<()> {
        self.add_with_reasons(shape, values, &[])
    }

    /// Adds the quantity with a reason per value; none when every value is
    /// present. shape must be the plan's.
    pub fn add_with_reasons<T: Value>(
        self,
        shape: &[usize],
        values: &[T],
        reasons: &[Reason],
    ) -> Result<()> {
        let d = self.declared()?;
        // The flat values alone cannot show which value belongs where.
        let plan = self.planned::<T>(&d)?;
        if plan.shape != shape {
            let (name, required) = (self.name, &plan.shape);
            let roles = plan
                .roles
                .iter()
                .map(ToString::to_string)
                .collect::<Vec<_>>()
                .join(", ");
            return Err(Error::new(
                "",
                format!("{name}: shape {shape:?} given, {required:?} required for {roles}; nothing is reshaped"),
            ));
        }
        let axes = pointers(&d.axes);
        let r = if reasons.is_empty() {
            ptr::null()
        } else {
            reasons.as_ptr().cast::<u8>()
        };
        let add = if self.cells {
            x::gamut_exchange_add_cell_quantity
        } else {
            x::gamut_exchange_add_typed_quantity
        };
        call(|e| unsafe {
            add(
                self.study.s,
                d.name.as_ptr(),
                d.units.as_ptr(),
                d.support(),
                axes.as_ptr(),
                count(axes.len()),
                T::DTYPE,
                values.as_ptr().cast(),
                count(values.len()),
                r,
                count(reasons.len()),
                e,
            )
        })
    }

    /// Adds the quantity a part at a time, for one larger than memory: each
    /// part's values follow the last one's in C order, with a reason per value
    /// or none when all are present. A failure drops the whole quantity.
    pub fn add_in_parts<T: Value>(
        self,
        parts: impl IntoIterator<Item = (Vec<T>, Vec<Reason>)>,
    ) -> Result<()> {
        let d = self.declared()?;
        let (s, axes, mut n) = (self.study.s, pointers(&d.axes), 0);
        call(|e| unsafe {
            x::gamut_exchange_begin_typed_quantity(
                s,
                d.name.as_ptr(),
                d.units.as_ptr(),
                d.support(),
                axes.as_ptr(),
                count(axes.len()),
                T::DTYPE,
                self.association(),
                &mut n,
                e,
            )
        })?;
        let supply = || {
            let mut first = 0;
            for (values, reasons) in parts {
                if values.is_empty() {
                    continue;
                }
                let r = if reasons.is_empty() {
                    ptr::null()
                } else {
                    reasons.as_ptr().cast::<u8>()
                };
                call(|e| unsafe {
                    x::gamut_exchange_write_typed_values(
                        s,
                        first,
                        T::DTYPE,
                        values.as_ptr().cast(),
                        count(values.len()),
                        r,
                        count(reasons.len()),
                        e,
                    )
                })?;
                first += count(values.len());
            }
            call(|e| unsafe { x::gamut_exchange_finish_quantity(s, e) })
        };
        let done = supply();
        if done.is_err() {
            unsafe { x::gamut_exchange_discard_quantity(s, ptr::null_mut()) };
        }
        done
    }

    fn association(&self) -> c_int {
        match (self.support, self.cells) {
            (Some(_), true) => x::GAMUT_EXCHANGE_CELL_VALUES,
            (Some(_), false) => x::GAMUT_EXCHANGE_SITE_VALUES,
            (None, _) => x::GAMUT_EXCHANGE_ROW_VALUES,
        }
    }

    fn declared(&self) -> Result<Declared> {
        Ok(Declared {
            name: c(self.name)?,
            units: c(self.units)?,
            support: self.support.map(c).transpose()?,
            axes: c_all(self.axes)?,
        })
    }

    fn planned<T: Value>(&self, d: &Declared) -> Result<Plan> {
        let axes = pointers(&d.axes);
        let capacity = axes.len() + 2;
        let (mut roles, mut shape) = (vec![0; capacity], vec![0; capacity]);
        let (mut rank, mut n) = (0, 0);
        let association = self.association();
        call(|e| unsafe {
            x::gamut_exchange_plan_quantity(
                self.study.s,
                d.name.as_ptr(),
                d.units.as_ptr(),
                d.support(),
                axes.as_ptr(),
                count(axes.len()),
                T::DTYPE,
                association,
                roles.as_mut_ptr(),
                shape.as_mut_ptr(),
                count(capacity),
                &mut rank,
                &mut n,
                e,
            )
        })?;
        let rank = size(rank)?;
        Ok(Plan {
            roles: roles
                .into_iter()
                .take(rank)
                .map(Role::of)
                .collect::<Result<_>>()?,
            shape: shape
                .into_iter()
                .take(rank)
                .map(size)
                .collect::<Result<_>>()?,
            n_values: size(n)?,
        })
    }
}

// --- contracts -------------------------------------------------------------------

/// An open model contract. Opening, inspecting or copying it runs nothing.
pub struct Contract {
    c: *mut x::gamut_exchange_contract,
    spec: *const x::gamut_exchange_contract_spec,
}

unsafe impl Send for Contract {}

impl Drop for Contract {
    fn drop(&mut self) {
        unsafe { x::gamut_exchange_contract_release(self.c) }
    }
}

/// Opens a model contract.
pub fn open_contract(path: &str) -> Result<Contract> {
    open_contract_with(path, &Options::new())
}

/// [`open_contract`] with options.
pub fn open_contract_with(path: &str, options: &Options) -> Result<Contract> {
    let (path, given) = (c(path)?, options.given()?);
    let mut handle = ptr::null_mut();
    call(|e| unsafe {
        x::gamut_exchange_open_contract_with(path.as_ptr(), given.0, &mut handle, e)
    })?;
    let mut contract = Contract {
        c: handle,
        spec: ptr::null(),
    }; // released on a refusal below
    call(|e| unsafe { x::gamut_exchange_contract_view(contract.c, &mut contract.spec, e) })?;
    Ok(contract)
}

impl Contract {
    /// The contract, for the calls of exchange.h this module does not cover.
    pub fn handle(&self) -> *const x::gamut_exchange_contract {
        self.c
    }

    /// gamut_exchange_contract_view's view.
    pub fn view(&self) -> &x::gamut_exchange_contract_spec {
        unsafe { &*self.spec }
    }

    pub fn identity(&self) -> Identity {
        let spec = self.view();
        Identity {
            file_id: unsafe { owned(spec.file_id) },
            revision: spec.revision,
        }
    }

    pub fn parent_revision(&self) -> Option<i64> {
        let spec = self.view();
        (spec.has_parent != 0).then_some(spec.parent_revision)
    }

    /// The declarations, of no rows: quantities, supports, axes, labels and
    /// constants, with the model's marking and notes.
    ///
    /// The layout borrows from the contract. Keep the contract open while
    /// using it.
    ///
    /// ```compile_fail,E0515
    /// use gamut::exchange::{open_contract, StudyView};
    /// fn detached_layout() -> &'static StudyView {
    ///     let model = open_contract("model.nc").unwrap();
    ///     model.layout()
    /// }
    /// ```
    pub fn layout(&self) -> &StudyView {
        unsafe { StudyView::from_ptr(self.view().layout) }
    }

    /// Each operation in name order, with its numbers.
    pub fn operations(&self) -> Vec<Operation<'_>> {
        let spec = self.view();
        unsafe { slice(spec.operations, spec.n_operations) }
            .iter()
            .map(|op| {
                let mut operation = unsafe { binding(op) };
                if !op.numbers.is_null() {
                    operation.numbers = Some(unsafe { NumbersView::from_ptr(op.numbers) });
                }
                operation
            })
            .collect()
    }

    /// The whole contract at a new path; returns the notice, as
    /// [`StudyView::create`].
    pub fn copy(&self, path: &str) -> Result<String> {
        self.copy_with(path, &Options::new())
    }

    /// [`Contract::copy`] with options.
    pub fn copy_with(&self, path: &str, options: &Options) -> Result<String> {
        let (path, given) = (c(path)?, options.given()?);
        published(|e| unsafe {
            x::gamut_exchange_create_contract_with(self.spec, path.as_ptr(), given.0, e)
        })
    }

    /// Checks a request to apply every operation to the rows of query whose
    /// IDs `rows` holds, in that order, for a result identified as result_id
    /// and result_revision. Nothing is computed.
    pub fn prepare_request(
        &self,
        query: &StudyView,
        rows: &[i64],
        result_id: &str,
        result_revision: i64,
    ) -> Result<Request> {
        self.prepare_request_with(query, rows, result_id, result_revision, &Options::new())
    }

    /// [`Contract::prepare_request`] with options, such as
    /// [`Options::strict`].
    pub fn prepare_request_with(
        &self,
        query: &StudyView,
        rows: &[i64],
        result_id: &str,
        result_revision: i64,
        options: &Options,
    ) -> Result<Request> {
        let (result_id, given) = (c(result_id)?, options.given()?);
        let mut handle = ptr::null_mut();
        call(|e| unsafe {
            x::gamut_exchange_prepare_request_with(
                self.c,
                query.handle(),
                rows.as_ptr(),
                count(rows.len()),
                result_id.as_ptr(),
                result_revision,
                given.0,
                &mut handle,
                e,
            )
        })?;
        let mut request = Request {
            r: handle,
            info: ptr::null(),
        }; // released on a refusal below
        call(|e| unsafe { x::gamut_exchange_request_view(request.r, &mut request.info, e) })?;
        Ok(request)
    }
}

// --- predictions -----------------------------------------------------------------

/// One result a request expects: its units, element type and dimensions,
/// rows first, and its site or cell IDs in the support's order (none for a
/// row result).
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Expected {
    pub result: String,
    pub units: String,
    pub dtype: Dtype,
    pub dimensions: Vec<Dimension>,
    pub entities: Vec<i64>,
    pub n_values: usize,
}

impl Expected {
    pub fn shape(&self) -> Vec<usize> {
        shape_of(&self.dimensions)
    }
}

/// The application's answer for one result: what it computed, in C order,
/// and the declaration it claims for it. The core compares every part with
/// the request before it reads a value.
#[derive(Debug, Clone, Copy)]
pub struct Answer<'a> {
    /// A result the contract declares, never an output key.
    pub result: &'a str,
    pub units: &'a str,
    /// Rows first.
    pub dimensions: &'a [Dimension],
    /// Site or cell IDs in the support's order; none for a row result.
    pub entities: &'a [i64],
    pub values: Values<'a>,
}

/// A checked request to apply a contract to chosen rows of a query: a
/// snapshot that owns everything it holds, valid after the contract and the
/// query are dropped.
pub struct Request {
    r: *mut x::gamut_exchange_request,
    info: *const x::gamut_exchange_request_info,
}

unsafe impl Send for Request {}

impl Drop for Request {
    fn drop(&mut self) {
        unsafe { x::gamut_exchange_request_release(self.r) }
    }
}

// Gives `use_notes` the notes as C takes them, valid during that call.
fn with_notes(
    notes: &BTreeMap<String, Note>,
    use_notes: impl FnOnce(*const x::gamut_exchange_note, i64, *mut sys::gamut_error) -> c_int,
) -> Result<()> {
    let strings = notes
        .iter()
        .map(|(key, value)| {
            let text = match value {
                Note::Text(t) => Some(c(t)?),
                _ => None,
            };
            Ok((c(key)?, text))
        })
        .collect::<Result<Vec<_>>>()?;
    let given: Vec<_> = notes
        .values()
        .zip(&strings)
        .map(|(value, (key, text))| {
            let (kind, integer, real) = match *value {
                Note::Text(_) => (x::GAMUT_EXCHANGE_NOTE_TEXT, 0, 0.0),
                Note::Int64(i) => (x::GAMUT_EXCHANGE_NOTE_INT64, i, 0.0),
                Note::Float64(r) => (x::GAMUT_EXCHANGE_NOTE_FLOAT64, 0, r),
            };
            x::gamut_exchange_note {
                key: key.as_ptr(),
                kind,
                text: or_null(text),
                integer,
                real,
            }
        })
        .collect();
    let n = count(given.len());
    call(|e| use_notes(given.as_ptr(), n, e))
}

impl Request {
    /// The request, for the calls of exchange.h this module does not cover.
    pub fn handle(&self) -> *const x::gamut_exchange_request {
        self.r
    }

    /// What you say of the prediction in words: key "source" for the program
    /// that computed it, "title", "license", "references" or "note"; `None`
    /// removes it. The predictions published from here on have it.
    pub fn set_text(&mut self, key: &str, value: Option<&str>) -> Result<()> {
        let (key, value) = (c(key)?, value.map(c).transpose()?);
        let value = value.as_ref().map_or(ptr::null(), |v| v.as_ptr());
        call(|e| unsafe { x::gamut_exchange_request_set_text(self.r, key.as_ptr(), value, e) })
    }

    /// Replaces every keyed note of the prediction, as [`Study::set_notes`]
    /// does.
    pub fn set_notes(&mut self, notes: &BTreeMap<String, Note>) -> Result<()> {
        with_notes(notes, |given, n, e| unsafe {
            x::gamut_exchange_request_set_notes(self.r, given, n, e)
        })
    }

    /// gamut_exchange_request_view's view.
    pub fn view(&self) -> &x::gamut_exchange_request_info {
        unsafe { &*self.info }
    }

    /// The selected study: the requested rows in order, each input with the
    /// contract's declaration and the query's values, each row label input
    /// with the contract's dictionary and the query's codes, and the
    /// contract's constants. It has no identity.
    pub fn inputs(&self) -> &StudyView {
        unsafe { StudyView::from_ptr(self.view().inputs) }
    }

    /// What to look at, a sentence each: what [`Options::model_values`]
    /// accepted, then inputs outside the contract's bounds and descriptions
    /// and reference shapes that differ. These are also shown on standard error
    /// as the request is made. Last, how many of the requested rows have each
    /// status.
    pub fn remarks(&self) -> Vec<String> {
        (0..)
            .map(|k| unsafe { x::gamut_exchange_request_remark(self.r, k) })
            .take_while(|text| !text.is_null())
            .map(|text| unsafe { owned(text) })
            .collect()
    }

    /// The requested row IDs in the request's order.
    pub fn rows(&self) -> &[i64] {
        let info = self.view();
        unsafe { slice(info.rows, info.n_rows) }
    }

    /// Each result, in the contract layout's order, as an answer describes it.
    pub fn expected(&self) -> Result<Vec<Expected>> {
        let info = self.view();
        unsafe { slice(info.answers, info.n_answers) }
            .iter()
            .map(|a| {
                let dimensions = unsafe { slice(a.dimensions, a.rank) }
                    .iter()
                    .map(|d| {
                        Ok(Dimension {
                            role: Role::of(d.role)?,
                            name: unsafe { owned(d.name) },
                            extent: size(d.extent)?,
                        })
                    })
                    .collect::<Result<_>>()?;
                Ok(Expected {
                    result: unsafe { owned(a.result) },
                    units: unsafe { owned(a.units) },
                    dtype: Dtype::of(a.dtype)?,
                    dimensions,
                    entities: unsafe { slice(a.entities, a.n_entities) }.to_vec(),
                    n_values: size(a.n_values)?,
                })
            })
            .collect()
    }

    pub fn model(&self) -> Identity {
        let info = self.view();
        Identity {
            file_id: unsafe { owned(info.model_id) },
            revision: info.model_revision,
        }
    }

    pub fn query(&self) -> Identity {
        let info = self.view();
        Identity {
            file_id: unsafe { owned(info.query_id) },
            revision: info.query_revision,
        }
    }

    pub fn result(&self) -> Identity {
        let info = self.view();
        Identity {
            file_id: unsafe { owned(info.result_id) },
            revision: info.result_revision,
        }
    }

    /// Publishes the answers, one per result in any order, for the request's
    /// rows in its order, with an attribution naming both sources and every
    /// binding. Returns the notice, as [`StudyView::create`]. A refusal
    /// leaves the request as it was, to answer again.
    pub fn publish(&self, rows: &[i64], answers: &[Answer<'_>], path: &str) -> Result<String> {
        self.publish_with(rows, answers, path, &Options::new())
    }

    /// [`Request::publish`] with options.
    pub fn publish_with(
        &self,
        rows: &[i64],
        answers: &[Answer<'_>],
        path: &str,
        options: &Options,
    ) -> Result<String> {
        let (path, how) = (c(path)?, options.given()?);
        let strings = answers
            .iter()
            .map(|a| {
                let names = a
                    .dimensions
                    .iter()
                    .map(|d| c(&d.name))
                    .collect::<Result<Vec<_>>>()?;
                Ok((c(a.result)?, c(a.units)?, names))
            })
            .collect::<Result<Vec<_>>>()?;
        let dimensions = answers
            .iter()
            .zip(&strings)
            .map(|(a, (.., names))| {
                a.dimensions
                    .iter()
                    .zip(names)
                    .map(|(d, name)| {
                        Ok(x::gamut_exchange_dimension {
                            role: d.role.code(),
                            name: name.as_ptr(),
                            extent: extent(d.extent)?,
                        })
                    })
                    .collect::<Result<Vec<_>>>()
            })
            .collect::<Result<Vec<_>>>()?;
        let given: Vec<_> = answers
            .iter()
            .zip(strings.iter().zip(&dimensions))
            .map(|(a, ((result, units, _), dims))| {
                let (dtype, n_values, values) = a.values.raw();
                x::gamut_exchange_answer {
                    result: result.as_ptr(),
                    units: units.as_ptr(),
                    dimensions: dims.as_ptr(),
                    rank: count(dims.len()),
                    entities: if a.entities.is_empty() {
                        ptr::null()
                    } else {
                        a.entities.as_ptr()
                    },
                    n_entities: count(a.entities.len()),
                    dtype,
                    n_values,
                    values,
                }
            })
            .collect();
        published(|e| unsafe {
            x::gamut_exchange_publish_prediction_with(
                self.r,
                rows.as_ptr(),
                count(rows.len()),
                given.as_ptr(),
                count(given.len()),
                path.as_ptr(),
                how.0,
                e,
            )
        })
    }
}

// --- numbers ---------------------------------------------------------------------

/// An operation's data dictionary read through a borrow, by key paths ("a/b"
/// for nested dictionaries). Only the application gives it a meaning.
#[derive(Debug)]
pub struct NumbersView {
    _opaque: PhantomData<UnsafeCell<*mut ()>>,
}

impl NumbersView {
    // The view of a dictionary the core keeps valid for 'a.
    unsafe fn from_ptr<'a>(t: *const sys::gamut_tree) -> &'a NumbersView {
        &*t.cast::<NumbersView>()
    }

    /// The dictionary, for the calls of gamut.h this module does not cover.
    pub fn handle(&self) -> *const sys::gamut_tree {
        (self as *const NumbersView).cast()
    }

    /// The keys of the dictionary at `key`, "" for the top level.
    pub fn keys(&self, key: &str) -> Result<Vec<String>> {
        let key = c(key)?;
        let mut s = Strings::new();
        call(|e| unsafe { sys::gamut_tree_keys(self.handle(), key.as_ptr(), &mut s.0, e) })?;
        Ok(s.take())
    }

    pub fn get_int(&self, key: &str) -> Result<i64> {
        Ok(self.scalar(key, sys::GAMUT_TREE_INT)?.0)
    }

    pub fn get_bool(&self, key: &str) -> Result<bool> {
        Ok(self.scalar(key, sys::GAMUT_TREE_BOOL)?.0 != 0)
    }

    pub fn get_float(&self, key: &str) -> Result<f64> {
        Ok(self.scalar(key, sys::GAMUT_TREE_FLOAT)?.1)
    }

    pub fn get_string(&self, key: &str) -> Result<String> {
        let key = self.entry(key, sys::GAMUT_TREE_STRING)?;
        let mut s = Strings::new();
        call(|e| unsafe { sys::gamut_tree_strings(self.handle(), key.as_ptr(), &mut s.0, e) })?;
        Ok(s.take().into_iter().next().unwrap_or_default())
    }

    pub fn get_strings(&self, key: &str) -> Result<Vec<String>> {
        let key = self.entry(key, sys::GAMUT_TREE_STRINGS)?;
        let mut s = Strings::new();
        call(|e| unsafe { sys::gamut_tree_strings(self.handle(), key.as_ptr(), &mut s.0, e) })?;
        Ok(s.take())
    }

    /// Whether the entry is null, as `None` in Python is.
    pub fn is_null(&self, key: &str) -> bool {
        self.entry(key, sys::GAMUT_TREE_NULL).is_ok()
    }

    /// An array as stored: T is its element type exactly (f64, i64, i32, i8
    /// for booleans, u8 for raw bytes).
    pub fn get_array<T: Element>(&self, key: &str) -> Result<Array<T>> {
        let (t, key) = (self.handle(), self.entry(key, sys::GAMUT_TREE_NUMBERS)?);
        let (mut dtype, mut rank, mut shape) = (0, 0, [0; 32]);
        call(|e| unsafe {
            sys::gamut_tree_array_info(
                t,
                key.as_ptr(),
                &mut dtype,
                &mut rank,
                shape.as_mut_ptr(),
                32,
                e,
            )
        })?;
        read_exact(dtype, &shape[..rank as usize], |buffer, bytes, e| unsafe {
            sys::gamut_tree_array(t, key.as_ptr(), buffer, bytes, e)
        })
    }

    // The key as C takes it, once the entry holds that kind of value.
    fn entry(&self, key: &str, kind: c_int) -> Result<CString> {
        let k = c(key)?;
        let mut held = sys::GAMUT_TREE_ABSENT;
        call(|e| unsafe { sys::gamut_tree_kind(self.handle(), k.as_ptr(), &mut held, e) })?;
        if held == sys::GAMUT_TREE_ABSENT {
            return Err(Error::new("", format!("there is no \"{key}\" here")));
        }
        if held != kind {
            return Err(Error::new("", format!("{key} holds another kind of value")));
        }
        Ok(k)
    }

    fn scalar(&self, key: &str, kind: c_int) -> Result<(i64, f64)> {
        let key = self.entry(key, kind)?;
        let (mut integer, mut real) = (0, 0.0);
        call(|e| unsafe {
            sys::gamut_tree_scalar(self.handle(), key.as_ptr(), &mut integer, &mut real, e)
        })?;
        Ok((integer, real))
    }
}

/// A new, empty data dictionary to give an operation. It derefs to its
/// [`NumbersView`].
pub struct Numbers {
    t: *mut sys::gamut_tree,
}

unsafe impl Send for Numbers {}

impl Drop for Numbers {
    fn drop(&mut self) {
        unsafe { sys::gamut_tree_free(self.t) }
    }
}

impl Deref for Numbers {
    type Target = NumbersView;
    fn deref(&self) -> &NumbersView {
        unsafe { NumbersView::from_ptr(self.t) }
    }
}

impl Numbers {
    pub fn new() -> Result<Numbers> {
        let mut t = ptr::null_mut();
        call(|e| unsafe { sys::gamut_tree_new(&mut t, e) })?;
        Ok(Numbers { t })
    }

    /// The dictionary, for the calls of gamut.h this module does not cover.
    pub fn handle_mut(&mut self) -> *mut sys::gamut_tree {
        self.t
    }

    pub fn set_int(&mut self, key: &str, value: i64) -> Result<()> {
        let key = c(key)?;
        call(|e| unsafe { sys::gamut_tree_set_int(self.t, key.as_ptr(), value, e) })
    }

    pub fn set_bool(&mut self, key: &str, value: bool) -> Result<()> {
        let key = c(key)?;
        call(|e| unsafe { sys::gamut_tree_set_bool(self.t, key.as_ptr(), c_int::from(value), e) })
    }

    pub fn set_float(&mut self, key: &str, value: f64) -> Result<()> {
        let key = c(key)?;
        call(|e| unsafe { sys::gamut_tree_set_float(self.t, key.as_ptr(), value, e) })
    }

    pub fn set_string(&mut self, key: &str, value: &str) -> Result<()> {
        let (key, value) = (c(key)?, c(value)?);
        call(|e| unsafe { sys::gamut_tree_set_string(self.t, key.as_ptr(), value.as_ptr(), e) })
    }

    pub fn set_strings(&mut self, key: &str, values: &[&str]) -> Result<()> {
        let (key, values) = (c(key)?, c_all(values)?);
        let items = pointers(&values);
        let n = count(items.len());
        call(|e| unsafe {
            sys::gamut_tree_set_strings(self.t, key.as_ptr(), items.as_ptr(), n, e)
        })
    }

    pub fn set_null(&mut self, key: &str) -> Result<()> {
        let key = c(key)?;
        call(|e| unsafe { sys::gamut_tree_set_null(self.t, key.as_ptr(), e) })
    }

    /// An empty dictionary at `key`, for nested keys ("key/inner").
    pub fn set_dict(&mut self, key: &str) -> Result<()> {
        let key = c(key)?;
        call(|e| unsafe { sys::gamut_tree_set_dict(self.t, key.as_ptr(), e) })
    }

    /// values in C order with their shape; T as for
    /// [`NumbersView::get_array`].
    pub fn set_array<T: Element>(
        &mut self,
        key: &str,
        shape: &[usize],
        values: &[T],
    ) -> Result<()> {
        let key = c(key)?;
        let shape = shape
            .iter()
            .copied()
            .map(extent)
            .collect::<Result<Vec<_>>>()?;
        let rank = int(shape.len(), "an array's rank")?;
        call(|e| unsafe {
            sys::gamut_tree_set_array(
                self.t,
                key.as_ptr(),
                T::DTYPE,
                values.as_ptr().cast(),
                count(values.len()),
                rank,
                shape.as_ptr(),
                e,
            )
        })
    }
}

// --- files -----------------------------------------------------------------------

/// The reader a file's root declares, for [`identify`].
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub enum Reader {
    /// A gamut/1 data file: `gamut::open`.
    V1Data,
    /// A gamut/1 model file: `gamut::open`.
    V1Model,
    /// A gamut/2 study or prediction: [`open`].
    Study,
    /// A gamut/2 model contract: [`open_contract`].
    Contract,
}

/// The reader a file declares, from its root alone; open it to check its
/// contents.
pub fn identify(path: &str) -> Result<Reader> {
    let path = c(path)?;
    let mut reader = 0;
    call(|e| unsafe { x::gamut_exchange_identify(path.as_ptr(), &mut reader, e) })?;
    match reader {
        x::GAMUT_EXCHANGE_V1_DATA => Ok(Reader::V1Data),
        x::GAMUT_EXCHANGE_V1_MODEL => Ok(Reader::V1Model),
        x::GAMUT_EXCHANGE_STUDY => Ok(Reader::Study),
        x::GAMUT_EXCHANGE_CONTRACT => Ok(Reader::Contract),
        _ => Err(unknown("reader", reader)),
    }
}

/// Writes the study or model at `from` again to a new file at `to` as Gamut
/// stores it, every value checked: a file that netCDF, xarray, h5py or h5repack
/// saved, one of version 3.0 to compress, or one for a reader that has Gamut
/// 3.0 ([`Options::for_reader`]). `complete` names arrays you know to be wholly
/// written where the file does not show it; a refusal lists them. Returns the
/// notice, as [`StudyView::create`].
pub fn repack(from: &str, to: &str, complete: &[&str], options: &Options) -> Result<String> {
    let (from, to, given, names) = (c(from)?, c(to)?, options.given()?, c_all(complete)?);
    let names = pointers(&names);
    published(|e| unsafe {
        x::gamut_exchange_repack(
            from.as_ptr(),
            to.as_ptr(),
            names.as_ptr(),
            count(names.len()),
            given.0,
            e,
        )
    })
}

/// The format the exchange writes, "gamut/2".
pub fn format() -> String {
    unsafe { CStr::from_ptr(x::gamut_exchange_format()) }
        .to_string_lossy()
        .into_owned()
}

// --- conversions -----------------------------------------------------------------

// call, returning what the core says after publication: "" or a notice that
// begins "published; ".
fn published(f: impl FnOnce(*mut sys::gamut_error) -> c_int) -> Result<String> {
    let mut e = blank();
    if f(&mut e) == 0 {
        Ok(text(&e.message))
    } else {
        Err(Error::from_c(&e))
    }
}

fn unknown(what: &str, code: c_int) -> Error {
    Error::new("", format!("the core gave the unknown {what} {code}"))
}

// A count or extent from the core.
fn size(n: i64) -> Result<usize> {
    usize::try_from(n).map_err(|_| Error::new("", format!("the core gave the count {n}")))
}

// Zeros of an array of these extents. The counts come from a file, so memory
// that is not there is an error and never ends the program.
fn buffer<T: Clone + Default>(extents: &[usize]) -> Result<Vec<T>> {
    let n = extents.iter().try_fold(1usize, |n, &e| n.checked_mul(e));
    let mut v = Vec::new();
    match n {
        Some(n) if v.try_reserve_exact(n).is_ok() => {
            v.resize(n, T::default());
            Ok(v)
        }
        _ => Err(Error::new("", format!("an array of extents {extents:?} does not fit in memory"))),
    }
}

// A count or extent as C takes it.
fn extent(n: usize) -> Result<i64> {
    i64::try_from(n).map_err(|_| Error::new("", format!("{n} is more than an int64 holds")))
}

// An output buffer, or NULL to skip the output: C fills any other pointer,
// and an empty Vec's pointer is not NULL.
fn out<T>(v: &mut [T]) -> *mut T {
    if v.is_empty() {
        ptr::null_mut()
    } else {
        v.as_mut_ptr()
    }
}

// An optional string as C takes it: NULL when absent.
fn or_null(s: &Option<CString>) -> *const c_char {
    s.as_ref().map_or(ptr::null(), |s| s.as_ptr())
}

// A string the core wrote into a buffer, up to its NUL.
fn string(buffer: &[u8]) -> String {
    let end = buffer.iter().position(|&b| b == 0).unwrap_or(buffer.len());
    String::from_utf8_lossy(&buffer[..end]).into_owned()
}

// A label's n dictionary entries in order, as `read` copies entry k into a
// buffer of CATEGORY_SIZE bytes.
fn categories(
    n: i64,
    read: impl Fn(i64, *mut c_char, *mut sys::gamut_error) -> c_int,
) -> Result<Vec<String>> {
    (0..n)
        .map(|k| {
            let mut category = [0u8; CATEGORY_SIZE];
            call(|e| read(k, category.as_mut_ptr().cast(), e))?;
            Ok(string(&category))
        })
        .collect()
}

// A label's code reader: given the width asked for, a buffer of that width
// and its capacity in elements, it copies the codes and sets their count.
type CodeReader<'a> =
    dyn Fn(c_int, *mut c_void, i64, *mut i64, *mut sys::gamut_error) -> c_int + 'a;

// A label's n codes in the width dtype names, as `read` copies them.
fn label_codes(dtype: c_int, n: i64, read: &CodeReader<'_>) -> Result<Codes> {
    fn fill<C: Code>(n: i64, read: &CodeReader<'_>) -> Result<Vec<C>> {
        let mut codes = buffer::<C>(&[size(n)?])?;
        let capacity = count(codes.len());
        let buffer = out(&mut codes).cast::<c_void>();
        let mut written = 0i64;
        call(|e| read(C::DTYPE, buffer, capacity, &mut written, e))?;
        Ok(codes)
    }
    match dtype {
        sys::GAMUT_INT32 => fill(n, read).map(Codes::Int32),
        sys::GAMUT_INT64 => fill(n, read).map(Codes::Int64),
        _ => Err(unknown("code width", dtype)),
    }
}

// A string the core owns, or "" for NULL.
unsafe fn owned(p: *const c_char) -> String {
    if p.is_null() {
        String::new()
    } else {
        CStr::from_ptr(p).to_string_lossy().into_owned()
    }
}

// n elements the core owns at p, valid for 'a; p may be NULL when n is 0.
unsafe fn slice<'a, T>(p: *const T, n: i64) -> &'a [T] {
    match usize::try_from(n) {
        Ok(n) if n > 0 && !p.is_null() => std::slice::from_raw_parts(p, n),
        _ => &[],
    }
}

// An operation the core describes, without its numbers.
unsafe fn binding<'a>(op: &x::gamut_exchange_operation) -> Operation<'a> {
    let mut inputs = Vec::new();
    for &input in slice(op.inputs, op.n_inputs) {
        inputs.push(owned(input));
    }
    let mut results = Vec::new();
    for (&result, &key) in slice(op.results, op.n_outputs)
        .iter()
        .zip(slice(op.outputs, op.n_outputs))
    {
        results.push((owned(result), owned(key)));
    }
    Operation {
        name: owned(op.name),
        type_: owned(op.type_),
        inputs,
        results,
        repr: if op.repr.is_null() {
            None
        } else {
            Some(owned(op.repr))
        },
        numbers: None,
    }
}
