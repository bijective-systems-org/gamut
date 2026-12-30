//! One set of calls for a study of either format, gamut/1 or gamut/2: what it
//! holds, the values of a quantity, the mesh of a row, and writing one run by
//! run or a column at a time.
//!
//! ```no_run
//! use gamut::study::{self, row};
//!
//! let study = study::open("sweep.gamut")?;
//! println!("{study}");                                       // what it holds
//! let pressure = study.values::<f64>("pressure", ..)?;       // every row
//! let wing = study.mesh("wing", row(1))?;                    // of the second row
//!
//! let mut sweep = study::create("again.gamut")?;
//! sweep.input("angle", &[("units", "degree".into()), ("role", "condition".into())])?;
//! sweep.result("pressure", &[("units", "Pa".into()), ("at", "cell".into())])?;
//! sweep.result("lift", "N")?;                                // its units alone
//! sweep.mesh("wing", &[("units", "m".into()), ("varies", "points".into())])?;
//! sweep.add_run(&[("angle", 2.0.into()), ("lift", 31.0.into())], &[("", &wing)])?;
//! sweep.close()?;
//! # Ok::<(), gamut::Error>(())
//! ```
//!
//! The calls and the words of a declaration are those of the Python package.
//! Rows, points and cells are positions from 0; what is called an id is the
//! producer's own number. The crate's root and [`crate::exchange`] have what is
//! particular to each format.

use std::borrow::Cow;
use std::collections::BTreeMap;
use std::ffi::{CStr, CString};
use std::fmt;
use std::io::Write;
use std::marker::PhantomData;
use std::mem;
use std::ops::RangeFull;
use std::os::raw::c_int;
use std::ptr;

use gamut_sys as sys;
use sys::exchange as x;
use sys::study as y;

use crate::exchange::{buffer, published, size, NumbersView, StudyView, Value};

pub use crate::exchange::{Options, Reason};
use crate::{c, c_all, call, count, int, pointers, Array, Error, Result, Strings};

fn refuse<T>(message: impl Into<String>) -> Result<T> {
    Err(Error::new("", message))
}

// --- which part ------------------------------------------------------------------

/// Which part of a study a call is about: rows, and nodes or cells of a field;
/// or which mesh. Made by the functions of this module and put together, as
/// `row(1).cells(&[0, 4, 9])`, or `..` for everything.
///
/// Several rows, nodes or cells keep their dimension in what is returned, and a
/// single one has none.
#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub struct At {
    rows: Option<Chosen>,
    row_ids: Option<Chosen>,
    sites: Option<(&'static CStr, Chosen)>,
    shape_id: Option<i64>,
    reference: bool,
    without_data: bool,
    twice: Option<&'static str>,
}

#[derive(Debug, Clone, Default, PartialEq, Eq)]
struct Chosen {
    at: Vec<i64>,
    single: bool,
}

const NODE: &CStr = unsafe { CStr::from_bytes_with_nul_unchecked(b"node\0") };
const CELL: &CStr = unsafe { CStr::from_bytes_with_nul_unchecked(b"cell\0") };

fn positions(p: &[usize]) -> Vec<i64> {
    // One above i64 names no row, and is refused as such.
    p.iter().map(|&k| i64::try_from(k).unwrap_or(i64::MAX)).collect()
}

impl At {
    pub fn rows(self, positions_: &[usize]) -> At {
        self.with_rows(positions(positions_), false)
    }
    pub fn row(self, position: usize) -> At {
        self.with_rows(positions(&[position]), true)
    }
    pub fn row_ids(self, ids: &[i64]) -> At {
        self.with_ids(ids.to_vec(), false)
    }
    pub fn row_id(self, id: i64) -> At {
        self.with_ids(vec![id], true)
    }
    pub fn nodes(self, positions_: &[usize]) -> At {
        self.with_sites(NODE, positions(positions_), false)
    }
    pub fn node(self, position: usize) -> At {
        self.with_sites(NODE, positions(&[position]), true)
    }
    pub fn cells(self, positions_: &[usize]) -> At {
        self.with_sites(CELL, positions(positions_), false)
    }
    pub fn cell(self, position: usize) -> At {
        self.with_sites(CELL, positions(&[position]), true)
    }
    /// Of a mesh: its points and cells alone, without the values on it.
    pub fn without_data(mut self) -> At {
        self.without_data = true;
        self
    }

    fn with_rows(mut self, at: Vec<i64>, single: bool) -> At {
        self.twice = self.twice.or(self.rows.is_some().then_some("rows"));
        self.rows = Some(Chosen { at, single });
        self
    }
    fn with_ids(mut self, at: Vec<i64>, single: bool) -> At {
        self.twice = self.twice.or(self.row_ids.is_some().then_some("row IDs"));
        self.row_ids = Some(Chosen { at, single });
        self
    }
    fn with_sites(mut self, place: &'static CStr, at: Vec<i64>, single: bool) -> At {
        self.twice = self.twice.or(self.sites.is_some().then_some("nodes or cells"));
        self.sites = Some((place, Chosen { at, single }));
        self
    }
    // What the builders could not refuse.
    fn checked(&self) -> Result<()> {
        if let Some(what) = self.twice {
            return refuse(format!("{what} are given twice"));
        }
        if self.rows.is_some() && self.row_ids.is_some() {
            return refuse("give rows, which are positions, or row_ids, not both");
        }
        Ok(())
    }
}

impl From<RangeFull> for At {
    fn from(_: RangeFull) -> At {
        At::default()
    }
}

/// Rows by position.
pub fn rows(positions: &[usize]) -> At {
    At::default().rows(positions)
}
/// One row by position.
pub fn row(position: usize) -> At {
    At::default().row(position)
}
/// Rows by the numbers their producer gave them.
pub fn row_ids(ids: &[i64]) -> At {
    At::default().row_ids(ids)
}
/// One row by its producer's number.
pub fn row_id(id: i64) -> At {
    At::default().row_id(id)
}
/// Some nodes of a field.
pub fn nodes(positions: &[usize]) -> At {
    At::default().nodes(positions)
}
/// One node of a field.
pub fn node(position: usize) -> At {
    At::default().node(position)
}
/// Some cells of a field.
pub fn cells(positions: &[usize]) -> At {
    At::default().cells(positions)
}
/// One cell of a field.
pub fn cell(position: usize) -> At {
    At::default().cell(position)
}
/// Of a mesh: the stored shape with this ID (gamut/2).
pub fn shape_id(id: i64) -> At {
    At { shape_id: Some(id), ..At::default() }
}
/// Of a mesh whose points are a result: the shape it is compared with.
pub fn reference() -> At {
    At { reference: true, ..At::default() }
}

// --- values ------------------------------------------------------------------------

/// Values in the type they are stored in.
#[derive(Debug, Clone, PartialEq)]
pub enum Values {
    Float64(Vec<f64>),
    Float32(Vec<f32>),
    Int64(Vec<i64>),
    Text(Vec<String>),
}

impl Values {
    pub fn len(&self) -> usize {
        match self {
            Values::Float64(v) => v.len(),
            Values::Float32(v) => v.len(),
            Values::Int64(v) => v.len(),
            Values::Text(v) => v.len(),
        }
    }
    pub fn is_empty(&self) -> bool {
        self.len() == 0
    }
    // Numbers as C takes them; None for text.
    fn numbers(&self) -> Option<(c_int, *const std::os::raw::c_void)> {
        match self {
            Values::Float64(v) => Some((sys::GAMUT_FLOAT64, v.as_ptr().cast())),
            Values::Float32(v) => Some((sys::GAMUT_FLOAT32, v.as_ptr().cast())),
            Values::Int64(v) => Some((sys::GAMUT_INT64, v.as_ptr().cast())),
            Values::Text(_) => None,
        }
    }
    fn stored(&self) -> &'static str {
        match self {
            Values::Float64(_) => "float64",
            Values::Float32(_) => "float32",
            Values::Int64(_) => "int64",
            Values::Text(_) => "text",
        }
    }
}

mod read {
    pub trait Sealed {}
    impl Sealed for f64 {}
    impl Sealed for f32 {}
    impl Sealed for i64 {}
    impl Sealed for String {}
}

/// A type that stored values are read as, where it holds every one of them
/// exactly: any number as f64, unless it is a whole number above 2^53, and else
/// the type they are stored in.
pub trait Read: read::Sealed + Sized {
    #[doc(hidden)]
    fn read(v: Values) -> Result<Vec<Self>>;
}

fn other<T>(v: &Values, asked: &str) -> Result<Vec<T>> {
    refuse(format!("the values are stored as {} and are not read as {asked}", v.stored()))
}

impl Read for f64 {
    fn read(v: Values) -> Result<Vec<f64>> {
        match v {
            Values::Float64(v) => Ok(v),
            Values::Float32(v) => Ok(v.into_iter().map(f64::from).collect()),
            Values::Int64(v) => match v.iter().find(|x| x.unsigned_abs() > 1 << 53) {
                Some(x) => refuse(format!("{x} is not an f64 exactly; read the values as i64")),
                None => Ok(v.into_iter().map(|x| x as f64).collect()),
            },
            v => other(&v, "f64"),
        }
    }
}
impl Read for f32 {
    fn read(v: Values) -> Result<Vec<f32>> {
        match v {
            Values::Float32(v) => Ok(v),
            v => other(&v, "f32"),
        }
    }
}
impl Read for i64 {
    fn read(v: Values) -> Result<Vec<i64>> {
        match v {
            Values::Int64(v) => Ok(v),
            v => other(&v, "i64"),
        }
    }
}
impl Read for String {
    fn read(v: Values) -> Result<Vec<String>> {
        match v {
            Values::Text(v) => Ok(v),
            v => other(&v, "String"),
        }
    }
}

/// Values and their shape, in C order. A number, a text and a `Vec` turn into
/// one, as does an [`Array`]; a `bool` is the category "true" or "false". Two are equal
/// where their shape and values are, whatever their frames and directions.
#[derive(Debug, Clone)]
pub struct Data {
    /// Empty for one value.
    pub shape: Vec<usize>,
    pub values: Values,
    /// Of a vector or a component on a mesh from a study: its frame, and the direction of
    /// each column. A study that declares others refuses the values. Empty where they are not
    /// known.
    pub frame: String,
    pub directions: Vec<String>,
}

