//! The gamut/2 exchange from Rust, `gamut::exchange`, on the core gamut/1
//! uses: each reader kept to its own format, a study read back exactly, the shapes the
//! core plans and this module holds values to, refusals that change nothing,
//! a model contract inspected and applied, with a request that outlives its
//! sources and answers corrected after a refusal, cells and row labels
//! carried exactly through a study and a request, moving and changing
//! geometry with its cells and packed fields, mesh labels on sites and
//! cells, and semantic declarations read back and carried through a
//! revision.
use std::collections::BTreeMap;
use std::path::Path;

use gamut::exchange::{
    self, Added, Adding, Answer, Axis, Catalog, Cells, ChangingCells, Code, Codes, Collection,
    Component, Correspondence, Dimension, Dtype, Identity, MeshLabel, MovingSupport,
    Note, Numbers, NumbersView, Operation, Options, Reader, Reason, Relation, Role, RowLabel,
    Selection, Span, Study, StudyView, SupportInfo, SupportKind,
};
use gamut::study::{self, NewStudy, OpenStudy};

// This integration test is a separate crate. If an enum is closed again,
// the compiler will reject its fallback as unreachable.
#[test]
#[deny(unreachable_patterns)]
fn a_client_can_decline_unfamiliar_cases() {
    use Collection::*;
    use Reason::*;
    use SupportKind::*;

    let supported = |reason, collection, kind| {
        match reason {
            Present | NotObserved | Failed | Withheld | Unspecified | NotApplicable => (),
            _ => return Err("unsupported reason"),
        }
        match collection {
            Supports | Quantities | Correspondences | Axes | RowLabels | MeshLabels | Frames => (),
            _ => return Err("unsupported collection"),
        }
        match kind {
            Fixed | Moving | Changing | PositionFields => Ok(()),
            _ => Err("unsupported support kind"),
        }
    };
    assert_eq!(supported(NotApplicable, Frames, PositionFields), Ok(()));
}

// A folder of its own per test, removed at the end.
struct Folder(std::path::PathBuf);

impl Folder {
    fn new(name: &str) -> Folder {
        let dir =
            std::env::temp_dir().join(format!("gamut-rust-exchange-{name}-{}", std::process::id()));
        std::fs::create_dir(&dir).unwrap();
        Folder(dir)
    }
    fn path(&self, file: &str) -> String {
        self.0.join(file).to_str().unwrap().to_string()
    }
}

impl Drop for Folder {
    fn drop(&mut self) {
        let _ = std::fs::remove_dir_all(&self.0);
    }
}

const MARKING: &str = "Example data for the design team";
const LARGE_ROW: i64 = (1 << 53) + 1; // not a float64

// The rule a call is refused with ("error" when it names none), or "" when it
// succeeds.
fn refused<T>(result: gamut::Result<T>) -> String {
    match result {
        Ok(_) => String::new(),
        Err(e) if e.rule().is_empty() => "error".into(),
        Err(e) => e.rule().into(),
    }
}

fn is_result(s: &StudyView, name: &str) -> bool {
    OpenStudy::of(s).unwrap().describe(name).unwrap().role.as_deref() == Some("result")
}

fn published_notice(notice: &str) -> bool {
    notice.is_empty() || notice.starts_with("published; ")
}

fn bits64(values: &[f64]) -> Vec<u64> {
    values.iter().map(|v| v.to_bits()).collect()
}

fn bits32(values: &[f32]) -> Vec<u32> {
    values.iter().map(|v| v.to_bits()).collect()
}

fn quantities(s: &StudyView) -> usize {
    s.names(Collection::Quantities).unwrap().len()
}

// --- both formats -----------------------------------------------------------------

#[test]
fn one_core_reads_and_writes_both_formats() {
    assert_eq!(exchange::format(), "gamut/2");
    let dir = Folder::new("formats");
    let (table, study) = (dir.path("table.gamut"), dir.path("study.nc"));
    let mut t = gamut::create(&table, "tests", "", "").unwrap();
    t.declare_parameter("x", "design", "1").unwrap();
    t.add_run(&[("x", 1.0.into())], &[]).unwrap();
    t.close().unwrap();
    assert_eq!(exchange::identify(&table).unwrap(), Reader::V1Data);
    assert_eq!(gamut::open(&table).unwrap().row_count().unwrap(), 1);
    {
        let mut s = Study::new().unwrap();
        s.set_text("file_id", Some("study")).unwrap();
        s.set_revision(1, None).unwrap();
        s.set_text("marking", Some(MARKING)).unwrap();
        s.set_rows(&[1]).unwrap();
        s.quantity("x", "1").add(&[1], &[1.0]).unwrap();
        assert!(published_notice(&s.create(&study).unwrap()));
    }
    assert_eq!(exchange::identify(&study).unwrap(), Reader::Study);
    assert_ne!(refused(gamut::open(&study)), ""); // another major format version
    assert_eq!(exchange::open(&study).unwrap().rows().unwrap(), [1]);
}

#[test]
fn one_marking_for_the_joined_study() -> Result<(), gamut::Error> {
    let dir = Folder::new("marking");
    let (dst, src) = (dir.path("dst.nc"), dir.path("src.nc"));
    for (id, path, marking) in [(1, &dst, "Original"), (2, &src, "Later")] {
        let mut s = Study::new()?;
        s.set_text("marking", Some(marking))?;
        s.set_rows(&[id])?;
        s.quantity("x", "1").add(&[1], &[1.0])?;
        s.create(path)?;
    }
    assert!(exchange::append_files_with(&dst, &[&src], &Options::new().marking("")).is_err());
    let take = Options::new().marking_from("source");
    let strict = Options::new().marking_from("source").strict();
    let err = exchange::append_files_with(&dst, &[&src], &strict).unwrap_err();
    assert_eq!(err.rule(), "R7");
    assert_eq!(exchange::open(&dst)?.rows()?, vec![1]);
    let (count, lines) = exchange::append_files_with_remarks(&dst, &[&src], &take)?;
    assert_eq!(count, 1);
    assert!(lines.iter().any(|s| s.contains("neither file describes")));
    assert_eq!(exchange::open(&dst)?.text("marking")?.as_deref(), Some("Later"));
    Ok(())
}

// --- a first study ----------------------------------------------------------------

#[test]
fn a_study_reads_back_exactly() {
    let dir = Folder::new("first");
    let path = dir.path("bench.nc");
    let rows = [42, 7, LARGE_ROW];
    let speed = [-0.0, 2.5, 3.25];
    let counts = [1, 2, LARGE_ROW];
    // [row, site, station]: 100 row + 10 site + station
    let wall: Vec<f32> = (0..3)
        .flat_map(|r| (0..3).flat_map(move |s| (0..2).map(move |k| (100 * r + 10 * s + k) as f32)))
        .collect();
    {
        let mut s = Study::new().unwrap();
        s.set_text("file_id", Some("bench")).unwrap();
        s.set_revision(1, None).unwrap();
        s.set_text("marking", Some(MARKING)).unwrap();
        s.set_text("title", Some("Probe bench")).unwrap();
        s.set_text("note", Some("replaced")).unwrap();
        s.set_text("note", None).unwrap();
        s.set_rows(&rows).unwrap();
        s.quantity("speed", "m/s").add(&[3], &speed).unwrap();
        s.declare_input("speed", Some("condition"), Some((0.0, 10.0)))
            .unwrap();
        NewStudy::of(&mut s)
            .unwrap()
            .add_quantity(
                "drag",
                &[("units", "N".into()), ("role", "result".into())],
                &vec![1.25, f64::NAN, 1.5].into(),
                &[Reason::Present, Reason::Withheld, Reason::Present],
            )
            .unwrap();
        s.quantity("count", "1").add(&[3], &counts).unwrap();
        s.add_support("face", "m", 2, &[3, 9, 11], &[0.0, 0.0, 1.0, 0.0, 0.0, 1.0])
            .unwrap();
        s.add_label_axis("station", &["inlet", "outlet"]).unwrap();
        s.quantity("wall", "K")
            .on("face")
            .axes(&["station"])
            .add(&[3, 3, 2], &wall)
            .unwrap();
        s.add_coordinate_axis("band", "Hz", &[]).unwrap();
        s.quantity("spectrum", "Pa")
            .axes(&["band"])
            .add::<f64>(&[3, 0], &[])
            .unwrap();
        s.add_constant("area", "m2", 12.5).unwrap();
        s.add_constant("seed", "1", LARGE_ROW).unwrap();
        assert!(published_notice(&s.create(&path).unwrap()));
        assert_ne!(refused(s.create(&path)), ""); // never replaced
    }
    assert_eq!(exchange::identify(&path).unwrap(), Reader::Study);

    let mut opened = exchange::open(&path).unwrap();
    let s: &StudyView = &opened;
    assert_eq!(s.text("marking").unwrap().as_deref(), Some(MARKING));
    assert_eq!(s.text("title").unwrap().as_deref(), Some("Probe bench"));
    assert_eq!(s.text("note").unwrap(), None);
    assert_eq!(s.revision().unwrap(), (Some(1), None));
    assert_eq!(s.rows().unwrap(), rows);
    assert_eq!(s.row_count().unwrap(), 3);
    assert!(s.attribution().unwrap().is_none());
    assert_eq!(
        s.names(Collection::Quantities).unwrap(),
        ["speed", "drag", "count", "wall", "spectrum", "area", "seed"]
    );
    assert_eq!(s.names(Collection::Supports).unwrap(), ["face"]);
    assert_eq!(s.names(Collection::Axes).unwrap(), ["station", "band"]);

    // Exact: the sign of a zero, an int64 above 2^53, a float32.
    let v = s.typed_values::<f64>("speed").unwrap();
    assert_eq!(bits64(&v.values), bits64(&speed));
    assert_eq!(v.shape, [3]);
    assert_eq!(v.n_missing, 0);
    assert_eq!(v.reasons, [Reason::Present; 3]);
    assert_eq!(s.typed_values::<i64>("count").unwrap().values, counts);
    assert_eq!(
        bits32(&s.typed_values::<f32>("wall").unwrap().values),
        bits32(&wall)
    );
    assert_eq!(s.constant::<f64>("area").unwrap(), 12.5);
    assert_eq!(s.constant::<i64>("seed").unwrap(), LARGE_ROW);
    let area = s.describe("area").unwrap();
    assert!(area.dimensions.is_empty() && area.support.is_none());
    // Never read as another type, or a quantity as a constant.
    assert_ne!(refused(s.typed_values::<f32>("speed")), "");
    assert_eq!(refused(s.constant::<f64>("speed")), "error");
    let input = s.input("speed").unwrap().unwrap();
    assert_eq!(
        (input.role.as_str(), input.bounds),
        ("condition", Some((0.0, 10.0)))
    );
    assert_eq!(s.input("drag").unwrap(), None);
    assert!(is_result(s, "drag") && !is_result(s, "speed"));

    let d = s.describe("wall").unwrap();
    assert_eq!(
        (d.dtype, d.units.as_str(), d.support.as_deref()),
        (Dtype::Float32, "K", Some("face"))
    );
    assert_eq!(d.shape(), [3, 3, 2]);
    let dimensions: Vec<(Role, &str)> = d
        .dimensions
        .iter()
        .map(|d| (d.role, d.name.as_str()))
        .collect();
    assert_eq!(
        dimensions,
        [
            (Role::Row, "row"),
            (Role::Site, "face"),
            (Role::Axis, "station")
        ]
    );

    // Rows by ID in the caller's order; spans keep every dimension.
    let spans = [
        Span {
            dimension: "station",
            start: 1,
            count: 1,
        },
        Span {
            dimension: "face",
            start: 2,
            count: 1,
        },
    ];
    let b = s.block::<f32>("wall", &[LARGE_ROW, 42], &spans).unwrap();
    assert_eq!(b.shape, [2, 1, 1]);
    assert_eq!(b.values, [221.0, 21.0]);
    let none = s.block::<f32>("wall", &[], &[]).unwrap();
    assert_eq!(none.shape, [0, 3, 2]);
    assert!(none.values.is_empty());
    assert_ne!(
        refused(s.block::<f32>(
            "wall",
            &[42],
            &[Span {
                dimension: "depth",
                start: 0,
                count: 1
            }]
        )),
        ""
    );
    assert_ne!(refused(s.block::<f32>("wall", &[5], &[])), "");
    // A dimension of extent zero still has its place.
    assert_eq!(s.describe("spectrum").unwrap().shape(), [3, 0]);
    assert_eq!(s.block::<f64>("spectrum", &[7], &[]).unwrap().shape, [1, 0]);

    // A missing value: NaN beside its reason.
    let drag = s.block::<f64>("drag", &[7, 42], &[]).unwrap();
    assert_eq!(drag.n_missing, 1);
    assert!(drag.values[0].is_nan());
    assert_eq!(drag.values[1], 1.25);
    assert_eq!(drag.reasons, [Reason::Withheld, Reason::Present]);

    let face = s.support("face").unwrap();
    assert_eq!((face.units.as_str(), face.dimensions), ("m", 2));
    assert_eq!(face.site_ids, [3, 9, 11]);
    assert_eq!(face.points, [0.0, 0.0, 1.0, 0.0, 0.0, 1.0]);
    assert_eq!(
        s.axis("band").unwrap(),
        Axis::Coordinates {
            units: "Hz".into(),
            coordinates: Vec::new()
        }
    );
    assert_eq!(
        s.axis("station").unwrap(),
        Axis::Labels(vec!["inlet".into(), "outlet".into()])
    );

    // A study read from a file is not changed by a builder.
    assert_eq!(refused(opened.set_text("title", Some("edited"))), "error");
    assert_eq!(
        opened.text("title").unwrap().as_deref(),
        Some("Probe bench")
    );
}

