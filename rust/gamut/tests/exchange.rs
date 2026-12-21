//! The draft exchange from Rust, `gamut::exchange`, against a core built with
//! GAMUT_EXPERIMENTAL_EXCHANGE=ON: a study read back exactly, the shapes the
//! core plans and this module holds values to, refusals that change nothing,
//! a model contract inspected and applied, with a request that outlives its
//! sources and answers corrected after a refusal, and cells and row labels
//! carried exactly through a study and a request.
use std::path::Path;

use gamut::exchange::{
    self, Answer, Axis, Cells, Code, Codes, Collection, Dimension, Dtype, Identity, Numbers,
    NumbersView, Operation, Reader, Reason, Role, RowLabel, Span, Study, StudyView,
};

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
        s.quantity("drag", "N")
            .add_with_reasons(
                &[3],
                &[1.25, f64::NAN, 1.5],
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
    assert_eq!(exchange::format(), "gamut-draft/2");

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
        ["area", "count", "drag", "seed", "spectrum", "speed", "wall"]
    );
    assert_eq!(s.names(Collection::Supports).unwrap(), ["face"]);
    assert_eq!(s.names(Collection::Axes).unwrap(), ["band", "station"]);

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
    assert_eq!(numbers.keys("").unwrap().len(), 7);
    assert_eq!(numbers.get_int("order").unwrap(), 2);
    assert_eq!(numbers.get_float("scale").unwrap(), 0.5);
    assert!(!numbers.get_bool("damped").unwrap());
    assert_eq!(numbers.get_string("method").unwrap(), "table");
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
    let (request, outlet) = {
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
    assert_eq!(s.names(Collection::RowLabels).unwrap(), ["fold", "solver"]);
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

    // Matched exactly, never by counts: the same codes in another width, or
    // as many cells with other IDs.
    assert_eq!(
        refused(model.prepare_request(
            &plate_query(&plate_cells(), &[1i32, 0, 0]),
            &[7],
            "plate-stress",
            1
        )),
        "P2"
    );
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