impl PartialEq for Data {
    fn eq(&self, other: &Data) -> bool {
        self.shape == other.shape && self.values == other.values
    }
}

impl Default for Data {
    /// No values.
    fn default() -> Data {
        Data { shape: vec![0], values: Values::Float64(Vec::new()), frame: String::new(), directions: Vec::new() }
    }
}

impl Data {
    /// The values as `T`, where it holds each of them exactly.
    pub fn read<T: Read>(self) -> Result<Array<T>> {
        Ok(Array { shape: self.shape, values: T::read(self.values)? })
    }
    // C reads as many values as the shape says.
    fn checked(&self, name: &str) -> Result<Vec<i64>> {
        let n = self.shape.iter().try_fold(1usize, |n, &d| n.checked_mul(d));
        if n != Some(self.values.len()) {
            return refuse(format!("{name}: the shape {:?} does not hold its {} values", self.shape, self.values.len()));
        }
        Ok(self.shape.iter().map(|&d| count(d)).collect())
    }
}

macro_rules! data_from {
    ($t:ty, $kind:ident) => {
        impl From<$t> for Data {
            fn from(v: $t) -> Data {
                Data { shape: Vec::new(), values: Values::$kind(vec![v]), ..Data::default() }
            }
        }
        impl From<Vec<$t>> for Data {
            fn from(v: Vec<$t>) -> Data {
                Data { shape: vec![v.len()], values: Values::$kind(v), ..Data::default() }
            }
        }
        impl From<Array<$t>> for Data {
            fn from(a: Array<$t>) -> Data {
                Data { shape: a.shape, values: Values::$kind(a.values), ..Data::default() }
            }
        }
    };
}
data_from!(f64, Float64);
data_from!(f32, Float32);
data_from!(i64, Int64);
data_from!(String, Text);

impl From<&str> for Data {
    fn from(v: &str) -> Data {
        v.to_owned().into()
    }
}
impl From<Vec<&str>> for Data {
    fn from(v: Vec<&str>) -> Data {
        v.into_iter().map(str::to_owned).collect::<Vec<_>>().into()
    }
}
impl From<bool> for Data {
    fn from(v: bool) -> Data {
        if v { "true" } else { "false" }.into()
    }
}

// --- the mesh ------------------------------------------------------------------------

/// Points, the cells that join them, and values on either. A run or a row that has
/// none, where the mesh varies as "mesh", takes the reason in its place, as
/// `"failed".into()`, in the words of a missing result (gamut/2).
#[derive(Debug, Clone, PartialEq)]
pub struct Mesh {
    /// points x dimensions, in C order.
    pub points: Vec<f64>,
    pub dimensions: usize,
    /// A VTK type per cell.
    pub celltypes: Vec<u8>,
    /// Where each cell starts in the connectivity, and last where the last ends.
    pub cell_offsets: Vec<i64>,
    /// The points of the cells, as positions.
    pub cell_connectivity: Vec<i64>,
    /// Arrays with a value per point first.
    pub point_data: BTreeMap<String, Data>,
    /// Arrays with a value per cell first.
    pub cell_data: BTreeMap<String, Data>,
    /// The producer's numbers for the points; empty to count them.
    pub point_ids: Vec<i64>,
    /// The producer's numbers for the cells; empty to count them.
    pub cell_ids: Vec<i64>,
    /// Of a mesh from a study: its name there.
    pub name: String,
    /// Of a mesh from a study: the units of its points. A study that declares others
    /// refuses the mesh. Empty where they are not known.
    pub units: String,
    /// Of a mesh from a study: the frame that its points are in, and which of its
    /// coordinates they have, as "x" and "z". A study that declares others refuses the mesh.
    /// Empty where they are not known.
    pub frame: String,
    pub coordinates: Vec<String>,
    /// Of a mesh from a study: the stored shape it is.
    pub shape_id: Option<i64>,
    /// Why there is no mesh, and then nothing else; empty where there is one.
    pub missing: String,
}

impl Default for Mesh {
    /// No points, of three coordinates.
    fn default() -> Mesh {
        Mesh {
            points: Vec::new(),
            dimensions: 3,
            celltypes: Vec::new(),
            cell_offsets: Vec::new(),
            cell_connectivity: Vec::new(),
            point_data: BTreeMap::new(),
            cell_data: BTreeMap::new(),
            point_ids: Vec::new(),
            cell_ids: Vec::new(),
            name: String::new(),
            units: String::new(),
            frame: String::new(),
            coordinates: Vec::new(),
            shape_id: None,
            missing: String::new(),
        }
    }
}

impl From<&str> for Mesh {
    fn from(reason: &str) -> Mesh {
        Mesh { missing: reason.into(), ..Mesh::default() }
    }
}

impl Mesh {
    pub fn n_points(&self) -> usize {
        self.points.len().checked_div(self.dimensions).unwrap_or(0)
    }
    pub fn n_cells(&self) -> usize {
        self.celltypes.len()
    }
    // Why there is no mesh, where that is what this says.
    fn reason(&self, name: &str) -> Result<Option<CString>> {
        if self.missing.is_empty() {
            return Ok(None);
        }
        if self.points.is_empty() && self.celltypes.is_empty() && self.point_data.is_empty() && self.cell_data.is_empty() {
            return c(&self.missing).map(Some);
        }
        let name = if name.is_empty() { "the mesh" } else { name };
        refuse(format!("{name} is {:?} and has points, cells or values too; give one of the two", self.missing))
    }
    // C reads as many as the counts say. Returns the offsets, those of no cells
    // where there are none.
    fn checked(&self, name: &str) -> Result<&[i64]> {
        let name = if name.is_empty() { "the mesh" } else { name };
        if self.dimensions == 0 || self.points.len() % self.dimensions != 0 {
            return refuse(format!("{name}: points are points x dimensions values"));
        }
        if !self.point_ids.is_empty() && self.point_ids.len() != self.n_points() {
            return refuse(format!("{name}: give an ID for every point, or none"));
        }
        if !self.cell_ids.is_empty() && self.cell_ids.len() != self.n_cells() {
            return refuse(format!("{name}: give an ID for every cell, or none"));
        }
        if self.celltypes.is_empty() && self.cell_offsets.is_empty() {
            return Ok(&[0]);
        }
        if self.cell_offsets.len() != self.n_cells() + 1 {
            return refuse(format!("{name}: cell_offsets has one more entry than there are cells"));
        }
        Ok(&self.cell_offsets)
    }
}

// NULL for what is not given.
fn or_null<T>(v: &[T]) -> *const T {
    if v.is_empty() {
        ptr::null()
    } else {
        v.as_ptr()
    }
}

// --- what a name is ----------------------------------------------------------------------

/// What one name is, or the file itself, from [`OpenStudy::describe`]. What does
/// not apply is `None` or empty.
#[derive(Debug, Clone, Default, PartialEq)]
#[non_exhaustive]
pub struct Info {
    pub name: String,
    pub units: Option<String>,
    /// "row", "node" or "cell"; none for a constant.
    pub at: Option<String>,
    pub mesh: Option<String>,
    /// Of an input or a label, or "result".
    pub role: Option<String>,
    pub dtype: Option<String>,
    pub bounds: Option<(f64, f64)>,
    pub axes: Vec<String>,
    pub categories: Vec<String>,
    /// Categories of a gamut/2 group used by no row, in dictionary order. Empty for other labels.
    pub without_rows: Vec<String>,
    /// Of an axis, or the values per row of a gamut/1 array.
    pub length: Option<i64>,
    pub relation: Option<Relation>,
    /// The vector it is a part of, and its direction.
    pub vector: Option<String>,
    pub component: Option<String>,
    /// Of a vector.
    pub components: Vec<String>,
    /// Of a vector, the directions of its columns.
    pub directions: Vec<String>,
    /// Whose directions they are, or that the points of a mesh are in.
    pub frame: Option<String>,
    /// Of a mesh in a frame: those that its points have.
    pub coordinates: Vec<String>,
    /// What it was made with: a word, such as "area", and the name of a constant, quantity
    /// or vector.
    pub reference_values: BTreeMap<String, String>,
    /// Of a frame, as the next three: the one that its origin and axes are given in.
    pub parent: Option<String>,
    /// The name of a vector, or "same" for that of the parent.
    pub origin: Option<String>,
    /// The same of each axis that is stated, by "x", "y" and "z".
    pub frame_axes: BTreeMap<String, String>,
    pub cylindrical_axis: Option<String>,
    pub run_group: Option<String>,
    pub long_name: Option<String>,
    pub description: Option<String>,
    /// Of a mesh: `None` where every row has the same, or "points" or "mesh".
    pub varies: Option<String>,
    /// Of a mesh: the vector whose components are its points.
    pub positions: Option<String>,
    pub group: Option<String>,
    pub dimensions: Option<i64>,
    pub n_shapes: Option<i64>,
    /// Of a mesh; `None` where they differ from row to row.
    pub n_points: Option<i64>,
    pub n_cells: Option<i64>,
    pub has_reference: bool,
    /// Of an axis: "coordinates", "labels" or "index". Of the file: "study",
    /// "prediction" or "model".
    pub kind: Option<String>,
    /// Of a correspondence.
    pub from_mesh: Option<String>,
    pub to_mesh: Option<String>,
    /// Of the file, as all that follow: "gamut/1" or "gamut/2".
    pub format: Option<String>,
    pub n_rows: Option<i64>,
    pub title: Option<String>,
    pub source: Option<String>,
    pub writer: Option<String>,
    pub written_with: Option<String>,
    pub created: Option<String>,
    pub license: Option<String>,
    pub references: Option<String>,
    pub note: Option<String>,
    pub portion_marking: Option<String>,
    pub generalisation_group: Option<String>,
    pub file_id: Option<String>,
    pub version_id: Option<String>,
    pub revision: Option<i64>,
    pub parent_revision: Option<i64>,
    pub ancestor_version_ids: Vec<String>,
    /// Number of leading rows inherited from each ancestor, in the same order.
    pub ancestor_row_counts: Vec<i64>,
    pub added_version_ids: Vec<String>,
    pub computed_from_version_id: Option<String>,
    pub derived_from_version_ids: Vec<String>,
    /// Of a prediction: what it was computed with, and for.
    pub model: Option<Version>,
    pub query: Option<Version>,
}