// --- shapes -------------------------------------------------------------------------

// The shape a caller supplies is the plan's, or nothing reaches C; the core
// decides every count and value. A refusal changes nothing.
#[test]
fn values_keep_the_shape_the_core_plans() {
    let mut s = Study::new().unwrap();
    s.set_rows(&[1, 2]).unwrap();
    s.add_support("face", "m", 2, &[3, 9, 11], &[0.0, 0.0, 1.0, 0.0, 0.0, 1.0])
        .unwrap();
    s.add_index_axis("k", 2).unwrap();
    s.add_index_axis("station", 3).unwrap();

    let site = s
        .quantity("w", "K")
        .on("face")
        .axes(&["k"])
        .plan::<f64>()
        .unwrap();
    assert_eq!(site.shape, [2, 3, 2]);
    assert_eq!(site.roles, [Role::Row, Role::Site, Role::Axis]);
    assert_eq!(site.n_values, 12);
    assert_eq!(
        s.quantity("w", "K")
            .axes(&["k"])
            .plan::<i64>()
            .unwrap()
            .shape,
        [2, 2]
    );
    assert_ne!(refused(s.quantity("w", "K").on("probes").plan::<f64>()), "");

    // Rows x stations given transposed, with every value in place for the
    // wrong layout: refused before C, and nothing is added.
    let t = [300.0, 301.0, 302.0, 310.0, 311.0, 312.0];
    let transposed = s
        .quantity("t", "K")
        .axes(&["station"])
        .add(&[3, 2], &t)
        .unwrap_err();
    assert_eq!(transposed.rule(), "");
    assert!(
        transposed
            .message()
            .contains("[2, 3] required for rows, axis"),
        "{}",
        transposed.message()
    );
    assert_eq!(quantities(&s), 0);
    s.quantity("t", "K")
        .axes(&["station"])
        .add(&[2, 3], &t)
        .unwrap();
    assert_eq!(
        s.block::<f64>(
            "t",
            &[2],
            &[Span {
                dimension: "station",
                start: 2,
                count: 1
            }]
        )
        .unwrap()
        .values,
        [312.0]
    );

    // Twelve values in another arrangement of the same count.
    let twelve = [300.0; 12];
    let w = |s: &mut Study, shape: &[usize], values: &[f64], reasons: &[Reason]| {
        refused(
            s.quantity("w", "K")
                .on("face")
                .axes(&["k"])
                .add_with_reasons(shape, values, reasons),
        )
    };
    assert_eq!(w(&mut s, &[2, 2, 3], &twelve, &[]), "error");
    assert_eq!(w(&mut s, &[12], &twelve, &[]), "error");
    // The right shape with the wrong count, or reasons for some values only.
    assert_ne!(w(&mut s, &[2, 3, 2], &[300.0; 11], &[]), "");
    assert_ne!(w(&mut s, &[2, 3, 2], &twelve, &[Reason::Present; 5]), "");
    assert_eq!(quantities(&s), 1);
    assert_eq!(w(&mut s, &[2, 3, 2], &twelve, &[]), "");
    assert_eq!(quantities(&s), 2);

    // A missing value is NaN beside its reason; an int64 is never missing.
    assert_ne!(
        refused(s.quantity("p", "Pa").add(&[2], &[1.0, f64::NAN])),
        ""
    );
    assert_ne!(
        refused(s.quantity("p", "Pa").add_with_reasons(
            &[2],
            &[1.0, 2.0],
            &[Reason::Present, Reason::NotObserved]
        )),
        ""
    );
    assert_eq!(
        refused(s.quantity("n", "1").add_with_reasons(
            &[2],
            &[1i64, 2],
            &[Reason::Present, Reason::Failed]
        )),
        "X12"
    );
    s.quantity("p", "Pa")
        .add_with_reasons(&[2], &[1.0, f64::NAN], &[Reason::Present, Reason::Failed])
        .unwrap();
    let p = s.typed_values::<f64>("p").unwrap();
    assert_eq!(p.n_missing, 1);
    assert_eq!(p.reasons, [Reason::Present, Reason::Failed]);
    assert_eq!(quantities(&s), 3);

    // Strings go to C whole, or not at all.
    assert_eq!(refused(s.add_index_axis("k\0x", 2)), "error");
    assert_eq!(refused(s.set_text("title", Some("a\0b"))), "error");
    assert_eq!(
        refused(s.quantity("q\0", "K").add(&[2], &[1.0, 2.0])),
        "error"
    );
    assert_eq!(
        refused(s.block::<f64>(
            "w",
            &[1],
            &[Span {
                dimension: "k\0",
                start: 0,
                count: 1
            }]
        )),
        "error"
    );
    assert_eq!(refused(s.create("bad\0path")), "error");
    assert_eq!(s.names(Collection::Axes).unwrap().len(), 2);
    assert_eq!(s.text("title").unwrap(), None);
    assert_eq!(quantities(&s), 3);
}

// --- a model contract ----------------------------------------------------------------

// A duct model: wall (float32, three stations) and speed, in that order, give
// heat_flux on three outlet sites and an int64 count of cycles per row.
fn write_contract(path: &str) {
    let mut layout = Study::new().unwrap();
    layout.set_text("marking", Some(MARKING)).unwrap();
    layout
        .add_support(
            "outlet",
            "m",
            2,
            &[81, 14, 62],
            &[0.0, 0.0, 1.0, 0.0, 2.0, 0.0],
        )
        .unwrap();
    layout.add_index_axis("station", 3).unwrap();
    layout
        .quantity("speed", "m/s")
        .add::<f64>(&[0], &[])
        .unwrap();
    layout
        .declare_input("speed", Some("condition"), Some((1.0, 50.0)))
        .unwrap();
    layout
        .quantity("wall", "K")
        .axes(&["station"])
        .add::<f32>(&[0, 3], &[])
        .unwrap();
    layout
        .declare_input("wall", Some("condition"), Some((280.0, 500.0)))
        .unwrap();
    layout
        .quantity("heat_flux", "W m-2")
        .on("outlet")
        .add::<f64>(&[0, 3], &[])
        .unwrap();
    layout
        .quantity("cycles", "1")
        .add::<i64>(&[0], &[])
        .unwrap();
    layout.add_constant("diameter", "m", 0.05).unwrap();

    let mut numbers = Numbers::new().unwrap();
    numbers.set_int("order", 2).unwrap();
    numbers.set_float("scale", 0.5).unwrap();
    numbers.set_bool("damped", false).unwrap();
    numbers.set_string("method", "table").unwrap();
    numbers.set_strings("names", &["mean", "std"]).unwrap();
    numbers.set_strings("no_names", &[]).unwrap();
    numbers.set_null("nothing").unwrap();
    numbers.set_dict("solver").unwrap();
    numbers.set_float("solver/tolerance", 1e-9).unwrap();
    numbers
        .set_array("calibration", &[4], &[0u8, 7, 128, 255])
        .unwrap();
    numbers
        .set_array("weights", &[2, 2], &[1.5, -0.0, 0.0, 2.5])
        .unwrap();
    let data: &NumbersView = &numbers;
    let cooling = Operation {
        numbers: Some(data),
        repr: Some("a table in station order".into()),
        ..Operation::new(
            "cooling",
            "duct.table/1",
            &["wall", "speed"],
            &[("heat_flux", "flux"), ("cycles", "n")],
        )
    };

    let partial = Operation {
        results: vec![("heat_flux".into(), "flux".into())],
        ..cooling.clone()
    };
    assert_eq!(
        refused(layout.create_contract("duct-model", 2, None, &[partial], path)),
        "M6"
    );
    let unnamed = Operation {
        type_: "duct\0table".into(),
        ..cooling.clone()
    };
    assert_eq!(
        refused(layout.create_contract("duct-model", 2, None, &[unnamed], path)),
        "error"
    );
    assert!(!Path::new(path).exists());
    assert!(published_notice(
        &layout
            .create_contract("duct-model", 2, None, &[cooling], path)
            .unwrap()
    ));
}

// Rows 40, 41 and 42; row 41 misses its speed, and the query declares no
// input roles.
fn query(speed_units: &str) -> Study {
    let mut q = Study::new().unwrap();
    q.set_text("file_id", Some("duct-runs")).unwrap();
    q.set_revision(5, None).unwrap();
    q.set_text("marking", Some(MARKING)).unwrap();
    q.set_rows(&[40, 41, 42]).unwrap();
    q.add_index_axis("station", 3).unwrap();
    q.quantity("speed", speed_units)
        .add_with_reasons(
            &[3],
            &[2.0, f64::NAN, 3.0],
            &[Reason::Present, Reason::NotObserved, Reason::Present],
        )
        .unwrap();
    let wall = [
        300.0f32, 301.0, 302.0, 303.0, 304.0, 305.0, 306.0, 307.0, 308.0,
    ];
    q.quantity("wall", "K")
        .axes(&["station"])
        .add(&[3, 3], &wall)
        .unwrap();
    q
}

