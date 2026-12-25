//! The crate's own behavior over the core: what it converts, what it
//! refuses before the core, and what reaches the caller as an Error.
use std::ffi::{CStr, CString};
use std::os::raw::c_int;
use std::path::Path;
use std::ptr;

use gamut::{quantile_of, std_of, Answer, Array, Cells, Column, Geometry, ModelRequest, Parameter, Selection};
use gamut_sys as sys;

// A folder of its own per test, removed at the end.
struct Folder(std::path::PathBuf);

impl Folder {
    fn new(name: &str) -> Folder {
        let dir = std::env::temp_dir().join(format!("gamut-rust-{name}-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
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

fn polar(path: &str) -> Result<(), gamut::Error> {
    let mut s = gamut::create(path, "tests", "", "")?;
    s.declare_parameter_with("alpha", "condition", "degree", Parameter::default().bounds(0.0, 4.0))?;
    s.declare_parameter_with("seed", "design", "1", Parameter::default().int64())?;
    s.declare_label("status", "status", &["converged", "failed"])?;
    s.declare_scalar("cl", "1")?;
    s.declare_scalar_of("cl_std", "1", std_of("cl"))?;
    s.declare_scalar_of("cl_p95", "1", quantile_of("cl", 0.95))?;
    s.set_constant("area", 2.5, "m2")?;
    s.add_runs(&[("alpha", vec![0.0, 2.0, 4.0, 6.0].into()), ("seed", vec![1i64, 2, 3, 1 << 60].into()),
                 ("status", vec!["converged", "converged", "failed", "converged"].into()),
                 ("cl", vec![0.0, 0.22, f64::NAN, 0.66].into()), ("cl_std", vec![0.01; 4].into()),
                 ("cl_p95", vec![0.1; 4].into())], &[])?;
    s.close()
}

#[test]
fn the_linked_core_is_of_this_crates_major_version() {
    // The crate links the core by its major version's name (gamut3); the
    // core it found says the same.
    assert_eq!(gamut::version().split('.').next(), Some(env!("CARGO_PKG_VERSION_MAJOR")));
}

#[test]
fn reads_come_back_as_written() {
    let dir = Folder::new("reads");
    let path = dir.path("polar.gamut");
    polar(&path).unwrap();
    let s = gamut::open(&path).unwrap();
    assert_eq!(s.row_count().unwrap(), 4);
    assert_eq!((s.kind().unwrap().as_str(), s.type_().unwrap().as_str()), ("data", "table"));
    assert_eq!(s.names("parameters").unwrap(), ["alpha", "seed"]);
    assert_eq!(s.get_parameter::<i64>("seed", ..).unwrap()[3], 1 << 60);   // past 2^53, exactly
    assert_eq!(s.get_parameter::<f64>("alpha", 1..3).unwrap(), [2.0, 4.0]);
    assert_eq!(s.get_parameter::<f64>("alpha", vec![0, 3]).unwrap(), [0.0, 6.0]);
    assert_eq!(s.get_parameter::<f64>("alpha", Selection::Positions(vec![])).unwrap(), Vec::<f64>::new());
    assert_eq!(s.get_label("status", 2).unwrap(), ["failed"]);
    assert_eq!(s.select("status == converged and alpha > 1").unwrap(), [1, 3]);
    assert_eq!(s.outside("alpha", ..).unwrap(), [0.0, 0.0, 0.0, 2.0]);
    assert_eq!(s.get_constant::<f64>("area").unwrap(), 2.5);
    assert_eq!(s.get_row_ids(..).unwrap(), [0, 1, 2, 3]);
    assert!(s.get_scalar("cl", ..).unwrap()[2].is_nan());
    assert!(s.set_threads(usize::MAX).is_err());   // more than a C int, refused rather than cut
    let related = s.related("cl").unwrap();
    assert_eq!((related.std.as_deref(), related.quantile(0.95)), (Some("cl_std"), Some("cl_p95")));
    assert!(gamut::validate(&path).unwrap().ok);
}

#[test]
fn refusals_carry_the_rule() {
    let dir = Folder::new("refusals");
    let path = dir.path("polar.gamut");
    polar(&path).unwrap();
    // The core's refusals, with their rules.
    let again = gamut::create(&path, "tests", "", "").err().unwrap();   // never replaces a file
    assert!(again.message().contains("never replaced"), "{again}");
    let s = gamut::open(&path).unwrap();
    assert!(s.get_scalar("nothing", ..).is_err());
    // A type that would round or truncate is refused rather than converted.
    let e = s.get_parameter::<f64>("seed", ..).err().unwrap();
    assert_eq!(e.message(), "seed is stored as int64; read it as i64");
    assert!(s.get_parameter::<i64>("alpha", ..).is_err());
    // Never the first run's value.
    let e = s.get_constant::<f64>("alpha").err().unwrap();
    assert_eq!(e.message(), "alpha is not a constant; read it with get_parameter");
    assert!(s.get_constant::<i64>("row").is_err());
    assert_eq!(s.get_mesh_label("cl", None).err().unwrap().message(), "no mesh label \"cl\"");
    assert_eq!(s.get_scalar("seed", ..).unwrap(), [1.0, 2.0, 3.0, (1i64 << 60) as f64]);   // each exact
    let mut w = gamut::create(&dir.path("wide.gamut"), "tests", "", "").unwrap();
    w.declare_parameter_with("n", "design", "1", Parameter::default().int64()).unwrap();
    w.add_runs(&[("n", vec![(1i64 << 53) + 1, i64::MAX].into())], &[]).unwrap();
    w.close().unwrap();
    let wide = gamut::open(&dir.path("wide.gamut")).unwrap();
    assert_eq!(wide.get_scalar("n", 0).err().unwrap().rule(), "E4");
    assert_eq!(wide.get_scalar("n", 1).err().unwrap().rule(), "E4");
    // A file open to read takes no runs; a NUL in a name is refused here.
    let mut s = s;
    assert!(s.add_run(&[("alpha", 1.0.into())], &[]).is_err());
    assert!(s.describe("a\0b").is_err());
    // Columns of different lengths are refused before the core is asked.
    let mut w = gamut::create(&dir.path("short.gamut"), "tests", "", "").unwrap();
    w.declare_parameter("x", "design", "1").unwrap();
    w.declare_scalar("y", "1").unwrap();
    let e = w.add_runs(&[("x", vec![1.0, 2.0].into()), ("y", Column::Float(vec![1.0]))], &[]).err().unwrap();
    assert_eq!(e.rule(), "E5");
    // A shared mesh never set: close says so, and the file stays open to fix.
    let mut m = gamut::create(&dir.path("mesh.gamut"), "tests", "shared", "fixed").unwrap();
    m.declare_coordinates("m", 2).unwrap();
    assert!(m.close().is_err());
    m.abandon(true);
    assert!(!std::path::Path::new(&dir.path("mesh.gamut")).exists());
}

#[test]
fn only_a_model_file_is_evaluated() {
    let dir = Folder::new("evaluate");
    let data = dir.path("polar.gamut");
    polar(&data).unwrap();
    let e = gamut::evaluate(&data, &[("alpha", vec![1.0].into())], &dir.path("a.gamut"),
                             |_| panic!("the data file reached the evaluator")).err().unwrap();
    assert_eq!(e.rule(), "E16");
    assert!(!std::path::Path::new(&dir.path("a.gamut")).exists());
}

// A call of the C interface that must succeed.
fn ok(f: impl FnOnce(*mut sys::gamut_error) -> c_int) {
    let mut e = sys::gamut_error { rule: [0; 8], path: [0; 512], message: [0; 2048] };
    let status = f(&mut e);
    assert_eq!(status, 0, "{:?}", unsafe { CStr::from_ptr(e.message.as_ptr()) });
}

// A model file of this test's own type: from x, a scalar s, a node field p,
// and s's derivative with respect to node position along x and y, on a
// fixed mesh of three nodes in two axes. The crate writes data files only,
// so this one is written through the C interface.
fn probe_model(path: &str) {
    let c = |s: &str| CString::new(s).unwrap();
    let [path, writer, shared, fixed, none] = [path, "tests", "shared", "fixed", ""].map(c);
    let [x, design, one, metre, fit, model_type] = ["x", "design", "1", "m", "fit", "test.probe"].map(c);
    let mut f = ptr::null_mut();
    ok(|e| unsafe { sys::gamut_create_model(path.as_ptr(), writer.as_ptr(), shared.as_ptr(), fixed.as_ptr(), &mut f, e) });
    ok(|e| unsafe {
        sys::gamut_declare_parameter(f, x.as_ptr(), design.as_ptr(), one.as_ptr(), sys::GAMUT_FLOAT64, 1, 0.0, 1.0,
                                     none.as_ptr(), e)
    });
    ok(|e| unsafe { sys::gamut_declare_coordinates(f, metre.as_ptr(), sys::GAMUT_AS_GIVEN, 2, none.as_ptr(), none.as_ptr(), e) });
    for (name, at, units, of, with_respect_to, axis, output) in [
        ("s", "scalar", "1", "", "", "", "s"),
        ("p", "node", "Pa", "", "", "", "p"),
        ("dx", "node", "m-1", "s", "coordinates", "x", "s"),
        ("dy", "node", "m-1", "s", "coordinates", "y", "s"),
    ] {
        let [name, at, units, of, wrt, axis, output] = [name, at, units, of, with_respect_to, axis, output].map(c);
        ok(|e| unsafe {
            sys::gamut_declare_result(f, name.as_ptr(), at.as_ptr(), units.as_ptr(), sys::GAMUT_FLOAT64, of.as_ptr(),
                                      none.as_ptr(), 0, 0.0, none.as_ptr(), wrt.as_ptr(), axis.as_ptr(), none.as_ptr(),
                                      -1, fit.as_ptr(), output.as_ptr(), e)
        });
    }
    let points = [0.0, 0.0, 1.0, 0.0, 0.0, 1.0];
    let (types, offsets, connectivity) = ([5u8], [0i64, 3], [0i64, 1, 2]);   // one triangle
    ok(|e| unsafe { sys::gamut_geometry_begin(f, e) });
    ok(|e| unsafe { sys::gamut_geometry_points(f, sys::GAMUT_FLOAT64, points.as_ptr().cast(), 6, 3, 2, e) });
    ok(|e| unsafe { sys::gamut_geometry_cells(f, types.as_ptr(), 1, offsets.as_ptr(), 2, connectivity.as_ptr(), 3, e) });
    ok(|e| unsafe { sys::gamut_set_mesh(f, e) });
    let (mut numbers, k) = (ptr::null_mut(), c("k"));
    ok(|e| unsafe { sys::gamut_tree_new(&mut numbers, e) });
    ok(|e| unsafe { sys::gamut_tree_set_float(numbers, k.as_ptr(), 1.0, e) });
    let reads = [x.as_ptr()];
    ok(|e| unsafe { sys::gamut_add_model(f, fit.as_ptr(), model_type.as_ptr(), reads.as_ptr(), 1, numbers, none.as_ptr(), e) });
    unsafe { sys::gamut_tree_free(numbers) };
    ok(|e| unsafe { sys::gamut_close(f, e) });
}

// The probe model's answers, each in its own element type: s = x, one value
// per row; p as rows x nodes; s's derivative as rows x nodes x axes.
fn probe(r: &ModelRequest<'_>) -> gamut::Result<Answer> {
    let x = r.input::<f64>("x")?.values;
    let rows = x.len();
    Ok(match (r.output, r.kind, r.key) {
        ("s", "values", "") => x.into(),
        ("p", "values", "") => Array { shape: vec![rows, 3], values: (0..rows * 3).map(|i| i as f32).collect() }.into(),
        ("s", "derivative", "coordinates") => Array { shape: vec![rows, 3, 2], values: (0..rows as i32 * 6).collect() }.into(),
        _ => return Err(gamut::Error::new("", format!("no answer for the {} of {}", r.kind, r.output))),
    })
}

// Evaluates the probe model on two rows, with the answer for the `kind` of
// `output` replaced by `given`.
fn probe_with(model: &str, out: &str, output: &str, kind: &str, given: impl Fn() -> Answer)
              -> gamut::Result<gamut::Study> {
    let inputs = [("x", vec![0.25, 0.75].into())];
    let (study, _) = gamut::evaluate(model, &inputs, out, |r| {
        if r.output == output && r.kind == kind { Ok(given()) } else { probe(r) }
    })?;
    Ok(study)
}

// Answers of one, two and three axes, in their own element types, written
// at the results' declared precision; a trailing extent of 1 is the same
// as none; and no rows give no rows.
#[test]
fn answers_keep_their_shape_and_type() -> Result<(), gamut::Error> {
    let dir = Folder::new("answers");
    let model = dir.path("probe.gamut");
    probe_model(&model);
    let out = gamut::evaluate(&model, &[("x", vec![0.25, 0.75].into())], &dir.path("out.gamut"), probe)?.0;
    assert_eq!(out.get_scalar("s", ..)?, [0.25, 0.75]);
    let p = out.get_field("p", .., ..)?;
    assert_eq!((p.shape, p.values), (vec![2, 3], vec![0.0, 1.0, 2.0, 3.0, 4.0, 5.0]));
    // Each declared axis takes its own column of (row, node, axis).
    assert_eq!(out.get_field("dx", .., ..)?.values, [0.0, 2.0, 4.0, 6.0, 8.0, 10.0]);
    assert_eq!(out.get_field("dy", .., ..)?.values, [1.0, 3.0, 5.0, 7.0, 9.0, 11.0]);

    let column = probe_with(&model, &dir.path("column.gamut"), "s", "values",
                            || Array { shape: vec![2, 1], values: vec![0.5, 1.5] }.into())?;
    assert_eq!(column.get_scalar("s", ..)?, [0.5, 1.5]);

    // As add_runs does, evaluate refuses an input named twice or whose shape is not its values'.
    let twice = gamut::evaluate(&model, &[("x", vec![0.25].into()), ("x", vec![0.75].into())],
                                &dir.path("twice.gamut"), probe).err().unwrap();
    assert_eq!(twice.rule(), "E2");
    let odd = gamut::Array { shape: vec![2, 3], values: vec![0.25, 0.75] };
    let odd = gamut::evaluate(&model, &[("x", odd.into())], &dir.path("odd.gamut"), probe).err().unwrap();
    assert_eq!(odd.rule(), "E5");
    assert!(!std::path::Path::new(&dir.path("twice.gamut")).exists());
    let none = gamut::evaluate(&model, &[("x", Vec::<f64>::new().into())], &dir.path("none.gamut"), probe)?.0;
    assert_eq!(none.row_count()?, 0);
    assert_eq!(none.get_scalar("s", ..)?, Vec::<f64>::new());
    Ok(())
}

// The right number of values in another shape is refused by the core (E5),
// a flat answer for a field among them: the crate adds no axes. An array
// whose shape does not describe its values is refused here, before the
// core reads them. Either way no file is left.
#[test]
fn an_answer_in_another_shape_is_refused() {
    let dir = Folder::new("shapes");
    let model = dir.path("probe.gamut");
    probe_model(&model);
    let out = dir.path("out.gamut");
    let six = || (0..6).map(f64::from).collect::<Vec<_>>();
    let cases: [(&str, &str, Vec<usize>, Vec<f64>); 5] = [
        ("p", "values", vec![3, 2], six()),               // nodes x rows
        ("p", "values", vec![6], six()),                  // flat
        ("s", "derivative", vec![2, 2, 3], vec![0.0; 12]), // axes before nodes
        ("s", "values", vec![2, 1, 1, 1], vec![0.0; 2]),   // more axes than an answer has
        ("s", "values", vec![], vec![0.0]),                // none
    ];
    for (output, kind, shape, values) in cases {
        let given = || Array { shape: shape.clone(), values: values.clone() };
        let e = probe_with(&model, &out, output, kind, || given().into()).err().unwrap();
        assert_eq!(e.rule(), "E5", "{output} {kind} as {shape:?}: {e}");
        assert!(!Path::new(&out).exists());
    }
    for (shape, n) in [
        (vec![2, 3], 5),
        (vec![usize::MAX, 2], 0),
        #[cfg(target_pointer_width = "64")]
        (vec![0, usize::MAX], 0),   // product fits, but the extent exceeds i64
    ] {
        let given = || Array { shape: shape.clone(), values: vec![1.0; n] };
        let e = probe_with(&model, &out, "p", "values", || given().into()).err().unwrap();
        assert_eq!(e.rule(), "", "{shape:?} holding {n}: {e}");
        assert!(e.message().contains("does not describe"), "{e}");
        assert!(!Path::new(&out).exists());
    }
}

// A marking can change when predictions are combined. The model cannot.
#[test]
fn answers_keep_the_model_they_came_from() -> Result<(), gamut::Error> {
    let dir = Folder::new("lineage");
    let (model, other) = (dir.path("probe.gamut"), dir.path("other.gamut"));
    probe_model(&model);
    probe_model(&other);
    let [a, b, c, part, copy] = ["a", "b", "c", "part", "copy"].map(|n| dir.path(&format!("{n}.gamut")));
    for (from, out) in [(&model, &a), (&model, &b), (&other, &c)] {
        gamut::evaluate(from, &[("x", vec![0.25, 0.75].into())], out, probe)?;
    }
    let id = gamut::open(&model)?.describe("")?["file_id"].clone();
    assert_eq!(gamut::append(&a, &b)?, 2);
    let joined = gamut::open(&a)?;
    let info = joined.describe("")?;
    assert_eq!(joined.get_row_ids(..)?, [0, 1, 2, 3]);
    assert_eq!(info["evaluated_from"], id);
    drop(joined);
    let before = std::fs::read(&a).unwrap();
    assert_eq!(gamut::append(&a, &c).unwrap_err().path(), "evaluated_from");
    assert_eq!(std::fs::read(&a).unwrap(), before);
    assert_eq!(gamut::append_marked(&a, &c, "review").unwrap_err().path(), "evaluated_from");
    assert_eq!(std::fs::read(&a).unwrap(), before);
    assert_eq!(gamut::open_append(&a).err().unwrap().path(), "evaluated_from");
    assert_eq!(std::fs::read(&a).unwrap(), before);
    gamut::extract(&a, &part, 2..4)?;
    gamut::write_copy(&a, &copy)?;
    let subset = gamut::open(&part)?;
    let rewritten = gamut::open(&copy)?;
    assert_eq!(subset.get_row_ids(..)?, [2, 3]);
    assert_eq!(rewritten.get_row_ids(..)?, [0, 1, 2, 3]);
    let subset_info = subset.describe("")?;
    let copy_info = rewritten.describe("")?;
    assert_eq!(subset_info["evaluated_from"], id);
    assert_eq!(copy_info["evaluated_from"], id);
    assert_ne!(subset_info["file_id"], info["file_id"]);
    assert_eq!(copy_info["file_id"], info["file_id"]);
    Ok(())
}

#[test]
#[should_panic(expected = "outside an array of shape [2, 2]")]
fn an_array_index_stays_in_its_row() {
    let a = gamut::Array { shape: vec![2, 2], values: vec![10.0, 20.0, 30.0, 40.0] };
    let _ = a[[0, 2]];
}

// The notice's sink is the process's: tests that set it take turns.
static SINK: std::sync::Mutex<()> = std::sync::Mutex::new(());

// A marked source into an unmarked file is refused (E27) and the file left
// as it was; append_marked states the result's marking. The notice reaches
// the sink once per file, and again once a sink is set; a panicking sink
// does not unwind into the core.
#[test]
fn marked_appends_and_the_notice() -> Result<(), gamut::Error> {
    let _turn = SINK.lock().unwrap_or_else(std::sync::PoisonError::into_inner);
    let dir = Folder::new("marking");
    let (marked, plain) = (dir.path("marked.gamut"), dir.path("plain.gamut"));
    for (path, marking) in [(&marked, "PLACEHOLDER-A"), (&plain, "")] {
        let mut s = gamut::create(path, "tests", "", "")?;
        if !marking.is_empty() {
            s.set_attribute("portion_marking", marking)?;
        }
        s.declare_parameter("x", "design", "1")?;
        s.add_run(&[("x", 1.0.into())], &[])?;
        s.close()?;
    }
    let shown = std::sync::Arc::new(std::sync::Mutex::new(Vec::<(String, String)>::new()));
    let into = shown.clone();
    gamut::set_marking_notice(Some(Box::new(move |path, text| {
        into.lock().unwrap().push((path.to_string(), text.to_string()))
    })));
    let before = std::fs::read(&plain).unwrap();
    assert_eq!(gamut::append(&plain, &marked).unwrap_err().rule(), "E27");
    assert_eq!(std::fs::read(&plain).unwrap(), before);
    {
        let got = shown.lock().unwrap();
        assert_eq!(got.len(), 1);
        assert_eq!(got[0].0, marked);
        assert!(got[0].1.contains("carries a portion marking") && got[0].1.contains("\nPLACEHOLDER-A\n"));
    }
    assert_eq!(gamut::append_marked(&plain, &marked, "PLACEHOLDER-B")?, 1);
    assert_eq!(gamut::open(&plain)?.describe("")?["portion_marking"], "PLACEHOLDER-B");
    assert!(gamut::append_marked(&plain, &marked, "").is_err());
    gamut::open(&marked)?;
    assert_eq!(shown.lock().unwrap().len(), 2);       // plain, now marked; marked was shown
    gamut::set_marking_notice(Some(Box::new(|_, _| panic!("a broken sink"))));
    gamut::open(&marked)?;
    gamut::set_marking_notice(Some(Box::new(|_, _| {})));
    gamut::open(&marked)?;
    // A sink holding something whose drop sets a sink: replacing it drops
    // it outside the lock, so the nested call does not deadlock.
    static DROPPED: std::sync::atomic::AtomicBool = std::sync::atomic::AtomicBool::new(false);
    struct SetsOnDrop;
    impl Drop for SetsOnDrop {
        fn drop(&mut self) {
            gamut::set_marking_notice(Some(Box::new(|_, _| {})));
            DROPPED.store(true, std::sync::atomic::Ordering::SeqCst);
        }
    }
    let held = SetsOnDrop;
    gamut::set_marking_notice(Some(Box::new(move |_, _| {
        let _ = &held;
    })));
    gamut::set_marking_notice(None);
    assert!(DROPPED.load(std::sync::atomic::Ordering::SeqCst));
    gamut::set_marking_notice(None);
    Ok(())
}

// Several sources in one append: all of their runs or none, and an error
// names its source.
#[test]
fn several_files_in_one_append() -> Result<(), gamut::Error> {
    let dir = Folder::new("many");
    let paths: Vec<String> = ["dst", "a", "b"].iter().map(|n| dir.path(&format!("{n}.gamut"))).collect();
    for path in &paths {
        let mut s = gamut::create(path, "tests", "", "")?;
        s.declare_parameter("x", "design", "1")?;
        s.add_run(&[("x", 1.0.into())], &[])?;
        s.close()?;
    }
    assert_eq!(gamut::append_files(&paths[0], &[&paths[1], &paths[2]], None)?, 2);
    let refused = gamut::append_files(&paths[0], &[&paths[1], &paths[1]], None).unwrap_err();
    assert!(refused.to_string().contains("source 2 of 2"));
    assert_eq!(gamut::open(&paths[0])?.row_count()?, 3);
    Ok(())
}

// Reopening a grouped mesh must restore both the member label and the
// coordinate width before the binding passes geometry to the core.
#[test]
fn open_append_knows_the_group_and_the_axes() -> Result<(), gamut::Error> {
    let dir = Folder::new("members");
    let path = dir.path("family.gamut");
    let small = [0.0, 0.0, 1.0, 0.0, 1.0, 1.0, 0.0, 1.0];      // one quadrilateral in two axes
    let large = small.map(|v| 3.0 * v);
    let cells = Cells { types: vec![9], offsets: vec![0, 4], connectivity: vec![0, 1, 2, 3] };
    let (at_small, at_large) = (Geometry { points: &small, ..Default::default() },
                                Geometry { points: &large, ..Default::default() });
    let mut s = gamut::create(&path, "tests", "shared", "group:member")?;
    s.declare_coordinates("m", 2)?;
    s.declare_label("member", "group", &["a", "b"])?;
    s.declare_parameter("mach", "condition", "1")?;
    s.declare_mesh_label("zone", "cell", &["inner", "outer"])?;
    s.set_mesh_nodes(4, &cells, &[("zone", &[1])])?;
    s.add_run_with_geometry(&[("member", "a".into()), ("mach", 0.5.into())], &[], &at_small)?;
    s.add_run(&[("member", "a".into()), ("mach", 0.6.into())], &[])?;
    s.close()?;
    let before = std::fs::read(&path).unwrap();
    let mut a = gamut::open_append(&path)?;
    a.add_run_with_geometry(&[("member", "b".into()), ("mach", 0.5.into())], &[], &at_large)?;
    a.abandon(true);
    assert_eq!(std::fs::read(&path).unwrap(), before);
    let mut a = gamut::open_append(&path)?;
    let by_code = a.add_run_with_geometry(&[("member", 1i64.into()), ("mach", 0.5.into())], &[], &at_large);
    let by_code = by_code.unwrap_err();
    assert!(by_code.rule() == "E2" && by_code.message().contains("by name"), "{by_code}");
    assert_eq!(a.add_run(&[("member", "b".into()), ("mach", 0.5.into())], &[]).unwrap_err().rule(), "E2");
    assert_eq!(a.add_run_with_geometry(&[("member", "b".into()), ("mach", 0.7.into())], &[], &at_large)?, 2);
    a.close()?;
    let f = gamut::open(&path)?;
    assert_eq!((f.get_points(Some(1))?.values, f.get_points(Some(2))?.values), (small.to_vec(), large.to_vec()));
    assert_eq!(f.get_mesh_label("zone", None)?, [1]);
    Ok(())
}

// Arrays: one run's values, many runs as runs x length (refused the other
// way round), read back by run and by value, and measured against bounds.
#[test]
fn an_array_is_written_and_read_by_run_and_value() -> Result<(), gamut::Error> {
    let dir = Folder::new("arrays");
    let path = dir.path("arrays.gamut");
    let mut s = gamut::create(&path, "tests", "", "")?;
    s.declare_parameter("mach", "condition", "1")?;
    s.declare_array_with("wall", "condition", "K", 3, Parameter::default().bounds(200.0, 400.0))?;
    s.declare_array_with("plies", "design", "1", 2, Parameter::default().int64())?;
    assert_eq!(s.declare_array_with("t", "design", "s", 2, Parameter::default().run_group("run")).err().unwrap().rule(),
               "E15");
    assert_eq!(s.add_run(&[("mach", 0.5.into()), ("wall", vec![300.0, 310.0, 320.0].into()),
                           ("plies", vec![4i64, 5].into())], &[])?, 0);
    let wall = gamut::Array { shape: vec![2, 3], values: vec![330.0, 340.0, 350.0, 150.0, 300.0, 450.0] };
    let plies = gamut::Array { shape: vec![2, 2], values: vec![6i64, 7, 8, 9] };
    let sideways = gamut::Array { shape: vec![3, 2], values: vec![1.0; 6] };
    assert!(s.add_runs(&[("mach", vec![0.6, 0.7].into()), ("wall", sideways.into()), ("plies", plies.clone().into())],
                       &[]).is_err());
    // A shape that does not hold its values, though the runs and the count fit.
    for shape in [vec![2, 2], vec![2, 3, 2], vec![2, usize::MAX]] {
        let misshapen = gamut::Array { shape, values: vec![1.0; 6] };
        let e = s.add_runs(&[("mach", vec![0.6, 0.7].into()), ("wall", misshapen.into()),
                             ("plies", plies.clone().into())], &[]).unwrap_err();
        assert!(e.rule() == "E5" && e.message().contains("shape"), "{e}");
    }
    assert_eq!(s.add_runs(&[("mach", vec![0.6, 0.7].into()), ("wall", wall.into()), ("plies", plies.into())], &[])?,
               vec![1, 2]);
    s.close()?;
    let f = gamut::open(&path)?;
    assert_eq!(f.names("arrays")?, vec!["plies", "wall"]);
    assert_eq!(f.describe("wall")?["length"], "3");
    let all = f.get_array::<f64>("wall", .., ..)?;
    assert_eq!(all.shape, vec![3, 3]);
    assert_eq!(all[[2, 0]], 150.0);
    assert_eq!(f.get_array::<f64>("wall", 2, vec![0, 2])?.values, vec![150.0, 450.0]);
    assert_eq!(f.get_array::<i64>("plies", .., ..)?.values, vec![4, 5, 6, 7, 8, 9]);
    assert!(f.get_array::<f64>("plies", .., ..).is_err());           // stored as int64
    assert_eq!(f.outside("wall", ..)?, vec![0.0, 0.0, 0.0, 0.0, 0.0, 0.0, -50.0, 0.0, 50.0]);
    let report = gamut::validate(&path)?;
    assert!(report.ok && report.errors.is_empty());
    assert_eq!(report.warnings.iter().map(|x| x.rule.as_str()).collect::<Vec<_>>(), vec!["W4"]);
    Ok(())
}