/// What a quantity says of another.
#[derive(Debug, Clone, Default, PartialEq)]
#[non_exhaustive]
pub struct Relation {
    pub of: String,
    pub statistic: Option<String>,
    pub q: Option<f64>,
    pub method: Option<String>,
    pub with_respect_to: Option<String>,
    pub axis: Option<String>,
}

/// One version of a file.
#[derive(Debug, Clone, Default, PartialEq, Eq)]
#[non_exhaustive]
pub struct Version {
    pub file_id: Option<String>,
    pub revision: Option<i64>,
    pub version_id: Option<String>,
}

// A dictionary of the core, freed when it is dropped.
struct Tree(*mut sys::gamut_tree);

impl Drop for Tree {
    fn drop(&mut self) {
        unsafe { sys::gamut_tree_free(self.0) }
    }
}

impl Tree {
    fn new(entries: &[(&str, Entry)]) -> Result<Tree> {
        let mut t = Tree(ptr::null_mut());
        call(|e| unsafe { sys::gamut_tree_new(&mut t.0, e) })?;
        t.fill("", entries)?;
        Ok(t)
    }
    // Those of a dictionary have its name and a "/" before their own, so a "/" in a word
    // would name another dictionary.
    fn fill<S: AsRef<str>>(&self, of: &str, entries: &[(S, Entry)]) -> Result<()> {
        let t = self;
        for (k, (key, entry)) in entries.iter().enumerate() {
            let key = key.as_ref();
            // The core would keep the last of the two.
            if entries[..k].iter().any(|(before, _)| before.as_ref() == key) {
                return refuse(format!("{key} is given twice"));
            }
            if !of.is_empty() && key.contains('/') {
                return refuse(format!("{key:?} in {} has a \"/\", which a word there cannot have", of.trim_end_matches('/')));
            }
            let path = format!("{of}{key}");
            let k = c(&path)?;
            let k = k.as_ptr();
            match entry {
                Entry::Text(s) => {
                    let s = c(s)?;
                    call(|e| unsafe { sys::gamut_tree_set_string(t.0, k, s.as_ptr(), e) })?;
                }
                Entry::Float(v) => call(|e| unsafe { sys::gamut_tree_set_float(t.0, k, *v, e) })?,
                Entry::Float32(v) => call(|e| unsafe { sys::gamut_tree_set_float(t.0, k, f64::from(*v), e) })?,
                Entry::Int(v) => call(|e| unsafe { sys::gamut_tree_set_int(t.0, k, *v, e) })?,
                Entry::Bool(v) => call(|e| unsafe { sys::gamut_tree_set_bool(t.0, k, c_int::from(*v), e) })?,
                Entry::Texts(v) => {
                    let v = c_all(v)?;
                    let p = pointers(&v);
                    call(|e| unsafe { sys::gamut_tree_set_strings(t.0, k, p.as_ptr(), count(p.len()), e) })?;
                }
                Entry::Floats(v) => {
                    let n = count(v.len());
                    call(|e| unsafe {
                        sys::gamut_tree_set_array(t.0, k, sys::GAMUT_FLOAT64, v.as_ptr().cast(), n, 1, &n, e)
                    })?;
                }
                Entry::Dict(v) => {
                    call(|e| unsafe { sys::gamut_tree_set_dict(t.0, k, e) })?;
                    t.fill(&format!("{path}/"), v)?;
                }
            }
        }
        Ok(())
    }
    fn view(&self) -> &NumbersView {
        unsafe { NumbersView::from_ptr(self.0) }
    }
    fn kind(&self, key: &str) -> Result<c_int> {
        let key = c(key)?;
        let mut kind = sys::GAMUT_TREE_ABSENT;
        call(|e| unsafe { sys::gamut_tree_kind(self.0, key.as_ptr(), &mut kind, e) })?;
        Ok(kind)
    }
    fn word(&self, key: &str) -> Result<Option<String>> {
        if self.kind(key)? != sys::GAMUT_TREE_STRING {
            return Ok(None);
        }
        self.view().get_string(key).map(Some)
    }
    fn words(&self, key: &str) -> Result<Vec<String>> {
        match self.kind(key)? {
            sys::GAMUT_TREE_STRINGS => self.view().get_strings(key),
            _ => Ok(Vec::new()),
        }
    }
    fn named(&self, key: &str) -> Result<BTreeMap<String, String>> {
        if self.kind(key)? != sys::GAMUT_TREE_DICT {
            return Ok(BTreeMap::new());
        }
        let keys = self.view().keys(key)?;
        keys.into_iter().map(|k| self.view().get_string(&format!("{key}/{k}")).map(|name| (k, name))).collect()
    }
    fn whole(&self, key: &str) -> Result<Option<i64>> {
        match self.kind(key)? {
            sys::GAMUT_TREE_INT => self.view().get_int(key).map(Some),
            _ => Ok(None),
        }
    }
}

// --- reading ----------------------------------------------------------------------------

/// A study open to read, of either format, from [`open`]. Several threads may use
/// one study.
#[derive(Debug)]
pub struct OpenStudy<'a> {
    s: *mut y::gamut_study,
    // The study of another module that this one reads.
    of: PhantomData<&'a ()>,
}

// study.h: the calls that read take turns.
unsafe impl Send for OpenStudy<'static> {}
unsafe impl Sync for OpenStudy<'static> {}

impl Drop for OpenStudy<'_> {
    fn drop(&mut self) {
        unsafe { y::gamut_study_close(self.s) }
    }
}

/// Opens the study at `path`, of either format. A model is not one:
/// [`crate::open`] and [`crate::exchange::open_contract`] read those.
pub fn open(path: &str) -> Result<OpenStudy<'static>> {
    open_with(path, &Options::new())
}

/// The same with [`Options::check_all`] and [`Options::memory`], which are for a
/// gamut/2 file. An option that the file's format does not have is refused.
pub fn open_with(path: &str, options: &Options) -> Result<OpenStudy<'static>> {
    let (path, options) = (c(path)?, options.given()?);
    let mut s = OpenStudy { s: ptr::null_mut(), of: PhantomData };
    call(|e| unsafe { y::gamut_study_open(path.as_ptr(), options.0, &mut s.s, e) })?;
    Ok(s)
}