#[test]
fn a_contract_is_inspected_without_running_anything() {
    let dir = Folder::new("contract");
    let (model_path, query_path) = (dir.path("model.nc"), dir.path("query.nc"));
    write_contract(&model_path);
    query("m/s").create(&query_path).unwrap();
    assert_eq!(exchange::identify(&model_path).unwrap(), Reader::Contract);
    assert_ne!(refused(exchange::open(&model_path)), "");
    assert_ne!(refused(exchange::open_contract(&query_path)), "");

    let model = exchange::open_contract(&model_path).unwrap();
    assert_eq!(
        model.identity(),
        Identity {
            file_id: "duct-model".into(),
            revision: 2
        }
    );
    assert_eq!(model.parent_revision(), None);
    let ops = model.operations();
    assert_eq!(ops.len(), 1);
    let op = &ops[0];
    assert_eq!(
        (op.name.as_str(), op.type_.as_str()),
        ("cooling", "duct.table/1")
    );
    assert_eq!(op.repr.as_deref(), Some("a table in station order"));
    assert_eq!(op.inputs, ["wall", "speed"]); // the operation's order
    let results: Vec<(&str, &str)> = op
        .results
        .iter()
        .map(|(r, k)| (r.as_str(), k.as_str()))
        .collect();
    assert_eq!(results, [("cycles", "n"), ("heat_flux", "flux")]); // in name order

    // Typed numbers, each read as what it is.
    let numbers = op.numbers.unwrap();
    assert_eq!(numbers.keys("").unwrap().len(), 10);
    assert_eq!(numbers.get_int("order").unwrap(), 2);
    assert_eq!(numbers.get_float("scale").unwrap(), 0.5);
    assert!(!numbers.get_bool("damped").unwrap());
    assert_eq!(numbers.get_string("method").unwrap(), "table");
    assert_eq!(numbers.get_strings("names").unwrap(), ["mean", "std"]);
    assert!(numbers.get_strings("no_names").unwrap().is_empty());
    assert!(numbers.is_null("nothing") && !numbers.is_null("names"));
    assert_eq!(numbers.get_float("solver/tolerance").unwrap(), 1e-9);
    let bytes = numbers.get_array::<u8>("calibration").unwrap();
    assert_eq!(bytes.shape, [4]);
    assert_eq!(bytes.values, [0, 7, 128, 255]);
    let weights = numbers.get_array::<f64>("weights").unwrap();
    assert_eq!(weights.shape, [2, 2]);
    assert!(weights.values[1].is_sign_negative());
    assert_eq!(weights[[1, 1]], 2.5);
    assert_eq!(refused(numbers.get_array::<i64>("weights")), "error");
    assert_eq!(refused(numbers.get_int("scale")), "error");
    assert_eq!(refused(numbers.get_string("solver")), "error");

    let layout = model.layout();
    assert_eq!(layout.row_count().unwrap(), 0);
    assert_eq!(layout.text("marking").unwrap().as_deref(), Some(MARKING));
    let wall = layout.describe("wall").unwrap();
    assert_eq!((wall.dtype, wall.shape()), (Dtype::Float32, vec![0, 3]));
    let input = layout.input("wall").unwrap().unwrap();
    assert_eq!(
        (input.role.as_str(), input.bounds),
        ("condition", Some((280.0, 500.0)))
    );
    assert_eq!(layout.input("heat_flux").unwrap(), None);
    assert_eq!(layout.support("outlet").unwrap().site_ids, [81, 14, 62]);
    assert_eq!(layout.constant::<f64>("diameter").unwrap(), 0.05);
    // The C view, for what this module does not cover.
    assert_eq!(model.view().n_operations, 1);
    assert_eq!(model.view().layout, layout.handle());

    let copy = dir.path("copy.nc");
    assert!(published_notice(&model.copy(&copy).unwrap()));
    assert_eq!(
        exchange::open_contract(&copy).unwrap().identity().file_id,
        "duct-model"
    );
    assert_ne!(refused(model.copy(&copy)), "");
}

#[test]
fn a_request_outlives_its_sources_and_answers_are_checked() {
    let dir = Folder::new("request");
    let (model_path, query_path, path) = (
        dir.path("model.nc"),
        dir.path("query.nc"),
        dir.path("prediction.nc"),
    );
    write_contract(&model_path);
    query("m/s").create(&query_path).unwrap();

    // Both sources are closed before the request is answered.
    let (mut request, outlet) = {
        let model = exchange::open_contract(&model_path).unwrap();
        let query_file = exchange::open(&query_path).unwrap();
        assert_eq!(
            refused(model.prepare_request(&query_file, &[41], "duct-flux", 1)),
            "P8"
        );
        assert_eq!(
            refused(model.prepare_request(&query_file, &[], "duct-flux", 1)),
            "P3"
        );
        assert_eq!(
            refused(model.prepare_request(&query_file, &[42, 42], "duct-flux", 1)),
            "P3"
        );
        assert_eq!(
            refused(model.prepare_request(&query_file, &[42], "duct-runs", 1)),
            "P5"
        );
        // Units are never converted.
        assert_eq!(
            refused(model.prepare_request(&query("km/h"), &[42], "duct-flux", 1)),
            "P2"
        );
        let outlet = model.layout().support("outlet").unwrap().site_ids;
        (
            model
                .prepare_request(&query_file, &[42, 40], "duct-flux", 1)
                .unwrap(),
            outlet,
        )
    };
    request.set_text("source", Some("Duct solver 3")).unwrap();
    request
        .set_notes(&BTreeMap::from([("iterations".into(), Note::Int64(12))]))
        .unwrap();
    assert_eq!(request.rows(), [42, 40]);
    assert_eq!(
        request.model(),
        Identity {
            file_id: "duct-model".into(),
            revision: 2
        }
    );
    assert_eq!(
        request.query(),
        Identity {
            file_id: "duct-runs".into(),
            revision: 5
        }
    );
    assert_eq!(
        request.result(),
        Identity {
            file_id: "duct-flux".into(),
            revision: 1
        }
    );

    // The selected inputs, in the request's order, without identity.
    let inputs = request.inputs();
    assert_eq!(inputs.text("file_id").unwrap(), None);
    assert_eq!(inputs.rows().unwrap(), request.rows());
    assert_eq!(
        inputs.typed_values::<f64>("speed").unwrap().values,
        [3.0, 2.0]
    );
    assert_eq!(
        inputs.typed_values::<f32>("wall").unwrap().values,
        [306.0, 307.0, 308.0, 300.0, 301.0, 302.0]
    );
    assert_eq!(inputs.constant::<f64>("diameter").unwrap(), 0.05);

    let row = Dimension {
        role: Role::Row,
        name: "row".into(),
        extent: 2,
    };
    let sites = Dimension {
        role: Role::Site,
        name: "outlet".into(),
        extent: 3,
    };
    let expected = request.expected().unwrap();
    assert_eq!(expected.len(), 2);
    let heat_flux = expected.iter().find(|x| x.result == "heat_flux").unwrap();
    assert_eq!(
        (
            heat_flux.units.as_str(),
            heat_flux.dtype,
            heat_flux.n_values
        ),
        ("W m-2", Dtype::Float64, 6)
    );
    assert_eq!(heat_flux.dimensions, [row.clone(), sites.clone()]);
    assert_eq!(heat_flux.entities, outlet);
    let cycles = expected.iter().find(|x| x.result == "cycles").unwrap();
    assert_eq!((cycles.dtype, cycles.shape()), (Dtype::Int64, vec![2]));
    assert!(cycles.entities.is_empty());

    // The application's answers, each declaring its own shape and order.
    let flux = [1.0, 2.0, 3.0, 4.0, 5.0, 6.0];
    let counts = [3i64, 4];
    let (flux_dimensions, count_dimensions) = ([row.clone(), sites.clone()], [row.clone()]);
    let heat = Answer {
        result: "heat_flux",
        units: "W m-2",
        dimensions: &flux_dimensions,
        entities: &outlet,
        values: (&flux[..]).into(),
    };
    let count = Answer {
        result: "cycles",
        units: "1",
        dimensions: &count_dimensions,
        entities: &[],
        values: (&counts[..]).into(),
    };
    // A refusal publishes nothing and leaves the request to answer again.
    let publish = |rows: &[i64], answers: &[Answer<'_>]| {
        let rule = refused(request.publish(rows, answers, &path));
        assert!(
            rule.is_empty() || !Path::new(&path).exists(),
            "{rule} left a file"
        );
        rule
    };
    let given = request.rows();
    assert_eq!(publish(&[40, 42], &[heat, count]), "P9");
    assert_eq!(publish(given, &[heat]), "P9");
    let reordered = [62, 14, 81];
    assert_eq!(
        publish(
            given,
            &[
                Answer {
                    entities: &reordered,
                    ..heat
                },
                count
            ]
        ),
        "P9"
    );
    let as_axis = [
        row.clone(),
        Dimension {
            role: Role::Axis,
            ..sites.clone()
        },
    ];
    assert_eq!(
        publish(
            given,
            &[
                Answer {
                    dimensions: &as_axis,
                    ..heat
                },
                count
            ]
        ),
        "P9"
    );
    let swapped = [
        Dimension {
            extent: 3,
            ..row.clone()
        },
        Dimension {
            extent: 2,
            ..sites.clone()
        },
    ];
    assert_eq!(
        publish(
            given,
            &[
                Answer {
                    dimensions: &swapped,
                    ..heat
                },
                count
            ]
        ),
        "P9"
    );
    let five = [1.0f64; 5];
    assert_eq!(
        publish(
            given,
            &[
                Answer {
                    values: (&five[..]).into(),
                    ..heat
                },
                count
            ]
        ),
        "P9"
    );
    let single = [1.0f32; 6];
    assert_eq!(
        publish(
            given,
            &[
                Answer {
                    values: (&single[..]).into(),
                    ..heat
                },
                count
            ]
        ),
        "P9"
    );
    assert_eq!(
        publish(
            given,
            &[
                Answer {
                    units: "W/m2",
                    ..heat
                },
                count
            ]
        ),
        "P9"
    );
    let mut gap = flux;
    gap[4] = f64::NAN;
    assert_eq!(
        publish(
            given,
            &[
                Answer {
                    values: (&gap[..]).into(),
                    ..heat
                },
                count
            ]
        ),
        "P6"
    );
    assert_eq!(
        publish(
            given,
            &[
                Answer {
                    result: "heat\0flux",
                    ..heat
                },
                count
            ]
        ),
        "error"
    );

    // Corrected, the same request publishes, once.
    assert_eq!(publish(given, &[count, heat]), "");
    let original = std::fs::read(&path).unwrap();
    assert_ne!(refused(request.publish(given, &[heat, count], &path)), "");
    assert_eq!(std::fs::read(&path).unwrap(), original);

    // The prediction reads back as answered.
    let mut prediction = exchange::open(&path).unwrap();
    assert_eq!(prediction.rows().unwrap(), [42, 40]);
    assert_eq!(prediction.text("source").unwrap().unwrap(), "Duct solver 3");
    assert_eq!(prediction.notes().unwrap()["iterations"], Note::Int64(12));
    assert!(is_result(&prediction, "heat_flux"));
    assert_eq!(
        prediction.text("file_id").unwrap().as_deref(),
        Some("duct-flux")
    );
    let read = prediction.typed_values::<f64>("heat_flux").unwrap();
    assert_eq!(read.shape, [2, 3]);
    assert_eq!(read.values, flux);
    assert_eq!(
        prediction.typed_values::<i64>("cycles").unwrap().values,
        counts
    );
    let claim = prediction.attribution().unwrap().unwrap();
    assert_eq!(
        claim.model,
        Identity {
            file_id: "duct-model".into(),
            revision: 2
        }
    );
    assert_eq!(
        claim.query,
        Identity {
            file_id: "duct-runs".into(),
            revision: 5
        }
    );
    assert_eq!(claim.operations.len(), 1);
    let op = &claim.operations[0];
    assert_eq!(
        (op.name.as_str(), op.type_.as_str()),
        ("cooling", "duct.table/1")
    );
    assert!(op.repr.is_none() && op.numbers.is_none());
    assert_eq!(op.inputs, ["wall", "speed"]);
    assert_eq!(op.results.len(), 2);
    assert_eq!(refused(prediction.set_text("title", Some("edited"))), "P7");
}

// --- cells and row labels -------------------------------------------------------------

// A plate of four sites and two triangles, stored as cell 7 then cell 3.
const PLATE_SITES: [i64; 4] = [10, 11, 12, 13];
const PLATE_POINTS: [f64; 8] = [0.0, 0.0, 1.0, 0.0, 1.0, 1.0, 0.0, 1.0];
const TRIANGLE: u8 = 5; // VTK_TRIANGLE
const SOLVERS: [&str; 3] = ["implicit", "explicit", "spare"];

fn plate_cells() -> Cells {
    Cells {
        ids: vec![7, 3],
        types: vec![TRIANGLE; 2],
        offsets: vec![0, 3, 6],
        node_ids: vec![10, 11, 12, 10, 12, 13],
    }
}

fn add_plate(s: &mut Study, cells: &Cells) {
    s.add_support("plate", "m", 2, &PLATE_SITES, &PLATE_POINTS)
        .unwrap();
    s.set_cells(
        "plate",
        &cells.ids,
        &cells.types,
        &cells.offsets,
        &cells.node_ids,
    )
    .unwrap();
}