impl<'a> OpenStudy<'a> {
    /// These calls for a study of [`crate::exchange`], such as the inputs of a
    /// request, which stays open.
    pub fn of(study: &'a StudyView) -> Result<OpenStudy<'a>> {
        OpenStudy::made(ptr::null(), study.handle())
    }
    /// These calls for an open gamut/1 file.
    pub fn of_file(study: &'a crate::Study) -> Result<OpenStudy<'a>> {
        OpenStudy::made(study.handle(), ptr::null())
    }
    fn made(one: *const sys::gamut_file, two: *const x::gamut_exchange) -> Result<OpenStudy<'a>> {
        let mut s = OpenStudy { s: ptr::null_mut(), of: PhantomData };
        let path = c("the study")?;
        call(|e| unsafe { y::gamut_study_of(one, two, path.as_ptr(), &mut s.s, e) })?;
        Ok(s)
    }

    /// The study, for the calls of study.h.
    pub fn handle(&self) -> *const y::gamut_study {
        self.s
    }

    /// "gamut/1" or "gamut/2".
    pub fn format(&self) -> String {
        unsafe { CStr::from_ptr(y::gamut_study_format(self.s)) }.to_string_lossy().into_owned()
    }

    /// The number of rows: runs, or saved steps of transient runs.
    pub fn n_rows(&self) -> Result<usize> {
        let mut n = 0;
        call(|e| unsafe { y::gamut_study_row_ids(self.s, ptr::null_mut(), 0, &mut n, e) })?;
        size(n)
    }

    /// The producer's number for each row.
    pub fn row_ids(&self) -> Result<Vec<i64>> {
        let mut ids = buffer::<i64>(&[self.n_rows()?])?;
        let mut n = 0;
        call(|e| unsafe { y::gamut_study_row_ids(self.s, ids.as_mut_ptr(), count(ids.len()), &mut n, e) })?;
        Ok(ids)
    }

    /// The positions of the rows with these IDs.
    pub fn find_rows(&self, ids: &[i64]) -> Result<Vec<usize>> {
        self.found(ids)?.into_iter().map(size).collect()
    }
    fn found(&self, ids: &[i64]) -> Result<Vec<i64>> {
        let mut at = buffer::<i64>(&[ids.len()])?;
        call(|e| unsafe { y::gamut_study_find_rows(self.s, ids.as_ptr(), count(ids.len()), at.as_mut_ptr(), e) })?;
        Ok(at)
    }

    /// The names of one kind: "inputs", "results", "other" (quantities whose
    /// producer said neither), "labels" (including input labels),
    /// "constants", "meshes", "mesh_labels",
    /// "axes", "vectors" (quantities that are the components of one),
    /// "correspondences" or "frames". In a gamut/2 model or prediction, the
    /// operations identify inputs even when a field has no role or a label is categorical. The inputs of a gamut/1 model come in the order in which it
    /// reads them, and of a file with several models in that of the first.
    pub fn names(&self, kind: &str) -> Result<Vec<String>> {
        let kind = c(kind)?;
        self.strings(|s, out, e| unsafe { y::gamut_study_names(s, kind.as_ptr(), out, e) })
    }

    /// What one name is, or with "" the file itself, its title among the rest.
    pub fn describe(&self, name: &str) -> Result<Info> {
        let t = self.tree(name)?;
        let bounds = match t.kind("bounds")? {
            sys::GAMUT_TREE_NUMBERS => {
                let both = t.view().get_array::<f64>("bounds")?.values;
                Some((both[0], both[1]))
            }
            _ => None,
        };
        let relation = match t.kind("relation")? {
            sys::GAMUT_TREE_DICT => Some(Relation {
                of: t.word("relation/of")?.unwrap_or_default(),
                statistic: t.word("relation/statistic")?,
                q: match t.kind("relation/q")? {
                    sys::GAMUT_TREE_FLOAT => Some(t.view().get_float("relation/q")?),
                    _ => None,
                },
                method: t.word("relation/method")?,
                with_respect_to: t.word("relation/with_respect_to")?,
                axis: t.word("relation/axis")?,
            }),
            _ => None,
        };
        let version = |of: &str| -> Result<Option<Version>> {
            if t.kind(of)? != sys::GAMUT_TREE_DICT {
                return Ok(None);
            }
            Ok(Some(Version {
                file_id: t.word(&format!("{of}/file_id"))?,
                revision: t.whole(&format!("{of}/revision"))?,
                version_id: t.word(&format!("{of}/version_id"))?,
            }))
        };
        Ok(Info {
            name: t.word("name")?.unwrap_or_default(),
            units: t.word("units")?,
            at: t.word("at")?,
            mesh: t.word("mesh")?,
            role: t.word("role")?,
            dtype: t.word("dtype")?,
            bounds,
            axes: t.words("axes")?,
            categories: t.words("categories")?,
            without_rows: t.words("without_rows")?,
            length: t.whole("length")?,
            relation,
            vector: t.word("vector")?,
            component: t.word("component")?,
            components: t.words("components")?,
            directions: t.words("directions")?,
            frame: t.word("frame")?,
            coordinates: t.words("coordinates")?,
            reference_values: t.named("reference_values")?,
            parent: t.word("parent")?,
            origin: t.word("origin")?,
            frame_axes: t.named("axes")?,
            cylindrical_axis: t.word("cylindrical_axis")?,
            run_group: t.word("run_group")?,
            long_name: t.word("long_name")?,
            description: t.word("description")?,
            varies: t.word("varies")?,
            positions: t.word("positions")?,
            group: t.word("group")?,
            dimensions: t.whole("dimensions")?,
            n_shapes: t.whole("n_shapes")?,
            n_points: t.whole("n_points")?,
            n_cells: t.whole("n_cells")?,
            has_reference: t.kind("has_reference")? == sys::GAMUT_TREE_BOOL && t.view().get_bool("has_reference")?,
            kind: t.word("kind")?,
            from_mesh: t.word("from_mesh")?,
            to_mesh: t.word("to_mesh")?,
            format: t.word("format")?,
            n_rows: t.whole("n_rows")?,
            title: t.word("title")?,
            source: t.word("source")?,
            writer: t.word("writer")?,
            written_with: t.word("written_with")?,
            created: t.word("created")?,
            license: t.word("license")?,
            references: t.word("references")?,
            note: t.word("note")?,
            portion_marking: t.word("portion_marking")?,
            generalisation_group: t.word("generalisation_group")?,
            file_id: t.word("file_id")?,
            version_id: t.word("version_id")?,
            revision: t.whole("revision")?,
            parent_revision: t.whole("parent_revision")?,
            ancestor_version_ids: t.words("ancestor_version_ids")?,
            ancestor_row_counts: match t.kind("ancestor_row_counts")? {
                sys::GAMUT_TREE_NUMBERS => t.view().get_array::<i64>("ancestor_row_counts")?.values,
                _ => Vec::new(),
            },
            added_version_ids: t.words("added_version_ids")?,
            computed_from_version_id: t.word("computed_from_version_id")?,
            derived_from_version_ids: t.words("derived_from_version_ids")?,
            model: version("model")?,
            query: version("query")?,
        })
    }

    /// The free public notes: a text, a whole number or a number for each key.
    pub fn notes(&self) -> Result<BTreeMap<String, Entry>> {
        let mut t = Tree(ptr::null_mut());
        call(|e| unsafe { y::gamut_study_notes(self.s, &mut t.0, e) })?;
        let mut out = BTreeMap::new();
        for key in t.view().keys("")? {
            let value = match t.kind(&key)? {
                sys::GAMUT_TREE_INT => Entry::Int(t.view().get_int(&key)?),
                sys::GAMUT_TREE_FLOAT => Entry::Float(t.view().get_float(&key)?),
                sys::GAMUT_TREE_BOOL => Entry::Bool(t.view().get_bool(&key)?),
                _ => Entry::Text(t.view().get_string(&key)?),
            };
            out.insert(key, value);
        }
        Ok(out)
    }

    /// What the study holds in a few lines, which printing it gives too.
    pub fn summary(&self) -> Result<String> {
        Ok(self.strings(|s, out, e| unsafe { y::gamut_study_summary(s, out, e) })?.join("\n"))
    }

    /// The values of a quantity, label, axis or mesh label.
    ///
    /// One per row, or per row and node or cell of its mesh; then its own axes; and
    /// last, for a vector, one per direction. A label gives its categories, as
    /// `String`. A missing value is NaN, and [`OpenStudy::reasons`] says why.
    /// Where each row has a mesh of its own, read one row at a time.
    pub fn values<T: Read>(&self, name: &str, at: impl Into<At>) -> Result<Array<T>> {
        self.data(name, at)?.read()
    }

    /// The same in the type they are stored in.
    pub fn data(&self, name: &str, at: impl Into<At>) -> Result<Data> {
        let a = Asked::new(self, name, at.into())?;
        let (dtype, whole) = a.shape()?;
        let values = match dtype {
            y::GAMUT_TEXT => Values::Text(self.strings(|s, out, e| unsafe {
                y::gamut_study_texts(s, a.name.as_ptr(), a.rows(), a.n_rows(), a.place(), a.sites(), a.n_sites(), out, e)
            })?),
            sys::GAMUT_FLOAT32 => Values::Float32(a.read(dtype, &whole)?),
            sys::GAMUT_INT64 => Values::Int64(a.read(dtype, &whole)?),
            _ => Values::Float64(a.read(dtype, &whole)?),
        };
        Ok(Data { shape: a.dropped(whole)?, values, ..Data::default() })
    }

    /// Why values are missing, one reason for each: [`Reason::Present`] where it is
    /// there. gamut/1 keeps no reason, so there it is [`Reason::Unspecified`]. For a
    /// changing mesh, give its name for one reason per row. For positions stored
    /// as fields, give the position vector's name for one reason per coordinate.
    pub fn reasons(&self, name: &str, at: impl Into<At>) -> Result<Array<Reason>> {
        let a = Asked::new(self, name, at.into())?;
        let (_, whole) = a.shape()?;
        let mut codes = buffer::<u8>(&whole)?;
        call(|e| unsafe {
            y::gamut_study_values(self.s, a.name.as_ptr(), a.rows(), a.n_rows(), a.place(), a.sites(), a.n_sites(), 0,
                                  ptr::null_mut(), codes.as_mut_ptr(), count(codes.len()), e)
        })?;
        Ok(Array { shape: a.dropped(whole)?, values: codes.into_iter().map(Reason::of).collect::<Result<_>>()? })
    }

    /// The mesh of a row, as `mesh("wing", row(1))`, with the values on it. One
    /// that is the same in every row needs no row (`..`), and then has no values.
    /// The name can be "" where the study has one mesh.
    pub fn mesh(&self, name: &str, at: impl Into<At>) -> Result<Mesh> {
        let at = at.into();
        at.checked()?;
        if at.sites.is_some() {
            return refuse("a mesh is read whole; leave its nodes and cells out");
        }
        let row = match (&at.rows, &at.row_ids) {
            (None, None) => None,
            (Some(r), _) | (_, Some(r)) if !r.single => return refuse("a mesh is that of one row; give row or row_id"),
            (Some(r), _) => Some(r.at[0]),
            (_, Some(r)) => Some(self.found(&r.at)?[0]),
        };
        let (which, of) = match (row, at.shape_id, at.reference) {
            (None, None, false) => (y::GAMUT_MESH_OF_ALL, 0),
            (Some(k), None, false) => (y::GAMUT_MESH_OF_ROW, k),
            (None, Some(id), false) => (y::GAMUT_MESH_OF_SHAPE, id),
            (None, None, true) => (y::GAMUT_MESH_REFERENCE, 0),
            _ => return refuse("say which mesh by one of row, row_id, shape_id and reference"),
        };
        let given = c(name)?;
        let (mut n, mut cells, mut corners, mut shape) = (0, 0, 0, 0);
        let (mut dimensions, mut has_shape) = (0, 0);
        call(|e| unsafe {
            y::gamut_study_mesh_size(self.s, given.as_ptr(), which, of, &mut n, &mut dimensions, &mut cells, &mut corners,
                                     &mut has_shape, &mut shape, e)
        })?;
        let (points, width) = (size(n)?, size(i64::from(dimensions))?);
        let mut m = Mesh {
            points: buffer(&[points, width])?,
            dimensions: width,
            celltypes: buffer(&[size(cells)?])?,
            cell_offsets: buffer(&[size(cells)? + 1])?,
            cell_connectivity: buffer(&[size(corners)?])?,
            point_ids: buffer(&[points])?,
            cell_ids: buffer(&[size(cells)?])?,
            shape_id: (has_shape != 0).then_some(shape),
            ..Mesh::default()
        };
        call(|e| unsafe {
            y::gamut_study_mesh(self.s, given.as_ptr(), which, of, n, dimensions, cells, corners, m.points.as_mut_ptr(),
                                m.point_ids.as_mut_ptr(), m.celltypes.as_mut_ptr(), m.cell_offsets.as_mut_ptr(),
                                m.cell_connectivity.as_mut_ptr(), m.cell_ids.as_mut_ptr(), e)
        })?;
        m.name = if name.is_empty() { self.names("meshes")?.remove(0) } else { name.to_owned() };
        let told = self.describe(&m.name)?;
        m.units = told.units.unwrap_or_default();
        m.frame = told.frame.unwrap_or_default();
        m.coordinates = told.coordinates;
        let Some(position) = row.filter(|_| !at.without_data) else { return Ok(m) };
        let called = c(&m.name)?;
        for (place, data) in [(NODE, &mut m.point_data), (CELL, &mut m.cell_data)] {
            let on = self.strings(|s, out, e| unsafe {
                y::gamut_study_mesh_data(s, called.as_ptr(), place.as_ptr(), out, e)
            })?;
            for field in on {
                let mut values = self.data(&field, At::default().with_rows(vec![position], true))?;
                let told = self.describe(&field)?;
                values.directions = if told.directions.is_empty() { told.component.into_iter().collect() } else { told.directions };
                if !values.directions.is_empty() {
                    values.frame = told.frame.unwrap_or_default();
                }
                data.insert(field, values);
            }
        }
        Ok(m)
    }

    fn strings(
        &self,
        f: impl FnOnce(*const y::gamut_study, *mut *mut sys::gamut_strings, *mut sys::gamut_error) -> c_int,
    ) -> Result<Vec<String>> {
        let mut s = Strings::new();
        call(|e| f(self.s, &mut s.0, e))?;
        Ok(s.take())
    }
    fn tree(&self, name: &str) -> Result<Tree> {
        let name = c(name)?;
        let mut t = Tree(ptr::null_mut());
        call(|e| unsafe { y::gamut_study_describe(self.s, name.as_ptr(), &mut t.0, e) })?;
        Ok(t)
    }
}

impl fmt::Display for OpenStudy<'_> {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self.summary() {
            Ok(text) => f.write_str(&text),
            Err(e) => write!(f, "a study that cannot be read: {e}"),
        }
    }
}