#[test]
fn cells_and_row_labels_read_back_exactly() {
    let dir = Folder::new("cells");
    let path = dir.path("plate.nc");
    // [row, cell, station]: 100 row + 10 cell + station
    let heat: Vec<f32> = (0..3)
        .flat_map(|r| (0..2).flat_map(move |c| (0..2).map(move |k| (100 * r + 10 * c + k) as f32)))
        .collect();
    {
        let mut s = Study::new().unwrap();
        s.set_text("marking", Some(MARKING)).unwrap();
        s.set_rows(&[42, 7, LARGE_ROW]).unwrap();
        add_plate(&mut s, &plate_cells());
        // Cells are set once; a refused set leaves them as they were.
        assert_ne!(
            refused(s.set_cells("plate", &[1], &[TRIANGLE], &[0, 3], &[10, 11, 12])),
            ""
        );
        // The plate's counts and cell lengths with other IDs.
        s.add_support("shell", "m", 2, &[20, 21, 22, 23], &PLATE_POINTS)
            .unwrap();
        s.set_cells(
            "shell",
            &[1, 2],
            &[TRIANGLE; 2],
            &[0, 3, 6],
            &[20, 21, 22, 20, 22, 23],
        )
        .unwrap();
        s.add_support("probes", "m", 2, &[1], &[0.5, 0.5]).unwrap();
        s.add_index_axis("station", 2).unwrap();

        let plan = s
            .quantity("heat", "W")
            .on_cells("plate")
            .axes(&["station"])
            .plan::<f32>()
            .unwrap();
        assert_eq!(plan.roles, [Role::Row, Role::Cell, Role::Axis]);
        assert_eq!(plan.shape, [3, 2, 2]);
        // The shape of a field on the plate's sites is refused before C.
        assert_eq!(
            refused(
                s.quantity("heat", "W")
                    .on_cells("plate")
                    .axes(&["station"])
                    .add(&[3, 4, 2], &[0.0f32; 24])
            ),
            "error"
        );
        // A point set has no cells.
        assert_ne!(
            refused(s.quantity("heat", "W").on_cells("probes").plan::<f32>()),
            ""
        );
        s.quantity("heat", "W")
            .on_cells("plate")
            .axes(&["station"])
            .add(&[3, 2, 2], &heat)
            .unwrap();

        s.add_row_label("solver", "categorical", &SOLVERS, &[1i64, 0, 1])
            .unwrap();
        s.add_row_label("fold", "split", &["train", "test"], &[0i32, 1, 0])
            .unwrap();
        // One code per row, each in the dictionary; a refusal adds nothing.
        assert_eq!(
            refused(s.add_row_label("mode", "categorical", &["a", "b"], &[0i32, 1])),
            "X5"
        );
        assert_eq!(
            refused(s.add_row_label("mode", "categorical", &["a", "b"], &[0i32, 1, 2])),
            "X7"
        );
        assert_eq!(s.names(Collection::RowLabels).unwrap().len(), 2);
        assert!(published_notice(&s.create(&path).unwrap()));
    }

    let s = exchange::open(&path).unwrap();
    assert_eq!(s.cells("plate").unwrap(), Some(plate_cells()));
    assert_eq!(s.cells("probes").unwrap(), None);
    let d = s.describe("heat").unwrap();
    assert_eq!(
        (d.dtype, d.support.as_deref(), d.shape()),
        (Dtype::Float32, Some("plate"), vec![3, 2, 2])
    );
    assert_eq!(
        d.dimensions[1],
        Dimension {
            role: Role::Cell,
            name: "plate".into(),
            extent: 2
        }
    );

    // Rows by ID in the caller's order; a span naming the support selects
    // cells by position.
    let b = s
        .cell_block::<f32>(
            "heat",
            "plate",
            &[LARGE_ROW, 42],
            &[Span {
                dimension: "plate",
                start: 1,
                count: 1,
            }],
        )
        .unwrap();
    assert_eq!(b.shape, [2, 1, 2]);
    assert_eq!(b.values, [210.0, 211.0, 10.0, 11.0]);
    let all = s
        .cell_block::<f32>("heat", "plate", &s.rows().unwrap(), &[])
        .unwrap();
    assert_eq!(bits32(&all.values), bits32(&heat));
    // A cell field is read on its own support and in its own type, never
    // as sites or on another support of the same counts.
    assert_ne!(
        refused(s.cell_block::<f32>("heat", "shell", &[42], &[])),
        ""
    );
    assert_ne!(refused(s.block::<f32>("heat", &[42], &[])), "");
    assert_ne!(
        refused(s.cell_block::<f64>("heat", "plate", &[42], &[])),
        ""
    );

    // Codes keep their width and the rows' order; the dictionary keeps its
    // unused entry.
    assert_eq!(s.names(Collection::RowLabels).unwrap(), ["solver", "fold"]);
    assert_eq!(
        s.row_label("solver").unwrap(),
        RowLabel {
            role: "categorical".into(),
            categories: SOLVERS.map(String::from).to_vec(),
            codes: Codes::Int64(vec![1, 0, 1]),
        }
    );
    assert_eq!(
        s.row_label("fold").unwrap().codes,
        Codes::Int32(vec![0, 1, 0])
    );
    assert_ne!(refused(s.row_label("heat")), "");
}

// A plate model: the solver, a categorical label of int64 codes, and the
// load on each cell, in that order, give the float32 stress on each cell.
fn write_plate_contract(path: &str) {
    let mut layout = Study::new().unwrap();
    layout.set_text("marking", Some(MARKING)).unwrap();
    add_plate(&mut layout, &plate_cells());
    layout
        .add_row_label("solver", "categorical", &SOLVERS, &[0i64; 0])
        .unwrap();
    layout
        .quantity("load", "N")
        .on_cells("plate")
        .add::<f64>(&[0, 2], &[])
        .unwrap();
    layout
        .quantity("stress", "Pa")
        .on_cells("plate")
        .add::<f32>(&[0, 2], &[])
        .unwrap();
    let solve = Operation::new(
        "solve",
        "plate.fem/1",
        &["solver", "load"],
        &[("stress", "s")],
    );
    assert!(published_notice(
        &layout
            .create_contract("plate-model", 1, None, &[solve], path)
            .unwrap()
    ));
}

// Rows 5, 6 and 7 on the plate with `cells`, the solver in the codes given.
fn plate_query<C: Code>(cells: &Cells, solver: &[C]) -> Study {
    let mut q = Study::new().unwrap();
    q.set_text("file_id", Some("plate-runs")).unwrap();
    q.set_revision(1, None).unwrap();
    q.set_text("marking", Some(MARKING)).unwrap();
    q.set_rows(&[5, 6, 7]).unwrap();
    add_plate(&mut q, cells);
    q.add_row_label("solver", "categorical", &SOLVERS, solver)
        .unwrap();
    q.add_row_label("fold", "split", &["train", "test"], &[0i32, 1, 0])
        .unwrap();
    // [row, cell]: 10 row + cell
    q.quantity("load", "N")
        .on_cells("plate")
        .add(&[3, 2], &[51.0, 52.0, 61.0, 62.0, 71.0, 72.0])
        .unwrap();
    q
}

#[test]
fn a_request_carries_cells_and_categories() {
    let dir = Folder::new("plate");
    let (model_path, query_path, path) = (
        dir.path("model.nc"),
        dir.path("query.nc"),
        dir.path("prediction.nc"),
    );
    write_plate_contract(&model_path);
    plate_query(&plate_cells(), &[1i64, 0, 0])
        .create(&query_path)
        .unwrap();

    let model = exchange::open_contract(&model_path).unwrap();
    let layout = model.layout();
    assert_eq!(layout.cells("plate").unwrap(), Some(plate_cells()));
    assert_eq!(
        layout.row_label("solver").unwrap(),
        RowLabel {
            role: "categorical".into(),
            categories: SOLVERS.map(String::from).to_vec(),
            codes: Codes::Int64(Vec::new()),
        }
    );
    assert_eq!(model.operations()[0].inputs, ["solver", "load"]);

    // Categories are matched by name, whatever the width of their codes; cells
    // exactly, never by their count.
    model
        .prepare_request(&plate_query(&plate_cells(), &[1i32, 0, 0]), &[7], "plate-stress", 1)
        .unwrap();
    let renumbered = Cells {
        ids: vec![7, 4],
        ..plate_cells()
    };
    assert_eq!(
        refused(model.prepare_request(
            &plate_query(&renumbered, &[1i64, 0, 0]),
            &[7],
            "plate-stress",
            1
        )),
        "P2"
    );
    let query_file = exchange::open(&query_path).unwrap();
    let request = model
        .prepare_request(&query_file, &[7, 5], "plate-stress", 1)
        .unwrap();

    // The selected inputs in the request's order; the split is no input.
    let inputs = request.inputs();
    assert_eq!(inputs.rows().unwrap(), [7, 5]);
    assert_eq!(inputs.names(Collection::RowLabels).unwrap(), ["solver"]);
    assert_eq!(
        inputs.row_label("solver").unwrap().codes,
        Codes::Int64(vec![0, 1])
    );
    assert_eq!(inputs.cells("plate").unwrap(), Some(plate_cells()));
    assert_eq!(
        inputs
            .cell_block::<f64>("load", "plate", request.rows(), &[])
            .unwrap()
            .values,
        [71.0, 72.0, 51.0, 52.0]
    );
    assert_ne!(refused(inputs.block::<f64>("load", &[7], &[])), "");

    let row = Dimension {
        role: Role::Row,
        name: "row".into(),
        extent: 2,
    };
    let cell = Dimension {
        role: Role::Cell,
        name: "plate".into(),
        extent: 2,
    };
    let expected = request.expected().unwrap();
    assert_eq!(expected.len(), 1);
    assert_eq!(
        (expected[0].result.as_str(), expected[0].dtype),
        ("stress", Dtype::Float32)
    );
    assert_eq!(expected[0].dimensions, [row.clone(), cell.clone()]);
    assert_eq!(expected[0].entities, [7, 3]); // cell IDs in stored order

    let stress = [710.0f32, 730.0, 510.0, 530.0];
    let dimensions = [row.clone(), cell.clone()];
    let answer = Answer {
        result: "stress",
        units: "Pa",
        dimensions: &dimensions,
        entities: &[7, 3],
        values: (&stress[..]).into(),
    };
    // The same counts as sites, or the cell IDs in another order.
    let as_sites = [
        row.clone(),
        Dimension {
            role: Role::Site,
            ..cell.clone()
        },
    ];
    let given = request.rows();
    assert_eq!(
        refused(request.publish(
            given,
            &[Answer {
                dimensions: &as_sites,
                ..answer
            }],
            &path
        )),
        "P9"
    );
    assert_eq!(
        refused(request.publish(
            given,
            &[Answer {
                entities: &[3, 7],
                ..answer
            }],
            &path
        )),
        "P9"
    );
    assert!(!Path::new(&path).exists());
    assert!(published_notice(
        &request.publish(given, &[answer], &path).unwrap()
    ));

    let prediction = exchange::open(&path).unwrap();
    let read = prediction
        .cell_block::<f32>("stress", "plate", &[5, 7], &[])
        .unwrap();
    assert_eq!(read.shape, [2, 2]);
    assert_eq!(read.values, [510.0, 530.0, 710.0, 730.0]);
    assert_eq!(
        prediction.row_label("solver").unwrap().codes,
        Codes::Int64(vec![0, 1])
    );
    assert_eq!(prediction.cells("plate").unwrap(), Some(plate_cells()));
}

// --- moving and changing geometry ------------------------------------------------------

const LINE: u8 = 3; // VTK_LINE
const VERTEX: u8 = 1; // VTK_VERTEX
const SHAPES: [&str; 2] = ["straight", "bent"];
const PIPE_SELECTORS: [i64; 3] = [1, 0, 1];

// A beam of four sites in three coordinates at two instances; rows take
// catalog positions 0, 1, 0, whose IDs 1, 0, 1 are their codes in "shape".
// Position i, site j, coordinate d: 100 i + 10 j + d.
fn beam() -> MovingSupport {
    MovingSupport {
        units: "m".into(),
        shape: vec![2, 4, 3],
        instance_ids: vec![1, 0],
        site_ids: vec![10, 15, 20, LARGE_ROW],
        points: (0..24)
            .map(|n| f64::from(100 * (n / 12) + 10 * (n / 3 % 4) + n % 3))
            .collect(),
        selectors: vec![0, 1, 0],
        group: Some("shape".into()),
    }
}