// A part of one name, as the C calls take it.
struct Asked<'s> {
    study: &'s OpenStudy<'s>,
    name: CString,
    rows: Option<Chosen>,
    sites: Option<(&'static CStr, Chosen)>,
}

impl<'s> Asked<'s> {
    fn new(study: &'s OpenStudy<'_>, name: &str, at: At) -> Result<Asked<'s>> {
        at.checked()?;
        if at.shape_id.is_some() || at.reference {
            return refuse("a shape is asked for with mesh, not with its values");
        }
        let rows = match at.row_ids {
            Some(ids) => Some(Chosen { at: study.found(&ids.at)?, single: ids.single }),
            None => at.rows,
        };
        Ok(Asked { study, name: c(name)?, rows, sites: at.sites })
    }
    // NULL is every row or site; an empty Vec's pointer is not NULL.
    fn rows(&self) -> *const i64 {
        self.rows.as_ref().map_or(ptr::null(), |r| r.at.as_ptr())
    }
    fn n_rows(&self) -> i64 {
        self.rows.as_ref().map_or(0, |r| count(r.at.len()))
    }
    fn place(&self) -> *const std::os::raw::c_char {
        self.sites.as_ref().map_or(ptr::null(), |(place, _)| place.as_ptr())
    }
    fn sites(&self) -> *const i64 {
        self.sites.as_ref().map_or(ptr::null(), |(_, s)| s.at.as_ptr())
    }
    fn n_sites(&self) -> i64 {
        self.sites.as_ref().map_or(0, |(_, s)| count(s.at.len()))
    }
    fn shape(&self) -> Result<(c_int, Vec<usize>)> {
        let (mut dtype, mut rank, mut shape) = (0, 0, [0i64; 16]);
        call(|e| unsafe {
            y::gamut_study_shape(self.study.s, self.name.as_ptr(), self.rows(), self.n_rows(), self.place(), self.sites(),
                                 self.n_sites(), &mut dtype, &mut rank, shape.as_mut_ptr(), 16, e)
        })?;
        Ok((dtype, shape[..size(i64::from(rank))?].iter().map(|&d| size(d)).collect::<Result<_>>()?))
    }
    fn read<T: Value>(&self, dtype: c_int, shape: &[usize]) -> Result<Vec<T>> {
        let mut out = buffer::<T>(shape)?;
        call(|e| unsafe {
            y::gamut_study_values(self.study.s, self.name.as_ptr(), self.rows(), self.n_rows(), self.place(), self.sites(),
                                  self.n_sites(), dtype, out.as_mut_ptr().cast(), ptr::null_mut(), count(out.len()), e)
        })?;
        Ok(out)
    }
    // Without the dimensions of a single row, node or cell.
    fn dropped(&self, mut shape: Vec<usize>) -> Result<Vec<usize>> {
        let one_row = self.rows.as_ref().is_some_and(|r| r.single);
        let one_site = self.sites.as_ref().is_some_and(|(_, s)| s.single);
        if one_row || one_site {
            // The values of a mesh label have no rows.
            let has_rows = !self.study.names("mesh_labels")?.iter().any(|l| l.as_bytes() == self.name.as_bytes());
            if one_site {
                shape.remove(usize::from(has_rows));
            }
            if one_row && has_rows {
                shape.remove(0);
            }
        }
        Ok(shape)
    }
}

// --- writing ------------------------------------------------------------------------------

/// The value of a word in a declaration, or of a note.
#[derive(Debug, Clone, PartialEq)]
#[non_exhaustive]
pub enum Entry {
    Text(String),
    Float(f64),
    /// A constant that is one is stored as float32, unless its entries give a dtype.
    Float32(f32),
    Int(i64),
    Bool(bool),
    Texts(Vec<String>),
    Floats(Vec<f64>),
    /// Each word once, as `[("area", "sref"), ("dynamic_pressure", "q")].into()`.
    Dict(Vec<(String, Entry)>),
}

impl From<&str> for Entry {
    fn from(v: &str) -> Entry {
        Entry::Text(v.into())
    }
}
impl From<String> for Entry {
    fn from(v: String) -> Entry {
        Entry::Text(v)
    }
}
impl From<f64> for Entry {
    fn from(v: f64) -> Entry {
        Entry::Float(v)
    }
}
impl From<f32> for Entry {
    fn from(v: f32) -> Entry {
        Entry::Float32(v)
    }
}
impl From<i64> for Entry {
    fn from(v: i64) -> Entry {
        Entry::Int(v)
    }
}
impl From<bool> for Entry {
    fn from(v: bool) -> Entry {
        Entry::Bool(v)
    }
}
impl<const N: usize> From<[&str; N]> for Entry {
    fn from(v: [&str; N]) -> Entry {
        Entry::Texts(v.iter().map(|&s| s.to_owned()).collect())
    }
}
impl From<Vec<String>> for Entry {
    fn from(v: Vec<String>) -> Entry {
        Entry::Texts(v)
    }
}
impl From<Vec<f64>> for Entry {
    fn from(v: Vec<f64>) -> Entry {
        Entry::Floats(v)
    }
}
/// A direction or a position, as `[0.0, 0.0, 1.0].into()`.
impl<const N: usize> From<[f64; N]> for Entry {
    fn from(v: [f64; N]) -> Entry {
        Entry::Floats(v.to_vec())
    }
}
/// A dictionary. Where its values are of several types, turn the first into an [`Entry`], as
/// `[("x", Entry::from("same")), ("z", [0.0, 0.0, 1.0].into())].into()`.
impl<T: Into<Entry>, const N: usize> From<[(&str, T); N]> for Entry {
    fn from(v: [(&str, T); N]) -> Entry {
        Entry::Dict(v.into_iter().map(|(word, value)| (word.to_owned(), value.into())).collect())
    }
}
/// Three numbers with their units, as `([6.0, 0.0, 0.5], "m").into()` for the origin of a frame.
impl<const N: usize> From<([f64; N], &str)> for Entry {
    fn from((value, units): ([f64; N], &str)) -> Entry {
        [("value", value.into()), ("units", Entry::from(units))].into()
    }
}

/// The words of a declaration and their values, as
/// `&[("units", "Pa".into()), ("at", "cell".into())]`, or its units alone where nothing
/// else is said, as `"Pa"`. study.h has the words of each kind, which are those of the Python
/// package.
#[derive(Debug, Clone, PartialEq)]
pub struct Entries<'a>(Cow<'a, [(&'a str, Entry)]>);

impl<'a> From<&str> for Entries<'a> {
    fn from(units: &str) -> Entries<'a> {
        Entries(Cow::Owned(vec![("units", units.into())]))
    }
}
impl<'a> From<&'a [(&'a str, Entry)]> for Entries<'a> {
    fn from(all: &'a [(&'a str, Entry)]) -> Entries<'a> {
        Entries(Cow::Borrowed(all))
    }
}
impl<'a, const N: usize> From<&'a [(&'a str, Entry); N]> for Entries<'a> {
    fn from(all: &'a [(&'a str, Entry); N]) -> Entries<'a> {
        Entries(Cow::Borrowed(all))
    }
}
impl<'a> From<&'a Vec<(&'a str, Entry)>> for Entries<'a> {
    fn from(all: &'a Vec<(&'a str, Entry)>) -> Entries<'a> {
        Entries(Cow::Borrowed(all))
    }
}

/// The same of a frame, where a text alone is its description.
#[derive(Debug, Clone, PartialEq)]
pub struct FrameEntries<'a>(Entries<'a>);

impl<'a> From<&str> for FrameEntries<'a> {
    fn from(description: &str) -> FrameEntries<'a> {
        FrameEntries(Entries(Cow::Owned(vec![("description", description.into())])))
    }
}
impl<'a> From<&'a [(&'a str, Entry)]> for FrameEntries<'a> {
    fn from(all: &'a [(&'a str, Entry)]) -> FrameEntries<'a> {
        FrameEntries(all.into())
    }
}
impl<'a, const N: usize> From<&'a [(&'a str, Entry); N]> for FrameEntries<'a> {
    fn from(all: &'a [(&'a str, Entry); N]) -> FrameEntries<'a> {
        FrameEntries(all.into())
    }
}
impl<'a> From<&'a Vec<(&'a str, Entry)>> for FrameEntries<'a> {
    fn from(all: &'a Vec<(&'a str, Entry)>) -> FrameEntries<'a> {
        FrameEntries(all.into())
    }
}

/// Why values of a result are missing (gamut/2): one word for all that are NaN, as
/// `"failed".into()`; or a [`Reason`] for each value, [`Reason::Present`] where there is
/// one, in an [`Array`] of their shape, or in a `Vec`, a slice or an array of Rust.
#[derive(Debug, Clone, PartialEq)]
pub struct Reasons(Why);

#[derive(Debug, Clone, PartialEq)]
enum Why {
    All(String),
    Each(Array<Reason>),
}

impl From<&str> for Reasons {
    fn from(word: &str) -> Reasons {
        Reasons(Why::All(word.into()))
    }
}
impl From<Array<Reason>> for Reasons {
    fn from(each: Array<Reason>) -> Reasons {
        Reasons(Why::Each(each))
    }
}
impl From<Vec<Reason>> for Reasons {
    fn from(each: Vec<Reason>) -> Reasons {
        Array { shape: vec![each.len()], values: each }.into()
    }
}
impl From<&[Reason]> for Reasons {
    fn from(each: &[Reason]) -> Reasons {
        each.to_vec().into()
    }
}
impl From<&Vec<Reason>> for Reasons {
    fn from(each: &Vec<Reason>) -> Reasons {
        each.clone().into()
    }
}
impl<const N: usize> From<&[Reason; N]> for Reasons {
    fn from(each: &[Reason; N]) -> Reasons {
        each.to_vec().into()
    }
}

/// How a run and its shapes are numbered (gamut/2).
#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub struct RunIds<'a> {
    pub row_id: Option<i64>,
    /// The shape each mesh of the run has, by its name as given; runs that share a
    /// shape store it once. Leave it out where a group says which it is.
    pub shape_ids: &'a [(&'a str, i64)],
}

/// The shapes of a mesh that varies, for [`NewStudy::add_meshes`].
#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub struct Shapes {
    /// Empty to count them.
    pub shape_ids: Vec<i64>,
    /// The position of each row's shape; empty where row k has shape k.
    pub shape_of_row: Vec<i64>,
}

/// How many points and cells each shape has, and how many entries all their
/// connectivity: needed first where the shapes of varies "mesh" are given one by
/// one.
#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub struct Counts {
    pub n_points: Vec<i64>,
    pub n_cells: Vec<i64>,
    pub n_corners: i64,
}

/// A new study, from [`create`]: declared, then given its runs one at a time, or
/// its rows and then its columns. What is given is stored exactly or refused.
/// Dropping the writer saves completed runs. A study written by column
/// needs an explicit [`NewStudy::close`].
#[derive(Debug)]
pub struct NewStudy<'a> {
    w: *mut y::gamut_writer,
    path: String,
    columns: bool,
    told: bool,
    remarks: Vec<String>,
    of: PhantomData<&'a mut ()>,
}

// study.h: a writer is used by one thread at a time.
unsafe impl Send for NewStudy<'static> {}

impl Drop for NewStudy<'_> {
    fn drop(&mut self) {
        if self.w.is_null() {
            return;
        }
        let stopped = call(|e| unsafe { y::gamut_writer_stop(self.w, 1, e) });
        if let Err(why) = stopped {
            say(&format!("{}: {why}", self.path));
        } else if self.columns && !self.told {
            say(&format!("{} was not written: its study was never closed. close() writes the file", self.path));
        }
        unsafe { y::gamut_writer_free(self.w) };
    }
}

// On stderr, where the marking notice is too. eprintln would panic where that is closed.
fn say(what: &str) {
    let _ = writeln!(std::io::stderr(), "gamut: {what}");
}

// What was begun on a writer and is not whole yet. Dropped before `done`, by a refusal
// or by a panic of the caller's own code, it is taken back, so that the study does not
// wait for the rest.
struct Begun(*mut y::gamut_writer);

impl Drop for Begun {
    fn drop(&mut self) {
        unsafe { y::gamut_writer_drop(self.0, ptr::null_mut()) };
    }
}

impl Begun {
    fn done(self) {
        mem::forget(self);
    }
    // Ends the mesh or quantity that was begun.
    fn end(self) -> Result<()> {
        call(|e| unsafe { y::gamut_writer_end(self.0, e) })?;
        self.done();
        Ok(())
    }
}

fn reason_of_all(w: *mut y::gamut_writer, name: &str, word: &str) -> Result<()> {
    let (name, word) = (c(name)?, c(word)?);
    call(|e| unsafe { y::gamut_writer_reason(w, name.as_ptr(), word.as_ptr(), e) })
}

// The core compares the frame that a mesh, or the values `on` it, come with, if any, with
// the declared one.
fn came_with(w: *mut y::gamut_writer, mesh: &CStr, on: Option<(&CStr, &CStr)>, frame: &str, directions: &[String]) -> Result<()> {
    let (place, name) = on.map_or((ptr::null(), ptr::null()), |(place, name)| (place.as_ptr(), name.as_ptr()));
    let (frame, directions) = (if frame.is_empty() { None } else { Some(c(frame)?) }, c_all(directions)?);
    let (frame, p) = (frame.as_ref().map_or(ptr::null(), |f| f.as_ptr()), pointers(&directions));
    call(|e| unsafe { y::gamut_writer_mesh_frame(w, mesh.as_ptr(), place, name, frame, p.as_ptr(), count(p.len()), e) })
}
fn codes(reasons: &[Reason]) -> Vec<u8> {
    reasons.iter().map(|&r| r as u8).collect()
}

// The shape of an array as C takes it, which reads as many values as that says.
fn held<T>(name: &str, a: &Array<T>) -> Result<Vec<i64>> {
    let n = a.shape.iter().try_fold(1usize, |n, &d| n.checked_mul(d));
    if n != Some(a.values.len()) {
        return refuse(format!("{name}: the shape {:?} does not hold its {} values", a.shape, a.values.len()));
    }
    Ok(a.shape.iter().map(|&d| count(d)).collect())
}

/// Create a gamut/2 study. Close it to write the completed file.
pub fn create(path: &str) -> Result<NewStudy<'static>> {
    new_study(path, None)
}

/// Choose "gamut/1" for an older reader, or "gamut/2".
pub fn create_with_format(path: &str, format: &str) -> Result<NewStudy<'static>> {
    new_study(path, Some(format))
}

fn new_study(path: &str, format: Option<&str>) -> Result<NewStudy<'static>> {
    let mut s = NewStudy::made(path);
    let (path, format) = (c(path)?, format.map(c).transpose()?);
    let selected = format.as_ref().map_or(ptr::null(), |f| f.as_ptr());
    call(|e| unsafe { y::gamut_writer_new(path.as_ptr(), selected, &mut s.w, e) })?;
    Ok(s)
}

/// Add runs to a study of either format with [`NewStudy::add_run`]. A mesh
/// shared by every run is already there. For gamut/2, check [`NewStudy::row_ids`]
/// for runs recovered from a stopped program before continuing.
pub fn add_to(path: &str) -> Result<NewStudy<'static>> {
    let mut s = NewStudy::made(path);
    let path = c(path)?;
    call(|e| unsafe { y::gamut_writer_add_to(ptr::null_mut(), path.as_ptr(), &mut s.w, e) })?;
    Ok(s)
}