// A pipe of instance LARGE_ROW (sites 1, 2) and instance 4 (sites 1, 2, 3);
// rows LARGE_ROW, 3 and 8 take positions 1, 0, 1: 3 + 2 + 3 sampled sites.
fn pipe() -> Catalog {
    Catalog {
        units: "m".into(),
        dimensions: 1,
        instance_ids: vec![LARGE_ROW, 4],
        geometry: vec![0, 2, 5],
        site_ids: vec![1, 2, 1, 2, 3],
        points: vec![0.0, 2.0, 0.0, 1.0, 2.0],
        group: None,
    }
}

// Instance LARGE_ROW owns one line, instance 4 two: 2 + 1 + 2 sampled cells.
// Cell 4 recurs, local to each instance.
fn pipe_cells() -> ChangingCells {
    ChangingCells {
        cells: Cells {
            ids: vec![4, 4, 9],
            types: vec![LINE; 3],
            offsets: vec![0, 2, 4, 6],
            node_ids: vec![1, 2, 1, 2, 2, 3],
        },
        instance_offsets: vec![0, 1, 3],
    }
}

// Probes of one site in two coordinates, the one instance every row takes.
fn probes() -> Catalog {
    Catalog {
        units: "m".into(),
        dimensions: 2,
        instance_ids: vec![0],
        geometry: vec![0, 1],
        site_ids: vec![LARGE_ROW],
        points: vec![0.5, 0.25],
        group: None,
    }
}

fn supports(s: &StudyView) -> usize {
    s.names(Collection::Supports).unwrap().len()
}

// No two extents a transposition could swap are equal, instances are reused,
// rows are read in other orders, and IDs above 2^53 stay exact.
#[test]
fn moving_and_changing_geometry_reads_back_exactly() {
    let dir = Folder::new("geometry");
    let path = dir.path("geometry.nc");
    let rows = [LARGE_ROW, 3, 8];
    // row r, site j: 300 + 10 r + j
    let temperature: Vec<f64> = (0..3)
        .flat_map(|r| (0..4).map(move |j| f64::from(300 + 10 * r + j)))
        .collect();
    // sample n, station k: 10 n + k
    let t_pipe: Vec<f32> = (0..8)
        .flat_map(|n| (0..2).map(move |k| (10 * n + k) as f32))
        .collect();
    let stress = [1.5f32, 2.5, 3.5, 4.5, 5.5, 6.5];
    let pressure = [108.0, 103.0, f64::NAN, 114.0, 106.0];
    {
        let mut s = Study::new().unwrap();
        s.set_text("marking", Some(MARKING)).unwrap();
        s.set_rows(&rows).unwrap();
        s.add_row_label("shape", "group", &SHAPES, &[1i64, 0, 1])
            .unwrap();
        s.add_index_axis("k", 2).unwrap();
        s.add_coordinate_axis("band", "Hz", &[]).unwrap();

        // This module holds the points' arrangement; the core, their count.
        let add_beam = |s: &mut Study, shape: &[usize], points: &[f64]| {
            let moved = MovingSupport {
                shape: shape.to_vec(),
                points: points.to_vec(),
                ..beam()
            };
            refused(s.add_moving_support("beam", &moved))
        };
        let points = beam().points;
        assert_eq!(add_beam(&mut s, &[4, 2, 3], &points), "error");
        assert_eq!(add_beam(&mut s, &[2, 12], &points), "error");
        assert_ne!(add_beam(&mut s, &[2, 4, 2], &points), "");
        assert_ne!(add_beam(&mut s, &[2, 4, 3], &points[1..]), "");
        assert_eq!(supports(&s), 0);
        s.add_moving_support("beam", &beam()).unwrap();
        assert_eq!(s.cells("beam").unwrap(), None);
        s.set_cells(
            "beam",
            &[5, LARGE_ROW],
            &[LINE, VERTEX],
            &[0, 2, 3],
            &[20, 10, LARGE_ROW],
        )
        .unwrap();

        let add_pipe = |s: &mut Study, catalog: &Catalog, selectors: &[i64]| {
            refused(s.add_changing_support("pipe", catalog, selectors))
        };
        let short = Catalog {
            geometry: vec![0, 5],
            ..pipe()
        };
        assert_ne!(add_pipe(&mut s, &short, &PIPE_SELECTORS), "");
        let few = Catalog {
            points: vec![0.0, 2.0, 0.0, 1.0],
            ..pipe()
        };
        assert_ne!(add_pipe(&mut s, &few, &PIPE_SELECTORS), "");
        assert_ne!(add_pipe(&mut s, &pipe(), &PIPE_SELECTORS[..2]), "");
        assert_eq!(supports(&s), 1);
        s.add_changing_support("pipe", &pipe(), &PIPE_SELECTORS)
            .unwrap();
        let set_pipe_cells = |s: &mut Study, bounds: &[i64], types: &[u8]| {
            let c = pipe_cells().cells;
            refused(s.set_changing_cells("pipe", bounds, &c.ids, types, &c.offsets, &c.node_ids))
        };
        assert_ne!(set_pipe_cells(&mut s, &[0, 3], &[LINE; 3]), "");
        assert_ne!(set_pipe_cells(&mut s, &[0, 1, 3], &[LINE; 2]), "");
        assert_ne!(
            refused(s.set_cells("pipe", &[4], &[LINE], &[0, 2], &[1, 2])),
            ""
        );
        assert_eq!(s.changing_cells("pipe").unwrap(), None);
        assert_eq!(set_pipe_cells(&mut s, &[0, 1, 3], &[LINE; 3]), "");
        s.add_changing_support("probes", &probes(), &[0, 0, 0])
            .unwrap();

        // Packed values have no row dimension: samples or cell samples, then
        // axes.
        let cell_samples = s
            .quantity("pressure", "kPa")
            .on_cells("pipe")
            .plan::<f64>()
            .unwrap();
        assert_eq!(cell_samples.roles, [Role::CellSample]);
        assert_eq!(cell_samples.shape, [5]);
        let samples = s
            .quantity("T_pipe", "K")
            .on("pipe")
            .axes(&["k"])
            .plan::<f32>()
            .unwrap();
        assert_eq!(samples.roles, [Role::Sample, Role::Axis]);
        assert_eq!(samples.shape, [8, 2]);
        let t = |s: &mut Study, shape: &[usize], values: &[f32]| {
            refused(
                s.quantity("T_pipe", "K")
                    .on("pipe")
                    .axes(&["k"])
                    .add(shape, values),
            )
        };
        assert_eq!(t(&mut s, &[2, 8], &t_pipe), "error");
        assert_ne!(t(&mut s, &[8, 2], &t_pipe[1..]), "");
        assert_eq!(
            refused(
                s.quantity("pressure", "kPa")
                    .on_cells("pipe")
                    .add(&[8], &[1.0f64; 8])
            ),
            "error"
        );
        assert_ne!(
            refused(
                s.quantity("pressure", "kPa")
                    .on_cells("pipe")
                    .add(&[5], &pressure)
            ),
            ""
        );
        assert_eq!(
            refused(
                s.quantity("temperature", "K")
                    .on("beam")
                    .add(&[4, 3], &temperature)
            ),
            "error"
        );
        assert_eq!(
            refused(
                s.quantity("stress", "Pa")
                    .on_cells("beam")
                    .add(&[2, 3], &stress)
            ),
            "error"
        );
        assert_eq!(quantities(&s), 0);
        s.quantity("temperature", "K")
            .on("beam")
            .add(&[3, 4], &temperature)
            .unwrap();
        s.quantity("stress", "Pa")
            .on_cells("beam")
            .add(&[3, 2], &stress)
            .unwrap();
        assert_eq!(t(&mut s, &[8, 2], &t_pipe), "");
        let failed = [
            Reason::Present,
            Reason::Present,
            Reason::Failed,
            Reason::Present,
            Reason::Present,
        ];
        s.quantity("pressure", "kPa")
            .on_cells("pipe")
            .add_with_reasons(&[5], &pressure, &failed)
            .unwrap();
        s.quantity("silent", "Pa")
            .on("pipe")
            .axes(&["band"])
            .add::<f64>(&[8, 0], &[])
            .unwrap();
        assert!(published_notice(&s.create(&path).unwrap()));
    }

    let s = exchange::open(&path).unwrap();
    assert_eq!(
        s.support_info("beam").unwrap(),
        SupportInfo {
            kind: SupportKind::Moving,
            units: "m".into(),
            dimensions: 3,
            n_instances: 2,
            n_sites: 4,
            n_samples: 0
        }
    );
    assert_eq!(
        s.support_info("pipe").unwrap(),
        SupportInfo {
            kind: SupportKind::Changing,
            units: "m".into(),
            dimensions: 1,
            n_instances: 2,
            n_sites: 5,
            n_samples: 8
        }
    );

    let beam_read = s.moving_support("beam").unwrap();
    assert_eq!(bits64(&beam_read.points), bits64(&beam().points));
    assert_eq!(beam_read, beam());
    assert_eq!(s.catalog("pipe").unwrap(), pipe());
    assert_eq!(s.catalog("probes").unwrap(), probes());
    // Each kind has its own reader.
    assert_ne!(refused(s.moving_support("pipe")), "");
    assert_ne!(refused(s.catalog("beam")), "");
    assert_ne!(refused(s.support("beam")), "");
    assert_ne!(refused(s.support("pipe")), "");

    // The geometry of rows in the caller's order, with or without a field.
    let picked = s.selection("pipe", &[3, 8]).unwrap();
    assert_eq!(
        picked,
        Selection {
            instance_ids: vec![LARGE_ROW, 4],
            row_offsets: vec![0, 2, 5]
        }
    );
    assert_eq!(
        s.selection("pipe", &[8, 3]).unwrap(),
        Selection {
            instance_ids: vec![4, LARGE_ROW],
            row_offsets: vec![0, 3, 5]
        }
    );
    assert_eq!(
        s.selection("probes", &rows).unwrap(),
        Selection {
            instance_ids: vec![0; 3],
            row_offsets: vec![0, 1, 2, 3]
        }
    );
    assert_eq!(
        s.selection("pipe", &[]).unwrap(),
        Selection {
            instance_ids: Vec::new(),
            row_offsets: vec![0]
        }
    );
    assert_ne!(refused(s.selection("pipe", &[3, 3])), "");
    assert_ne!(refused(s.selection("pipe", &[5])), "");
    assert_ne!(refused(s.selection("beam", &[3])), "");

    assert_eq!(
        s.cells("beam").unwrap(),
        Some(Cells {
            ids: vec![5, LARGE_ROW],
            types: vec![LINE, VERTEX],
            offsets: vec![0, 2, 3],
            node_ids: vec![20, 10, LARGE_ROW],
        })
    );
    assert_eq!(s.changing_cells("pipe").unwrap(), Some(pipe_cells()));
    assert_eq!(s.changing_cells("probes").unwrap(), None);
    assert_ne!(refused(s.cells("pipe")), "");
    assert_ne!(refused(s.changing_cells("beam")), "");

    let d = s.describe("T_pipe").unwrap();
    assert_eq!(
        d.dimensions,
        [
            Dimension {
                role: Role::Sample,
                name: "pipe".into(),
                extent: 8
            },
            Dimension {
                role: Role::Axis,
                name: "k".into(),
                extent: 2
            }
        ]
    );

    // Fields in their support's order; a packed block carries its own
    // selection.
    let tip = s
        .block::<f64>(
            "temperature",
            &[8, LARGE_ROW],
            &[Span {
                dimension: "beam",
                start: 3,
                count: 1,
            }],
        )
        .unwrap();
    assert_eq!(tip.shape, [2, 1]);
    assert_eq!(tip.values, [323.0, 303.0]);
    let load = s
        .cell_block::<f32>(
            "stress",
            "beam",
            &[3],
            &[Span {
                dimension: "beam",
                start: 1,
                count: 1,
            }],
        )
        .unwrap();
    assert_eq!(load.shape, [1, 1]);
    assert_eq!(load.values, [4.5]);
    let wall = s
        .changing_block::<f32>(
            "T_pipe",
            "pipe",
            &[3, 8],
            &[Span {
                dimension: "k",
                start: 1,
                count: 1,
            }],
        )
        .unwrap();
    assert_eq!(wall.block.shape, [5, 1]);
    assert_eq!(wall.block.values, [31.0, 41.0, 51.0, 61.0, 71.0]);
    assert_eq!(wall.selection, picked);
    // Two rows on instance 4, the later first: each row's samples stay whole.
    let ends = s
        .changing_block::<f32>("T_pipe", "pipe", &[8, LARGE_ROW], &[])
        .unwrap();
    assert_eq!(ends.block.shape, [6, 2]);
    assert_eq!(
        ends.block.values,
        [50.0, 51.0, 60.0, 61.0, 70.0, 71.0, 0.0, 1.0, 10.0, 11.0, 20.0, 21.0]
    );
    assert_eq!(
        ends.selection,
        Selection {
            instance_ids: vec![4, 4],
            row_offsets: vec![0, 3, 6]
        }
    );
    // Cell fields have their own offsets, in cell samples.
    let lost = s
        .changing_cell_block::<f64>("pressure", "pipe", &[8, 3], &[])
        .unwrap();
    assert_eq!(lost.block.shape, [3]);
    assert_eq!(lost.block.n_missing, 1);
    assert_eq!(lost.block.values[..2], [114.0, 106.0]);
    assert!(lost.block.values[2].is_nan());
    assert_eq!(
        lost.block.reasons,
        [Reason::Present, Reason::Present, Reason::Failed]
    );
    assert_eq!(
        lost.selection,
        Selection {
            instance_ids: vec![4, LARGE_ROW],
            row_offsets: vec![0, 2, 3]
        }
    );
    // Zero rows keep the one offset and the fixed axes; an axis of no
    // positions still gives each row its place.
    let none = s.changing_block::<f32>("T_pipe", "pipe", &[], &[]).unwrap();
    assert_eq!(none.block.shape, [0, 2]);
    assert!(none.block.values.is_empty());
    assert_eq!(none.selection, s.selection("pipe", &[]).unwrap());
    let silent = s
        .changing_block::<f64>("silent", "pipe", &[3, 8], &[])
        .unwrap();
    assert_eq!(silent.block.shape, [5, 0]);
    assert!(silent.block.values.is_empty());
    assert_eq!(silent.selection, picked);

    // Each reader takes its own kind of field, on its own support, in its own
    // type, for whole rows each named once.
    let first_sample = [Span {
        dimension: "pipe",
        start: 0,
        count: 1,
    }];
    assert_ne!(
        refused(s.changing_block::<f32>("T_pipe", "pipe", &[3], &first_sample)),
        ""
    );
    assert_ne!(
        refused(s.changing_block::<f32>("T_pipe", "pipe", &[3, 3], &[])),
        ""
    );
    assert_ne!(
        refused(s.changing_block::<f64>("T_pipe", "pipe", &[3], &[])),
        ""
    );
    assert_ne!(
        refused(s.changing_block::<f32>("T_pipe", "probes", &[3], &[])),
        ""
    );
    assert_ne!(
        refused(s.changing_block::<f64>("pressure", "pipe", &[3], &[])),
        ""
    );
    assert_ne!(
        refused(s.changing_cell_block::<f32>("T_pipe", "pipe", &[3], &[])),
        ""
    );
    assert_ne!(
        refused(s.changing_cell_block::<f64>("pressure", "probes", &[3], &[])),
        ""
    );
    assert_ne!(
        refused(s.cell_block::<f64>("pressure", "pipe", &[3], &[])),
        ""
    );
    assert_ne!(refused(s.block::<f32>("T_pipe", &[3], &[])), "");
    assert_ne!(
        refused(s.changing_block::<f64>("temperature", "beam", &[3], &[])),
        ""
    );

    // What a reader gives, the builder takes.
    let mut again = Study::new().unwrap();
    again.set_rows(&rows).unwrap();
    again
        .add_row_label("shape", "group", &SHAPES, &[1i64, 0, 1])
        .unwrap();
    again.add_moving_support("beam", &beam_read).unwrap();
    again
        .add_changing_support("pipe", &s.catalog("pipe").unwrap(), &PIPE_SELECTORS)
        .unwrap();
    assert_eq!(again.moving_support("beam").unwrap(), beam());
    assert_eq!(again.catalog("pipe").unwrap(), pipe());

    // An empty catalog, which only a study of no rows holds.
    let mut empty = Study::new().unwrap();
    empty.set_rows(&[]).unwrap();
    let nothing = Catalog {
        units: "m".into(),
        dimensions: 2,
        instance_ids: Vec::new(),
        geometry: vec![0],
        site_ids: Vec::new(),
        points: Vec::new(),
        group: None,
    };
    empty.add_changing_support("none", &nothing, &[]).unwrap();
    assert_eq!(empty.catalog("none").unwrap(), nothing);
    assert_eq!(empty.selection("none", &[]).unwrap().row_offsets, [0]);
}