impl<'a> NewStudy<'a> {
    fn made(path: &str) -> NewStudy<'a> {
        NewStudy {
            w: ptr::null_mut(),
            path: path.into(),
            columns: false,
            told: false,
            remarks: Vec::new(),
            of: PhantomData,
        }
    }

    /// Adds columns to a study that is being built with [`crate::exchange`], whose
    /// rows are set: the layout of a model, or results that arrive later. That
    /// study is finished by its own calls once this is dropped.
    pub fn of(building: &'a mut crate::exchange::Study) -> Result<NewStudy<'a>> {
        let mut s = NewStudy::made("the study");
        call(|e| unsafe { y::gamut_writer_of(building.handle_mut(), &mut s.w, e) })?;
        Ok(s)
    }

    /// The writer, for the calls of study.h; null once the study is closed.
    pub fn handle(&mut self) -> *mut y::gamut_writer {
        self.w
    }
    fn open(&self) -> Result<*mut y::gamut_writer> {
        if self.w.is_null() {
            return refuse("the study is closed");
        }
        Ok(self.w)
    }

    // --- declarations --------------------------------------------------------

    /// A text about the file, or how to store it: "source", "title",
    /// "compression" and the others of `gamut_writer_set`.
    pub fn set(&mut self, key: &str, value: &str) -> Result<()> {
        let (w, key, value) = (self.open()?, c(key)?, c(value)?);
        call(|e| unsafe { y::gamut_writer_set(w, key.as_ptr(), value.as_ptr(), e) })
    }
    /// A free public note: a text, a whole number or a number.
    pub fn note(&mut self, key: &str, value: impl Into<Entry>) -> Result<()> {
        let (w, t) = (self.open()?, Tree::new(&[(key, value.into())])?);
        call(|e| unsafe { y::gamut_writer_note(w, t.0, e) })
    }
    /// An input says its role: "design", "condition" or "time".
    pub fn input<'e>(&mut self, name: &str, entries: impl Into<Entries<'e>>) -> Result<()> {
        self.declare("input", name, &entries.into().0)
    }
    pub fn result<'e>(&mut self, name: &str, entries: impl Into<Entries<'e>>) -> Result<()> {
        self.declare("result", name, &entries.into().0)
    }
    /// Every row has the same mesh, unless `varies` says what differs: "points", which move
    /// on the same cells, or "mesh". With `group`, a label of the role "group", the runs of
    /// one of its categories have one shape: each brings it, and it is stored once.
    pub fn mesh<'e>(&mut self, name: &str, entries: impl Into<Entries<'e>>) -> Result<()> {
        self.declare("mesh", name, &entries.into().0)
    }
    pub fn label<'e>(&mut self, name: &str, entries: impl Into<Entries<'e>>) -> Result<()> {
        self.declare("label", name, &entries.into().0)
    }
    pub fn mesh_label<'e>(&mut self, name: &str, entries: impl Into<Entries<'e>>) -> Result<()> {
        self.declare("mesh_label", name, &entries.into().0)
    }
    /// An axis of quantities (gamut/2).
    pub fn axis<'e>(&mut self, name: &str, entries: impl Into<Entries<'e>>) -> Result<()> {
        self.declare("axis", name, &entries.into().0)
    }
    /// A right-handed coordinate frame (gamut/2), which quantities and meshes name with
    /// "frame". Its description alone, or its words, as `&[("parent", "body".into()),
    /// ("origin", "same".into()), ("axes", [("x", "drag_direction"), ("z", "lift_direction")].into())]`.
    /// The origin and each axis is the name of a vector, "same" for that of the parent, or
    /// three numbers, which for an origin have units: `([6.0, 0.0, 0.5], "m").into()`.
    pub fn frame<'e>(&mut self, name: &str, entries: impl Into<FrameEntries<'e>>) -> Result<()> {
        self.declare("frame", name, &entries.into().0 .0)
    }
    /// One number for the whole study, or a number for each direction of a "vector", of
    /// which `entries` say the units, or more. An `f32` is stored as float32 unless they give a dtype.
    pub fn constant<'e>(
        &mut self,
        name: &str,
        value: impl Into<Entry>,
        entries: impl Into<Entries<'e>>,
    ) -> Result<()> {
        let (value, mut entries) = (value.into(), entries.into().0.into_owned());
        if matches!(value, Entry::Float32(_)) && !entries.iter().any(|(word, _)| *word == "dtype") {
            entries.push(("dtype", "float32".into()));
        }
        entries.push(("value", value));
        self.declare("constant", name, &entries)
    }
    /// Ends the declarations and checks them together, so that a wrong one is refused
    /// before the first simulation and not after it. Otherwise the first run does so.
    pub fn start(&mut self) -> Result<()> {
        let w = self.open()?;
        call(|e| unsafe { y::gamut_writer_start(w, e) })
    }
    fn declare(&mut self, kind: &str, name: &str, entries: &[(&str, Entry)]) -> Result<()> {
        let (w, kind, name, t) = (self.open()?, c(kind)?, c(name)?, Tree::new(entries)?);
        call(|e| unsafe { y::gamut_writer_declare(w, kind.as_ptr(), name.as_ptr(), t.0, e) })
    }

    // --- runs ----------------------------------------------------------------

    /// One run, and the ID of its row.
    ///
    /// `values` has every input, result and label by name: a number, an array or the
    /// category of a label. A result that the run does not have is NaN, or in gamut/2 the
    /// reason, such as "failed". `meshes` has those of the run by name, or by "" where the
    /// study has one. A declared result that is an array on a mesh is taken from
    /// there; others are left out, and [`NewStudy::remarks`] names them. A mesh that is the
    /// same in every run is needed once. Where every run has a mesh of its own in gamut/2, a
    /// run without one says why in its place, as `&[("", &"failed".into())]`, and leaves out
    /// the results on it. A run that is refused leaves nothing behind.
    pub fn add_run(&mut self, values: &[(&str, Data)], meshes: &[(&str, &Mesh)]) -> Result<i64> {
        self.add_run_as(values, meshes, &RunIds::default(), &[])
    }

    /// The same, with the numbers of the run and its shapes, and why values are missing.
    ///
    /// A field can miss some of its values, which are then NaN. In gamut/2 `reasons` says
    /// why, by the name of the result, as `&[("cp", "failed".into())]`. A NaN without a
    /// reason is stored as "unspecified", and [`NewStudy::close`] says how many there are of
    /// each result, on stderr or to the function of [`crate::set_marking_notice`].
    pub fn add_run_as(
        &mut self,
        values: &[(&str, Data)],
        meshes: &[(&str, &Mesh)],
        ids: &RunIds,
        reasons: &[(&str, Reasons)],
    ) -> Result<i64> {
        let w = self.open()?;
        call(|e| unsafe { y::gamut_writer_run(w, e) })?;
        let begun = Begun(w);
        for (name, value) in values {
            let shape = value.checked(name)?;
            let (n, rank) = (c(name)?, int(shape.len(), "the rank")?);
            match (&value.values, value.values.numbers()) {
                (Values::Text(v), _) => {
                    let [text] = &v[..] else {
                        return refuse(format!("{name}: a run has one category of a label"));
                    };
                    let text = c(text)?;
                    call(|e| unsafe { y::gamut_writer_text(w, n.as_ptr(), text.as_ptr(), e) })?;
                }
                (_, Some((dtype, v))) => call(|e| unsafe {
                    y::gamut_writer_value(w, n.as_ptr(), dtype, rank, shape.as_ptr(), v, e)
                })?,
                _ => {}
            }
        }
        for (name, why) in reasons {
            match &why.0 {
                Why::All(word) => reason_of_all(w, name, word)?,
                Why::Each(each) => {
                    let (n, shape) = (c(name)?, held(name, each)?);
                    let (rank, codes) = (int(shape.len(), "the rank")?, codes(&each.values));
                    call(|e| unsafe {
                        y::gamut_writer_reasons(w, n.as_ptr(), rank, shape.as_ptr(), codes.as_ptr(), e)
                    })?;
                }
            }
        }
        if let Some((name, _)) = ids.shape_ids.iter().find(|(name, _)| !meshes.iter().any(|(m, _)| m == name)) {
            return refuse(format!("shape_ids names {name:?}, which is not among the meshes of the run"));
        }
        for (k, (name, _)) in ids.shape_ids.iter().enumerate() {
            if ids.shape_ids[..k].iter().any(|(before, _)| before == name) {
                return refuse(format!("the shape_id of {name:?} is given twice"));
            }
        }
        for (name, m) in meshes {
            let n = c(name)?;
            let shape = ids.shape_ids.iter().find(|(of, _)| of == name).map(|(_, id)| *id);
            if let Some(why) = m.reason(name)? {
                call(|e| unsafe {
                    y::gamut_writer_no_mesh(w, n.as_ptr(), why.as_ptr(), c_int::from(shape.is_some()), shape.unwrap_or(0), e)
                })?;
                continue;
            }
            let (offsets, units) = (m.checked(name)?, c(&m.units)?);
            let width = int(m.dimensions, "the coordinates per point")?;
            if !m.frame.is_empty() {
                came_with(w, &n, None, &m.frame, &m.coordinates)?;
            }
            call(|e| unsafe {
                y::gamut_writer_mesh(w, n.as_ptr(), units.as_ptr(), count(m.n_points()), width, sys::GAMUT_FLOAT64,
                                     m.points.as_ptr().cast(), or_null(&m.point_ids), count(m.n_cells()),
                                     or_null(&m.celltypes), offsets.as_ptr(), count(m.cell_connectivity.len()),
                                     or_null(&m.cell_connectivity), or_null(&m.cell_ids),
                                     c_int::from(shape.is_some()), shape.unwrap_or(0), e)
            })?;
            for (place, data) in [(NODE, &m.point_data), (CELL, &m.cell_data)] {
                for (field, d) in data {
                    let shape = d.checked(field)?;
                    let (f, rank) = (c(field)?, int(shape.len(), "the rank")?);
                    if !d.frame.is_empty() || !d.directions.is_empty() {
                        came_with(w, &n, Some((place, &f)), &d.frame, &d.directions)?;
                    }
                    match (&d.values, d.values.numbers()) {
                        (Values::Text(v), _) => {
                            let v = c_all(v)?;
                            let p = pointers(&v);
                            call(|e| unsafe {
                                y::gamut_writer_mesh_texts(w, n.as_ptr(), place.as_ptr(), f.as_ptr(), p.as_ptr(),
                                                           count(p.len()), e)
                            })?;
                        }
                        (_, Some((dtype, v))) => call(|e| unsafe {
                            y::gamut_writer_mesh_data(w, n.as_ptr(), place.as_ptr(), f.as_ptr(), ptr::null(), dtype, rank,
                                                      shape.as_ptr(), v, e)
                        })?,
                        _ => {}
                    }
                }
            }
        }
        let mut id = 0;
        let remark = published(|e| unsafe {
            y::gamut_writer_add(w, c_int::from(ids.row_id.is_some()), ids.row_id.unwrap_or(0), &mut id, e)
        })?;
        begun.done();
        self.remember(remark);
        Ok(id)
    }

    /// What the calls so far remarked on, which is on stderr too.
    pub fn remarks(&self) -> &[String] {
        &self.remarks
    }
    // On stderr too, so that nobody has to ask.
    fn remember(&mut self, remark: String) {
        if !remark.is_empty() {
            say(&remark);
            self.remarks.push(remark);
        }
    }

    /// The IDs of the rows so far, including any recovered runs.
    pub fn row_ids(&self) -> Result<Vec<i64>> {
        let w = self.open()?;
        let mut n = 0;
        call(|e| unsafe { y::gamut_writer_row_ids(w, ptr::null_mut(), 0, &mut n, e) })?;
        let mut ids = buffer::<i64>(&[size(n)?])?;
        call(|e| unsafe { y::gamut_writer_row_ids(w, ids.as_mut_ptr(), n, ptr::null_mut(), e) })?;
        Ok(ids)
    }

    // --- a column at a time (gamut/2) ------------------------------------------

    /// The rows, by how many. Inputs, results and meshes are then not declared,
    /// but added with their values.
    pub fn n_rows(&mut self, n: usize) -> Result<()> {
        let w = self.open()?;
        call(|e| unsafe { y::gamut_writer_rows(w, ptr::null(), count(n), e) })?;
        self.columns = true;
        Ok(())
    }
    /// The rows, by their IDs.
    pub fn set_row_ids(&mut self, ids: &[i64]) -> Result<()> {
        let w = self.open()?;
        call(|e| unsafe { y::gamut_writer_rows(w, ids.as_ptr(), count(ids.len()), e) })?;
        self.columns = true;
        Ok(())
    }

    /// A frame, after its parent and before what names it. The vectors that hold its
    /// origin and its axes can follow, and are needed when the study is closed.
    pub fn add_frame<'e>(&mut self, name: &str, entries: impl Into<FrameEntries<'e>>) -> Result<()> {
        self.frame(name, entries)
    }
    /// The one mesh of every row.
    pub fn add_mesh<'e>(&mut self, name: &str, mesh: &Mesh, entries: impl Into<Entries<'e>>) -> Result<()> {
        self.shapes(name, 1, |_, give| give(mesh), &entries.into(), &Shapes::default(), &Counts::default())
    }
    /// A mesh that varies from row to row, by its shapes. Where it varies as "mesh", the
    /// reason in place of a shape, as `"failed".into()`, says why there is none.
    pub fn add_meshes<'e>(
        &mut self,
        name: &str,
        shapes: &[Mesh],
        entries: impl Into<Entries<'e>>,
        which: &Shapes,
    ) -> Result<()> {
        let entries = entries.into();
        let counts = match entries.0.iter().any(|(word, v)| *word == "varies" && *v == Entry::from("mesh")) {
            true => Counts {
                n_points: shapes.iter().map(|m| count(m.n_points())).collect(),
                n_cells: shapes.iter().map(|m| count(m.n_cells())).collect(),
                n_corners: shapes.iter().map(|m| count(m.cell_connectivity.len())).sum(),
            },
            false => Counts::default(),
        };
        self.shapes(name, shapes.len(), |k, give| give(&shapes[k]), &entries, which, &counts)
    }
    /// The same with `n` shapes, each made by `next(k)` when it is written, for one
    /// larger than memory. `counts` has 0 points and 0 cells for a shape that is not there.
    pub fn add_meshes_from<'e>(
        &mut self,
        name: &str,
        n: usize,
        mut next: impl FnMut(usize) -> Mesh,
        entries: impl Into<Entries<'e>>,
        which: &Shapes,
        counts: &Counts,
    ) -> Result<()> {
        self.shapes(name, n, |k, give| give(&next(k)), &entries.into(), which, counts)
    }

    fn shapes(
        &mut self,
        name: &str,
        n: usize,
        mut each: impl FnMut(usize, &mut dyn FnMut(&Mesh) -> Result<()>) -> Result<()>,
        entries: &Entries,
        which: &Shapes,
        counts: &Counts,
    ) -> Result<()> {
        let (w, called, t) = (self.open()?, c(name)?, Tree::new(&entries.0)?);
        let fits = |v: &[i64]| v.is_empty() || v.len() == n;
        if !fits(&which.shape_ids) || !fits(&counts.n_points) || counts.n_cells.len() != counts.n_points.len() {
            return refuse(format!("{name}: give a shape ID and the counts for each of the {n} shapes"));
        }
        let no_shape = |why: &CStr| call(|e| unsafe { y::gamut_writer_no_shape(w, why.as_ptr(), e) });
        // Begins the mesh, with the reasons of the shapes before the first that is there.
        let begin = |dimensions: usize, none: &[CString]| -> Result<Begun> {
            let width = int(dimensions, "the coordinates per point")?;
            call(|e| unsafe {
                y::gamut_writer_begin_mesh(w, called.as_ptr(), t.0, width, count(n), or_null(&which.shape_ids),
                                           or_null(&which.shape_of_row), count(which.shape_of_row.len()),
                                           or_null(&counts.n_points), or_null(&counts.n_cells), counts.n_corners, e)
            })?;
            let begun = Begun(w);
            none.iter().try_for_each(|why| no_shape(why))?;
            Ok(begun)
        };
        // That one says how many coordinates a point has.
        let (mut begun, mut none, mut left) = (None, Vec::new(), Vec::new());
        for k in 0..n {
            each(k, &mut |m: &Mesh| {
                if let Some(why) = m.reason(name)? {
                    if begun.is_some() {
                        return no_shape(&why);
                    }
                    none.push(why);
                    return Ok(());
                }
                let (offsets, units) = (m.checked(name)?, c(&m.units)?);
                if begun.is_none() {
                    begun = Some(begin(m.dimensions, &none)?);
                    left = m.point_data.keys().chain(m.cell_data.keys()).cloned().collect();
                }
                let width = int(m.dimensions, "the coordinates per point")?;
                if !m.frame.is_empty() {
                    came_with(w, &called, None, &m.frame, &m.coordinates)?;
                }
                call(|e| unsafe {
                    y::gamut_writer_shape(w, units.as_ptr(), count(m.n_points()), width, sys::GAMUT_FLOAT64,
                                          m.points.as_ptr().cast(), or_null(&m.point_ids), count(m.n_cells()),
                                          or_null(&m.celltypes), offsets.as_ptr(), count(m.cell_connectivity.len()),
                                          or_null(&m.cell_connectivity), or_null(&m.cell_ids), e)
                })
            })?;
        }
        match begun {
            Some(begun) => begun.end()?,
            None => begin(3, &none)?.end()?,
        }
        if !left.is_empty() {
            self.remember(format!("{name}: a mesh added by itself is stored without the arrays on it, which are {}. Add those \
                                   that you need with add_quantity or add_label", left.join(", ")));
        }
        Ok(())
    }

    /// A quantity for all rows: a value per row, or per row and node or cell; then
    /// its axes; and for a vector one per direction. `entries` are as for a result,
    /// with "role" "result" or that of an input. A missing value is NaN, and `reasons`
    /// says why: one word, as `"failed"`, for all that are NaN, or one for each value, or
    /// `&[]`. One without a reason is stored as "unspecified", and a notice says how many
    /// there are, as [`NewStudy::close`] does of runs.
    pub fn add_quantity<'e, T: Value>(
        &mut self,
        name: &str,
        entries: impl Into<Entries<'e>>,
        values: &Array<T>,
        reasons: impl Into<Reasons>,
    ) -> Result<()> {
        let begun = self.begin::<T>(name, &entries.into())?;
        match reasons.into().0 {
            Why::All(word) => {
                reason_of_all(self.w, name, &word)?;
                self.part(name, values, &[])?;
            }
            Why::Each(each) if each.shape.len() > 1 && each.shape != values.shape => {
                return refuse(format!("{name}: the reasons have the shape {:?} and the values {:?}", each.shape, values.shape));
            }
            Why::Each(each) => self.part(name, values, &each.values)?,
        }
        begun.end()
    }
    /// One larger than memory, by its parts and the reasons of each: some whole rows
    /// or one row at a time. `reason` is why the values that are NaN are missing in the parts
    /// that have none, as `Some("failed")`.
    pub fn add_quantity_from<'e, T: Value>(
        &mut self,
        name: &str,
        entries: impl Into<Entries<'e>>,
        parts: impl IntoIterator<Item = (Array<T>, Vec<Reason>)>,
        reason: Option<&str>,
    ) -> Result<()> {
        let begun = self.begin::<T>(name, &entries.into())?;
        if let Some(word) = reason {
            reason_of_all(self.w, name, word)?;
        }
        for (values, reasons) in parts {
            self.part(name, &values, &reasons)?;
        }
        begun.end()
    }
    fn begin<T: Value>(&mut self, name: &str, entries: &Entries) -> Result<Begun> {
        let (w, name, t) = (self.open()?, c(name)?, Tree::new(&entries.0)?);
        call(|e| unsafe { y::gamut_writer_begin_quantity(w, name.as_ptr(), t.0, T::DTYPE, e) })?;
        Ok(Begun(w))
    }
    fn part<T: Value>(&mut self, name: &str, a: &Array<T>, reasons: &[Reason]) -> Result<()> {
        let shape = held(name, a)?;
        if !reasons.is_empty() && reasons.len() != a.values.len() {
            return refuse(format!("{name}: give a reason for each value, or none"));
        }
        let (rank, codes) = (int(shape.len(), "the rank")?, codes(reasons));
        call(|e| unsafe {
            y::gamut_writer_part(self.w, T::DTYPE, rank, shape.as_ptr(), a.values.as_ptr().cast(), or_null(&codes), e)
        })
    }

    /// A category for each row; or with "mesh" and "at" in `entries`, for each node or
    /// cell.
    pub fn add_label<'e>(
        &mut self,
        name: &str,
        categories: &[impl AsRef<str>],
        entries: impl Into<Entries<'e>>,
    ) -> Result<()> {
        let texts = c_all(categories)?;
        let p = pointers(&texts);
        let (w, name, t) = (self.open()?, c(name)?, Tree::new(&entries.into().0)?);
        call(|e| unsafe { y::gamut_writer_label(w, name.as_ptr(), t.0, p.as_ptr(), ptr::null(), count(p.len()), e) })
    }
    /// A whole number for each node or cell of a mesh.
    pub fn add_label_numbers<'e>(
        &mut self,
        name: &str,
        numbers: &[i64],
        entries: impl Into<Entries<'e>>,
    ) -> Result<()> {
        let (w, name, t) = (self.open()?, c(name)?, Tree::new(&entries.into().0)?);
        call(|e| unsafe {
            y::gamut_writer_label(w, name.as_ptr(), t.0, ptr::null(), numbers.as_ptr(), count(numbers.len()), e)
        })
    }

    /// Another path for a gamut/2 study that is not finished, as when its own was taken
    /// meanwhile.
    pub fn move_to(&mut self, path: &str) -> Result<()> {
        let (w, to) = (self.open()?, c(path)?);
        call(|e| unsafe { y::gamut_writer_move(w, to.as_ptr(), e) })?;
        self.path = path.into();
        Ok(())
    }

    /// Finishes the file. After success this does nothing. If an open reader
    /// blocks replacement, close the reader and retry. If an append ends with
    /// a separate copy, the error names it and the session is over.
    pub fn close(&mut self) -> Result<()> {
        if self.w.is_null() {
            return Ok(());
        }
        self.told = true;                          // a refusal says why there is no file
        let remark = published(|e| unsafe { y::gamut_writer_finish(self.w, e) })?;
        self.remember(remark);
        unsafe { y::gamut_writer_free(self.w) };
        self.w = ptr::null_mut();
        Ok(())
    }
}