// --- mesh labels -----------------------------------------------------------------------

const REGIONS: [&str; 3] = ["wall", "inlet", "unused"];
// One signed ID per stored site of the pipe's catalog.
const STATIONS: [i64; 5] = [7, 7, -3, LARGE_ROW, 0];

fn mesh_labels(s: &StudyView) -> usize {
    s.names(Collection::MeshLabels).unwrap().len()
}

fn mesh_label(
    support: &str,
    dimension: Role,
    categories: Option<&[&str]>,
    codes: Codes,
) -> MeshLabel {
    MeshLabel {
        support: support.into(),
        dimension,
        categories: categories.map(|c| c.iter().map(|&c| c.into()).collect()),
        codes,
    }
}

// Signed IDs and dictionary positions on the sites and cells of fixed and
// changing supports, each in its width and the support's order. The plate's
// cells are stored 7 then 3 and their codes differ, so no reordering passes.
#[test]
fn mesh_labels_read_back_exactly() {
    let dir = Folder::new("mesh-labels");
    let (path, empty_path) = (dir.path("labels.nc"), dir.path("empty.nc"));
    // The ends of each width; i64::MIN is two below the int64 fill value.
    let wide = [i64::MIN, -LARGE_ROW, LARGE_ROW, i64::MAX];
    let narrow = [i32::MIN, -1, 0, i32::MAX];
    {
        let mut s = Study::new().unwrap();
        s.set_text("marking", Some(MARKING)).unwrap();
        s.set_rows(&[LARGE_ROW, 3, 8]).unwrap();
        add_plate(&mut s, &plate_cells());
        s.add_support("probes", "m", 2, &[1], &[0.5, 0.5]).unwrap();
        s.add_changing_support("pipe", &pipe(), &PIPE_SELECTORS)
            .unwrap();
        let c = pipe_cells();
        s.set_changing_cells(
            "pipe",
            &c.instance_offsets,
            &c.cells.ids,
            &c.cells.types,
            &c.cells.offsets,
            &c.cells.node_ids,
        )
        .unwrap();

        // Each refusal adds nothing: the plate's four site codes given to its
        // two cells and two cell codes to its sites, a position outside the
        // dictionary, cells on a point set, an unknown support, a dimension
        // that is neither, the int32 fill value, a name holding a NUL, a
        // dictionary of no categories, which C would read as no dictionary.
        let zone = |s: &mut Study, at: &str, dimension: Role, codes: &[i32]| {
            refused(s.add_mesh_label("zone", at, dimension, codes, Some(&REGIONS)))
        };
        assert_eq!(zone(&mut s, "plate", Role::Cell, &[2, 0, 1, 0]), "X5");
        assert_eq!(zone(&mut s, "plate", Role::Site, &[2, 0]), "X5");
        assert_eq!(zone(&mut s, "plate", Role::Cell, &[3, 0]), "X7");
        assert_eq!(zone(&mut s, "probes", Role::Cell, &[0]), "X14");
        assert_eq!(zone(&mut s, "hull", Role::Cell, &[2, 0]), "X3");
        assert_ne!(zone(&mut s, "plate", Role::Axis, &[2, 0]), "");
        assert_eq!(
            refused(s.add_mesh_label("id", "plate", Role::Cell, &[-2147483647i32, 0], None)),
            "X8"
        );
        assert_eq!(
            refused(s.add_mesh_label("zone\0", "plate", Role::Cell, &[2i32, 0], Some(&REGIONS))),
            "error"
        );
        let no_categories = s
            .add_mesh_label("zone", "plate", Role::Cell, &[2i32, 0], Some(&[]))
            .unwrap_err();
        assert_eq!(no_categories.rule(), "");
        assert!(no_categories.message().contains("no categories"));
        assert_eq!(mesh_labels(&s), 0);

        s.add_mesh_label("zone", "plate", Role::Cell, &[2i32, 0], Some(&REGIONS))
            .unwrap();
        s.add_mesh_label("region", "plate", Role::Site, &wide, None)
            .unwrap();
        s.add_mesh_label("tag", "plate", Role::Site, &narrow, None)
            .unwrap();
        s.add_mesh_label("probe", "probes", Role::Site, &[0i64], Some(&["only"]))
            .unwrap();
        // Catalog order: five stored sites, three cells, IDs repeated.
        s.add_mesh_label("station", "pipe", Role::Site, &STATIONS, None)
            .unwrap();
        s.add_mesh_label("part", "pipe", Role::Cell, &[1i32, 0, 1], Some(&REGIONS))
            .unwrap();
        // A name is taken once, across labels and supports.
        assert_ne!(
            refused(s.add_mesh_label("zone", "plate", Role::Site, &wide, None)),
            ""
        );
        assert_ne!(
            refused(s.add_mesh_label("pipe", "plate", Role::Site, &wide, None)),
            ""
        );
        assert_eq!(mesh_labels(&s), 6);
        assert!(published_notice(&s.create(&path).unwrap()));
    }

    let s = exchange::open(&path).unwrap();
    assert_eq!(
        s.names(Collection::MeshLabels).unwrap(),
        ["zone", "region", "tag", "probe", "station", "part"]
    );
    assert_eq!(
        s.mesh_label("zone").unwrap(),
        mesh_label(
            "plate",
            Role::Cell,
            Some(&REGIONS),
            Codes::Int32(vec![2, 0])
        )
    );
    assert_eq!(
        s.mesh_label("region").unwrap(),
        mesh_label("plate", Role::Site, None, Codes::Int64(wide.to_vec()))
    );
    assert_eq!(
        s.mesh_label("tag").unwrap(),
        mesh_label("plate", Role::Site, None, Codes::Int32(narrow.to_vec()))
    );
    assert_eq!(
        s.mesh_label("probe").unwrap(),
        mesh_label("probes", Role::Site, Some(&["only"]), Codes::Int64(vec![0]))
    );
    assert_eq!(
        s.mesh_label("station").unwrap(),
        mesh_label("pipe", Role::Site, None, Codes::Int64(STATIONS.to_vec()))
    );
    assert_eq!(
        s.mesh_label("part").unwrap(),
        mesh_label(
            "pipe",
            Role::Cell,
            Some(&REGIONS),
            Codes::Int32(vec![1, 0, 1])
        )
    );
    // A mesh label is no row label, and a support no mesh label.
    assert_ne!(refused(s.row_label("zone")), "");
    assert_ne!(refused(s.mesh_label("plate")), "");

    // A catalog of no sites and no cells, which only a study of no rows
    // holds: its labels hold no codes, with or without a dictionary.
    {
        let mut empty = Study::new().unwrap();
        empty.set_text("marking", Some(MARKING)).unwrap();
        empty.set_rows(&[]).unwrap();
        let nothing = Catalog {
            units: "m".into(),
            dimensions: 2,
            instance_ids: Vec::new(),
            geometry: vec![0],
            site_ids: Vec::new(),
            points: Vec::new(),
            group: None,
        };
        empty.add_changing_support("none", &nothing, &[]).unwrap();
        empty
            .set_changing_cells("none", &[0], &[], &[], &[0], &[])
            .unwrap();
        empty
            .add_mesh_label("zone", "none", Role::Site, &[0i32; 0], Some(&REGIONS))
            .unwrap();
        empty
            .add_mesh_label("id", "none", Role::Cell, &[0i64; 0], None)
            .unwrap();
        assert_eq!(
            refused(empty.add_mesh_label("one", "none", Role::Cell, &[0i64], None)),
            "X5"
        );
        assert!(published_notice(&empty.create(&empty_path).unwrap()));
    }
    let empty = exchange::open(&empty_path).unwrap();
    assert_eq!(
        empty.mesh_label("zone").unwrap(),
        mesh_label("none", Role::Site, Some(&REGIONS), Codes::Int32(Vec::new()))
    );
    assert_eq!(
        empty.mesh_label("id").unwrap(),
        mesh_label("none", Role::Cell, None, Codes::Int64(Vec::new()))
    );
}

// --- declarations and revisions --------------------------------------------------------

// Pairs from the inlet to the outlet, in neither support's stored order.
const FROM: [i64; 2] = [2, LARGE_ROW];
const TO: [i64; 2] = [LARGE_ROW + 2, 7];

fn velocity(axis: &str) -> Component {
    Component {
        vector: "velocity".into(),
        axis: axis.into(),
    }
}

// u's spread, its 90th percentile and its rate of change.
fn relations() -> [(&'static str, Relation); 3] {
    let of_u = || Relation {
        of: "u".into(),
        ..Relation::default()
    };
    [
        (
            "u_std",
            Relation {
                statistic: Some("std".into()),
                method: Some("ensemble of 8".into()),
                ..of_u()
            },
        ),
        (
            "u_q90",
            Relation {
                statistic: Some("quantile".into()),
                q: Some(0.9),
                ..of_u()
            },
        ),
        (
            "du_dt",
            Relation {
                with_respect_to: Some("time".into()),
                ..of_u()
            },
        ),
    ]
}

fn notes() -> BTreeMap<String, Note> {
    BTreeMap::from([
        ("empty".into(), Note::Text(String::new())),
        ("operator".into(), Note::Text("  two spaces  ".into())),
        ("seed".into(), Note::Int64(LARGE_ROW)),
        ("offset".into(), Note::Float64(-0.0)),
    ])
}

// Velocity on an inlet of two sites, one above 2^53, that corresponds to an
// outlet; u's relations; the time of each row, in runs "a" and "b". No
// identity or notes, as a revision's batch.
fn declared(rows: &[i64]) -> Study {
    let n = rows.len();
    let mut s = Study::new().unwrap();
    s.set_text("marking", Some(MARKING)).unwrap();
    s.set_rows(rows).unwrap();
    let runs: Vec<i32> = (0..n).map(|r| (r % 2) as i32).collect();
    s.add_row_label("run", "group", &["a", "b"], &runs).unwrap();
    s.set_generalisation_group(Some("run")).unwrap();
    s.add_support("inlet", "m", 2, &[LARGE_ROW, 2], &[0.0, 0.0, 1.0, 0.0])
        .unwrap();
    s.add_support("outlet", "m", 2, &[7, LARGE_ROW + 2], &[0.0, 1.0, 1.0, 1.0])
        .unwrap();
    s.add_correspondence("across", "inlet", "outlet", &FROM, &TO)
        .unwrap();
    let time: Vec<f64> = (0..n).map(|r| 0.5 * r as f64).collect();
    s.quantity("time", "s").add(&[n], &time).unwrap();
    s.declare_input("time", Some("time"), None).unwrap();
    s.set_run_group("time", Some("run")).unwrap();
    let field: Vec<f64> = (0..2 * n).map(|k| 0.25 * k as f64).collect();
    for (name, units) in [
        ("u", "m/s"),
        ("v", "m/s"),
        ("u_std", "m/s"),
        ("u_q90", "m/s"),
        ("du_dt", "m s-2"),
    ] {
        s.quantity(name, units)
            .on("inlet")
            .add(&[n, 2], &field)
            .unwrap();
    }
    s.set_component("u", Some(&velocity("x"))).unwrap();
    s.set_component("v", Some(&velocity("y"))).unwrap();
    s.set_round_bits("u", Some(30)).unwrap();
    for (name, relation) in relations() {
        s.set_relation(name, Some(&relation)).unwrap();
    }
    s
}

// Every declaration `declared` makes, as s reads it.
fn assert_declared(s: &StudyView) {
    for (name, relation) in relations() {
        assert_eq!(s.relation(name).unwrap(), Some(relation), "{name}");
    }
    assert_eq!(s.component("u").unwrap(), Some(velocity("x")));
    assert_eq!(s.component("v").unwrap(), Some(velocity("y")));
    assert_eq!(s.round_bits("u").unwrap(), Some(30));
    assert_eq!(s.run_group("time").unwrap().as_deref(), Some("run"));
    assert_eq!(s.generalisation_group().unwrap().as_deref(), Some("run"));
    assert_eq!(
        s.correspondence("across").unwrap(),
        Correspondence {
            from_support: "inlet".into(),
            to_support: "outlet".into(),
            from_sites: FROM.to_vec(),
            to_sites: TO.to_vec(),
        }
    );
    // What is not declared reads as absent.
    assert_eq!(s.relation("u").unwrap(), None);
    assert_eq!(s.component("u_std").unwrap(), None);
    assert_eq!(s.round_bits("v").unwrap(), None);
    assert_eq!(s.run_group("u").unwrap(), None);
}

#[test]
fn declarations_read_back_exactly() {
    let dir = Folder::new("declarations");
    let path = dir.path("declared.nc");
    let empty = Study::new().unwrap();
    assert!(empty.notes().unwrap().is_empty());
    assert_eq!(empty.generalisation_group().unwrap(), None);
    {
        let mut s = declared(&[1, LARGE_ROW]);
        assert!(s.notes().unwrap().is_empty());
        s.set_notes(&notes()).unwrap();

        // Each refusal leaves every declaration as it was.
        let keyed = |key: &str| BTreeMap::from([(key.to_string(), Note::Int64(1))]);
        assert_eq!(refused(s.set_notes(&keyed("a\0b"))), "error");
        assert_ne!(refused(s.set_notes(&keyed("a/b"))), "");
        let text = BTreeMap::from([("k".to_string(), Note::Text("a\0b".into()))]);
        assert_eq!(refused(s.set_notes(&text)), "error");
        // u_std's relation with one part changed.
        let spread = |change: fn(&mut Relation)| {
            let mut r = relations()[0].1.clone();
            change(&mut r);
            r
        };
        let relate = |s: &mut Study, r: Relation| refused(s.set_relation("u_std", Some(&r)));
        assert_eq!(
            relate(&mut s, spread(|r| r.statistic = Some(String::new()))),
            "X2"
        );
        assert_eq!(
            relate(&mut s, spread(|r| r.with_respect_to = Some("time".into()))),
            "X2"
        );
        assert_eq!(
            relate(
                &mut s,
                spread(|r| {
                    r.statistic = Some("quantile".into());
                    r.q = Some(1.0);
                })
            ),
            "X7"
        );
        assert_eq!(
            refused(s.set_relation("u_std\0", Some(&relations()[0].1))),
            "error"
        );
        assert_ne!(refused(s.set_component("v", Some(&velocity("z")))), "");
        assert_ne!(refused(s.set_component("v", Some(&velocity("")))), "");
        assert_ne!(refused(s.set_round_bits("u", Some(52))), "");
        assert_eq!(refused(s.set_run_group("u", Some("run"))), "X2");
        assert_eq!(refused(s.set_run_group("time", Some("nowhere"))), "X3");
        assert_eq!(refused(s.set_generalisation_group(Some(""))), "X3");
        assert_eq!(
            refused(s.add_correspondence("back", "outlet", "inlet", &TO, &FROM[..1])),
            "error"
        );
        assert_eq!(
            refused(s.add_correspondence("back", "outlet", "inlet", &[8], &[2])),
            "X7"
        );
        assert_eq!(s.notes().unwrap(), notes());
        assert_declared(&s);
        assert_eq!(s.names(Collection::Correspondences).unwrap(), ["across"]);

        // Cleared, then declared again.
        s.set_round_bits("u", None).unwrap();
        s.set_component("v", None).unwrap();
        s.set_relation("u_q90", None).unwrap();
        assert_eq!(s.round_bits("u").unwrap(), None);
        assert_eq!(s.component("v").unwrap(), None);
        assert_eq!(s.relation("u_q90").unwrap(), None);
        s.set_round_bits("u", Some(30)).unwrap();
        s.set_component("v", Some(&velocity("y"))).unwrap();
        s.set_relation("u_q90", Some(&relations()[1].1)).unwrap();
        assert!(published_notice(&s.create(&path).unwrap()));
    }

    let mut s = exchange::open(&path).unwrap();
    assert_declared(&s);
    // Empty text stays a value, and each note keeps its type exactly.
    let read = s.notes().unwrap();
    assert_eq!(read, notes());
    assert_eq!(read["empty"], Note::Text(String::new()));
    assert_eq!(read["seed"], Note::Int64(LARGE_ROW));
    match read["offset"] {
        Note::Float64(v) => assert_eq!(v.to_bits(), (-0.0f64).to_bits()),
        ref other => panic!("offset read as {other:?}"),
    }
    assert_eq!(s.text("note").unwrap(), None);
    assert_eq!(refused(s.set_notes(&BTreeMap::new())), "error");
    assert_eq!(s.notes().unwrap(), notes());
}

#[test]
fn a_revision_appends_rows_with_the_same_declarations() {
    let dir = Folder::new("revision");
    let (base_path, path) = (dir.path("base.nc"), dir.path("revision.nc"));
    {
        let mut base = declared(&[1, LARGE_ROW]);
        base.set_text("file_id", Some("inlet-runs")).unwrap();
        base.set_revision(1, None).unwrap();
        base.set_notes(&notes()).unwrap();
        base.create(&base_path).unwrap();
    }
    // A base read from a file, which the builders refuse, still composes.
    let base = exchange::open(&base_path).unwrap();
    let batch = declared(&[LARGE_ROW + 4]);

    // A declaration of one input but not the other, or a note the revision
    // would drop: nothing is published.
    let mut finer = declared(&[LARGE_ROW + 4]);
    finer.set_round_bits("u", Some(31)).unwrap();
    assert_eq!(refused(base.create_revision(&finer, 2, &path)), "R3");
    let mut noted = declared(&[LARGE_ROW + 4]);
    let mut other = notes();
    other.insert("seed".into(), Note::Int64(0));
    noted.set_notes(&other).unwrap();
    assert_eq!(refused(base.create_revision(&noted, 2, &path)), "R2");
    assert_eq!(refused(base.create_revision(&batch, 1, &path)), "R1");
    assert_eq!(
        refused(base.create_revision(&batch, 2, "bad\0path")),
        "error"
    );
    assert!(!Path::new(&path).exists());

    let (appended, notice) = base.create_revision(&batch, 2, &path).unwrap();
    assert_eq!(appended, 1);
    assert!(published_notice(&notice));
    // Never replaced.
    let original = std::fs::read(&path).unwrap();
    assert_ne!(refused(base.create_revision(&batch, 3, &path)), "");
    assert_eq!(std::fs::read(&path).unwrap(), original);

    let s = exchange::open(&path).unwrap();
    assert_eq!(s.rows().unwrap(), [1, LARGE_ROW, LARGE_ROW + 4]);
    assert_eq!(s.revision().unwrap(), (Some(2), Some(1)));
    assert_eq!(s.text("file_id").unwrap().as_deref(), Some("inlet-runs"));
    assert_eq!(s.notes().unwrap(), notes());
    assert_declared(&s);
    assert_eq!(
        s.row_label("run").unwrap().codes,
        Codes::Int32(vec![0, 1, 0])
    );
}

// What version 3.1 added: options, names for people, values and geometry
// supplied in parts, reading without loading, results added later, remarks on
// a request, and a file written again.
#[test]
fn version_3_1() {
    let folder = Folder::new("version-3-1");
    let path = folder.path("parts.gamut");
    let triangle = study::Mesh {
        shape_id: Some(20),
        point_ids: vec![7, 8, 9],
        points: vec![0.0, 0.0, 1.0, 0.0, 0.0, 1.0],
        dimensions: 2,
        celltypes: vec![5],
        cell_offsets: vec![0, 3],
        cell_connectivity: vec![0, 1, 2],
        cell_ids: vec![4],
        name: "mesh".into(),
        units: "m".into(),
        ..Default::default()
    };
    // The mesh has cells, this shape none.
    let pair = study::Mesh {
        shape_id: Some(30),
        point_ids: vec![7, 1],
        points: vec![5.0, 5.0, 6.0, 6.0],
        dimensions: 2,
        cell_offsets: vec![0],
        name: "mesh".into(),
        units: "m".into(),
        ..Default::default()
    };
    let status = ["converged", "stopped, limit (k-\u{3c9} SST)"];
    {
        let mut s = Study::new().unwrap();
        s.set_text("file_id", Some("parts")).unwrap();
        s.set_revision(1, None).unwrap();
        s.set_rows(&[5, 9]).unwrap();
        s.add_row_label("status", "status", &status, &[0i32, 1])
            .unwrap();
        s.quantity("lift_to_drag", "1")
            .add(&[2], &[10.0, 12.0])
            .unwrap();
        s.set_long_name("lift_to_drag", Some("L/D")).unwrap();
        s.set_description("lift_to_drag", Some("trimmed, \u{3b1} positive nose up\n"))
            .unwrap();
        let part = |k: usize| [&triangle, &pair][k].clone();
        let shapes = study::Shapes { shape_ids: vec![20, 30], shape_of_row: vec![1, 0] };
        let counted = |points: [i64; 2]| study::Counts { n_points: points.into(), n_cells: vec![1, 0], n_corners: 3 };
        let varies = |what: &str| [("units", "m".into()), ("varies", what.into())];
        let mut add = NewStudy::of(&mut s).unwrap();
        let wrong = add.add_meshes_from("mesh", 2, part, &varies("mesh"), &shapes, &counted([3, 3]));
        assert_eq!(refused(wrong), "error");
        drop(add);
        assert!(s.names(Collection::Supports).unwrap().is_empty());
        let mut add = NewStudy::of(&mut s).unwrap();
        add.add_meshes_from("mesh", 2, part, &varies("mesh"), &shapes, &counted([3, 2])).unwrap();
        let wing = |last: f64| study::Mesh {
            points: vec![0.5, last],
            dimensions: 1,
            point_ids: vec![3, 4],
            ..Default::default()
        };
        add.add_meshes("wing", &[wing(1.5), wing(2.5)], &varies("points"), &Default::default()).unwrap();
        add.add_quantity_from(
            "p",
            &[("units", "Pa".into()), ("mesh", "mesh".into())],
            [(vec![0.0f32, 1.0].into(), vec![]), (vec![2.0, f32::NAN, 4.0].into(), vec![Reason::Present, Reason::Failed, Reason::Present])],
            None,
        )
        .unwrap();
        drop(add);
        s.create_with(&path, &Options::new().compression(1)).unwrap();
    }
    let whole = exchange::open_with(&path, &Options::new().check_all()).unwrap();
    assert!(whole.checked().unwrap());
    let mut s = exchange::open(&path).unwrap();
    assert!(!s.checked().unwrap());
    assert_eq!(s.text("format_version").unwrap().as_deref(), Some("3.1"));
    {
        let view = OpenStudy::of(&s).unwrap();
        assert_eq!(view.mesh("mesh", study::shape_id(20)).unwrap(), triangle);
        assert_eq!(view.mesh("mesh", study::shape_id(30)).unwrap(), pair);
        assert_eq!(view.mesh("mesh", study::row_id(9).without_data()).unwrap(), triangle);
        assert_eq!(view.mesh("wing", study::row(1)).unwrap().points, [0.5, 2.5]);
        assert_ne!(refused(view.mesh("mesh", study::shape_id(21))), "");
        assert_eq!(refused(view.mesh("wing", study::reference())), "error");
    }
    assert_eq!(s.row_label("status").unwrap().categories, status);
    s.validate().unwrap();
    assert!(s.checked().unwrap());

    // The value that failed arrives later, with a new quantity.
    let mut late = Study::new().unwrap();
    let version = s.text("version_id").unwrap();
    late.set_text("computed_from_version_id", version.as_deref())
        .unwrap();
    late.set_rows(&[9]).unwrap();
    let catalog = Catalog {
        units: "m".into(),
        dimensions: 2,
        instance_ids: vec![20],
        geometry: vec![0, 3],
        site_ids: triangle.point_ids.clone(),
        points: triangle.points.clone(),
        group: None,
    };
    late.add_changing_support("mesh", &catalog, &[0]).unwrap();
    late.set_changing_cells("mesh", &[0, 1], &[4], &[5], &[0, 3], &[7, 8, 9])
        .unwrap();
    late.quantity("p", "Pa")
        .on("mesh")
        .add(&[3], &[2.0f32, 33.0, 4.0])
        .unwrap();
    late.quantity("drag", "N").add(&[1], &[0.5]).unwrap();
    let second = folder.path("second.gamut");
    let plain = Options::new();
    assert_eq!(
        refused(s.add_results(&late, 2, &second, &Adding::default(), &plain)),
        "R5"
    );
    let how = Adding {
        missing: Some(Reason::NotObserved),
        status: &[(9, "converged")],
        ..Adding::default()
    };
    let Added {
        values,
        repeated,
        compared,
        ..
    } = s.add_results(&late, 2, &second, &how, &plain).unwrap();
    assert_eq!((values, repeated, compared), (2, 2, 0));
    {
        let view = OpenStudy::of(&s).unwrap();
        let ratio = view.describe("lift_to_drag").unwrap();
        assert_eq!(ratio.long_name.as_deref(), Some("L/D"));
        assert_eq!(ratio.description.as_deref(), Some("trimmed, \u{3b1} positive nose up\n"));
        let status = view.describe("status").unwrap();
        assert_eq!((status.long_name, status.description), (None, None));
    }
    let two = exchange::open(&second).unwrap();
    let p = two.changing_block::<f32>("p", "mesh", &[9], &[]).unwrap();
    assert_eq!(p.block.values, [2.0, 33.0, 4.0]);
    assert_eq!(
        two.row_label("status").unwrap().codes,
        Codes::Int32(vec![0, 0])
    );
    assert_eq!(two.text("ancestor_version_ids").unwrap(), version);
    let info = OpenStudy::of(&two).unwrap().describe("").unwrap();
    assert_eq!(info.ancestor_row_counts, [2]);

    // Written again for a reader of version 3.0, and back.
    let (made, old, new) = (folder.path("made.gamut"), folder.path("old.gamut"), folder.path("new.gamut"));
    let for_old = Options::new().for_reader("3.0");
    let mut one = Study::new().unwrap();
    one.set_rows(&[1]).unwrap();
    one.quantity("p", "Pa").add(&[1], &[1.5]).unwrap();
    assert_eq!(refused(one.create_with(&old, &for_old)), "error");
    one.create(&made).unwrap();
    exchange::repack(&made, &old, &[], &for_old).unwrap();
    assert_eq!(
        exchange::open(&old)
            .unwrap()
            .text("format_version")
            .unwrap()
            .as_deref(),
        Some("3.0")
    );
    exchange::repack(&old, &new, &[], &plain).unwrap();
    assert_eq!(
        exchange::open(&new)
            .unwrap()
            .typed_values::<f64>("p")
            .unwrap()
            .values,
        [1.5]
    );
    assert_eq!(
        refused(exchange::repack(
            &old,
            &folder.path("x.gamut"),
            &["none"],
            &plain
        )),
        "error"
    );
    assert_eq!(
        refused(one.create_with(&folder.path("y.gamut"), &Options::new().compression(10))),
        "error"
    );

    // A model of another reference area than the query's.
    let model = folder.path("model.gamut");
    let mut layout = Study::new().unwrap();
    layout.add_constant("area", "m2", 2.0).unwrap();
    layout.quantity("mach", "1").add::<f64>(&[0], &[]).unwrap();
    layout
        .declare_input("mach", Some("condition"), Some((0.0, 1.0)))
        .unwrap();
    layout.quantity("cl", "1").add::<f64>(&[0], &[]).unwrap();
    let operation = Operation::new("m", "example/1", &["mach"], &[("cl", "y")]);
    layout
        .create_contract("model", 1, None, &[operation], &model)
        .unwrap();
    let mut query = Study::new().unwrap();
    query.set_text("file_id", Some("query")).unwrap();
    query.set_revision(1, None).unwrap();
    query.set_rows(&[1]).unwrap();
    query.add_constant("area", "m2", 3.0).unwrap();
    query.quantity("mach", "1").add(&[1], &[0.5]).unwrap();
    let contract = exchange::open_contract(&model).unwrap();
    assert_eq!(
        refused(contract.prepare_request(&query, &[1], "answer", 1)),
        "P2"
    );
    let own = Options::new().use_model_constants();
    let request = contract
        .prepare_request_with(&query, &[1], "answer", 1, &own)
        .unwrap();
    assert_eq!(request.remarks().len(), 1);
}

#[test]
fn a_support_whose_positions_are_fields() {
    let folder = Folder::new("position_fields");
    let path = folder.path("shapes.gamut");
    let wing = study::Mesh {
        points: vec![0.0, 0.0, 1.0, 0.0, 0.0, 1.0],
        dimensions: 2,
        point_ids: vec![7, 8, 9],
        celltypes: vec![5],
        cell_offsets: vec![0, 3],
        cell_connectivity: vec![0, 1, 2],
        cell_ids: vec![4],
        ..Default::default()
    };
    let mut s = Study::new().unwrap();
    s.set_rows(&[5, 9]).unwrap();
    let declared = [("units", "m".into()), ("positions", "position".into())];
    NewStudy::of(&mut s).unwrap().add_mesh("wing", &wing, &declared).unwrap();
    for (name, axis, values) in [
        ("x_wing", "x", [0.0, 1.0, 0.0, 0.0, 2.0, 0.0]),
        ("y_wing", "y", [0.0, 0.5, 1.0, 0.0, 0.25, 1.0]),
    ] {
        s.quantity(name, "m").on("wing").add(&[2, 3], &values).unwrap();
        let component = exchange::Component { vector: "position".into(), axis: axis.into() };
        s.set_component(name, Some(&component)).unwrap();
    }
    s.quantity("y_std", "m").on("wing").add(&[2, 3], &[0.0, 0.1, 0.0, 0.0, 0.2, 0.0]).unwrap();
    let relation = exchange::Relation {
        of: "y_wing".into(),
        statistic: Some("std".into()),
        ..Default::default()
    };
    s.set_relation("y_std", Some(&relation)).unwrap();
    s.create(&path).unwrap();

    let read = exchange::open(&path).unwrap();
    assert_eq!(read.support_info("wing").unwrap().kind, exchange::SupportKind::PositionFields);
    let view = OpenStudy::of(&read).unwrap();
    assert_eq!(view.mesh("wing", study::reference()).unwrap().points, wing.points);
    let g = view.mesh("wing", study::row_id(9)).unwrap();
    assert_eq!((g.shape_id, g.point_ids.as_slice()), (None, &[7, 8, 9][..]));
    assert_eq!(g.points, [0.0, 0.0, 2.0, 0.25, 0.0, 1.0]);
    assert_eq!((g.cell_ids, g.cell_connectivity), (vec![4], vec![0, 1, 2]));
    assert_eq!(view.describe("wing").unwrap().positions.as_deref(), Some("position"));
    assert_eq!(refused(read.support("wing")), "error");
    assert_eq!(refused(view.mesh("wing", study::shape_id(0))), "error");
    assert_eq!(read.relation("y_std").unwrap(), Some(relation));

    // Without a reference shape, and before its fields are there.
    let mut s = Study::new().unwrap();
    s.set_rows(&[1]).unwrap();
    let [units, positions] = declared;
    let plain = [units, positions, ("reference", false.into())];
    NewStudy::of(&mut s).unwrap().add_mesh("wing", &wing, &plain).unwrap();
    {
        let view = OpenStudy::of(&s).unwrap();
        assert!(!view.describe("wing").unwrap().has_reference);
        assert_ne!(refused(view.mesh("wing", study::row(0))), "");
    }
    assert_eq!(refused(s.create(&folder.path("no.gamut"))), "X3");
}
