//! The crate's own behavior over the core: what it converts, what it
//! refuses before the core, and what reaches the caller as an Error.
use std::ffi::CString;

use gamut::{derivative_of, quantile_of, std_of, Cells, Column, Geometry, Parameter, Selection};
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

// An nx x ny grid of nodes in the plane, numbered along x first, and its
// quadrilaterals (VTK type 9).
fn grid(nx: i64, ny: i64) -> (Vec<f64>, Cells) {
    let mut points = Vec::new();
    for j in 0..ny {
        for i in 0..nx {
            points.extend([i as f64, j as f64]);
        }
    }
    let mut cells = Cells::default();
    for j in 0..ny - 1 {
        for i in 0..nx - 1 {
            let a = j * nx + i;
            cells.types.push(9);
            cells.offsets.push(cells.connectivity.len() as i64);
            cells.connectivity.extend([a, a + 1, a + nx + 1, a + nx]);
        }
    }
    cells.offsets.push(cells.connectivity.len() as i64);
    (points, cells)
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

// An int64 parameter takes integers, past 2^53 exactly, and refuses a
// float64 even when it is whole (E4); a float64 parameter takes an integer
// it holds exactly and refuses one it would round (E4). A refused run adds
// nothing, so the first run taken is run 0.
#[test]
fn integers_stay_integers() -> Result<(), gamut::Error> {
    let dir = Folder::new("integers");
    let path = dir.path("integers.gamut");
    let (exact, rounds) = ((1i64 << 60) + 1, (1i64 << 53) + 1);
    let mut s = gamut::create(&path, "tests", "", "")?;
    s.declare_parameter_with("seed", "design", "1", Parameter::default().int64())?;
    s.declare_parameter("alpha", "condition", "degree")?;
    assert_eq!(s.add_run(&[("seed", 2.0.into()), ("alpha", 1.0.into())], &[]).unwrap_err().rule(), "E4");
    assert_eq!(s.add_run(&[("seed", 2i64.into()), ("alpha", rounds.into())], &[]).unwrap_err().rule(), "E4");
    assert_eq!(s.add_run(&[("seed", exact.into()), ("alpha", 3i64.into())], &[])?, 0);
    s.close()?;
    let f = gamut::open(&path)?;
    assert_eq!((f.get_parameter::<i64>("seed", ..)?, f.get_parameter::<f64>("alpha", ..)?), (vec![exact], vec![3.0]));
    Ok(())
}

// The crate writes float64, and reads what other writers store as it is:
// float32 values, written here through the handle, read as f32 exactly and
// widen exactly to f64, and a float64 is not narrowed into them (E4).
#[test]
fn a_float32_value_stays_float32() -> Result<(), gamut::Error> {
    let dir = Folder::new("float32");
    let path = dir.path("single.gamut");
    let mut s = gamut::create(&path, "tests", "", "")?;
    s.declare_parameter("x", "design", "1")?;
    s.declare_scalar("cd", "1")?;
    let (x, cd) = (CString::new("x").unwrap(), CString::new("cd").unwrap());
    let (h, mut first) = (s.handle(), 0);
    let mut e = sys::gamut_error { rule: [0; 8], path: [0; 512], message: [0; 2048] };
    unsafe {
        assert_eq!(sys::gamut_batch_begin(h, 2, &mut e), 0);
        assert_eq!(sys::gamut_batch_values(h, x.as_ptr(), sys::GAMUT_FLOAT64, [1.0f64, 2.0].as_ptr().cast(), 0, 2,
                                           &mut e), 0);
        assert_eq!(sys::gamut_batch_values(h, cd.as_ptr(), sys::GAMUT_FLOAT32, [0.01f32, 0.02].as_ptr().cast(), 0, 2,
                                           &mut e), 0);
        assert_eq!(sys::gamut_batch_commit(h, &mut first, &mut e), 0);
    }
    assert_eq!(s.add_run(&[("x", 3.0.into()), ("cd", 0.25.into())], &[]).unwrap_err().rule(), "E4");
    s.close()?;
    let f = gamut::open(&path)?;
    assert_eq!(f.describe("cd")?["dtype"], "float32");
    assert_eq!(f.read::<f32>("cd", .., ..)?.values, [0.01, 0.02]);
    assert_eq!(f.get_scalar("cd", ..)?, [f64::from(0.01f32), f64::from(0.02f32)]);
    Ok(())
}

// Rows chosen in each form a selection takes, read by their ids, which are
// their positions here, the positions a condition selects among them; an
// empty selection reads none, as do the positions a condition matching
// nothing gives. A range past the end or running backward, a position past
// the end and positions not strictly increasing are refused with no rule:
// they are the caller's to fix, not the file's.
#[test]
fn a_selection_in_every_form() -> Result<(), gamut::Error> {
    let dir = Folder::new("selections");
    let path = dir.path("polar.gamut");
    polar(&path)?;
    let s = gamut::open(&path)?;
    assert_eq!(s.get_row_ids(..)?, [0, 1, 2, 3]);
    assert_eq!(s.get_row_ids(1..3)?, [1, 2]);
    assert_eq!(s.get_row_ids(3)?, [3]);
    assert_eq!(s.get_row_ids(vec![0, 3])?, [0, 3]);
    assert_eq!(s.get_row_ids([0, 2])?, [0, 2]);
    let matched = s.select("alpha > 1")?;
    assert_eq!(s.get_row_ids(&matched)?, [1, 2, 3]);
    assert_eq!(s.get_row_ids(&matched[1..])?, [2, 3]);
    let unmatched = s.select("alpha > 9")?;
    for none in [Selection::Range(2, 2), Selection::Range(4, 4), Selection::Positions(vec![]), unmatched.into()] {
        assert_eq!(s.get_row_ids(none)?, Vec::<i64>::new());
    }
    for refused in [Selection::Range(3, 5), Selection::Range(3, 1), 4.into(), vec![2, 1].into(), vec![1, 1].into()] {
        assert_eq!(s.get_row_ids(refused.clone()).unwrap_err().rule(), "", "{refused:?}");
    }
    Ok(())
}

// An array reads as rows x length whatever chooses its rows and values,
// one run as one row. Values are counted against the runs: a run given the
// wrong number, or an array whose values do not fill its shape, is refused
// (E5).
#[test]
fn an_array_is_rows_by_length() -> Result<(), gamut::Error> {
    let dir = Folder::new("rows-by-length");
    let path = dir.path("wall.gamut");
    let mut s = gamut::create(&path, "tests", "", "")?;
    s.declare_array("wall", "condition", "K", 3)?;
    s.add_runs(&[("wall", gamut::Array { shape: vec![3, 3], values: (1..=9).map(f64::from).collect() }.into())], &[])?;
    assert_eq!(s.add_run(&[("wall", vec![1.0, 2.0].into())], &[]).unwrap_err().rule(), "E5");
    let short = gamut::Array { shape: vec![2, 3], values: vec![1.0; 5] };
    assert_eq!(s.add_runs(&[("wall", short.into())], &[]).unwrap_err().rule(), "E5");
    s.close()?;
    let f = gamut::open(&path)?;
    assert_eq!(f.get_array::<f64>("wall", 1, ..)?, gamut::Array { shape: vec![1, 3], values: vec![4.0, 5.0, 6.0] });
    assert_eq!(f.get_array::<f64>("wall", 0..2, ..)?.shape, [2, 3]);
    let middle = gamut::Array { shape: vec![3, 2], values: vec![2.0, 3.0, 5.0, 6.0, 8.0, 9.0] };
    assert_eq!(f.get_array::<f64>("wall", .., 1..3)?, middle);
    assert_eq!(f.get_array::<f64>("wall", vec![0, 2], 2)?, gamut::Array { shape: vec![2, 1], values: vec![3.0, 9.0] });
    Ok(())
}

// A label is written by name or by code and read both ways, its codes
// indexing its table, which grows as names appear when none is declared;
// a code outside the table is refused (E9). A parameter has no table.
#[test]
fn a_label_by_name_and_by_code() -> Result<(), gamut::Error> {
    let dir = Folder::new("labels");
    let path = dir.path("cases.gamut");
    let mut s = gamut::create(&path, "tests", "", "")?;
    s.declare_parameter("x", "design", "m")?;
    s.declare_label("case", "categorical", &[])?;
    s.add_runs(&[("x", vec![1.0, 2.0, 3.0].into()), ("case", vec!["p", "q", "p"].into())], &[])?;
    s.add_run(&[("x", 4.0.into()), ("case", 1i64.into())], &[])?;
    assert_eq!(s.add_run(&[("x", 5.0.into()), ("case", 2i64.into())], &[]).unwrap_err().rule(), "E9");
    s.close()?;
    let f = gamut::open(&path)?;
    assert_eq!(f.categories("case")?, ["p", "q"]);
    assert_eq!(f.get_label("case", ..)?, ["p", "q", "p", "q"]);
    assert_eq!(f.read::<i64>("case", .., ..)?.values, [0, 1, 0, 1]);
    assert_eq!(f.select("case == q")?, [1, 3]);
    assert_eq!(f.categories("x").unwrap_err().rule(), "");
    Ok(())
}

// A field on one mesh reads as rows x nodes under any selection of either,
// and alike in several threads; a run's field of the wrong length is
// refused (E5). The mesh's points, cells and labels read without a row.
#[test]
fn a_field_on_one_mesh() -> Result<(), gamut::Error> {
    let dir = Folder::new("one-mesh");
    let path = dir.path("sweep.gamut");
    let (points, cells) = grid(3, 2);
    let mut s = gamut::create(&path, "tests", "shared", "fixed")?;
    s.declare_coordinates("m", 2)?;
    s.declare_parameter("k", "design", "1")?;
    s.declare_field("p", "node", "Pa")?;
    s.declare_mesh_label("zone", "cell", &["inlet", "wall"])?;
    s.set_mesh(&points, &cells, &[("zone", &[0, 1])])?;
    let p: Vec<f64> = (0..18).map(f64::from).collect();       // 3 runs x 6 nodes
    s.add_runs(&[("k", vec![1.0, 2.0, 3.0].into())], &[("p", &p)])?;
    assert_eq!(s.add_run(&[("k", 4.0.into())], &[("p", &[0.0; 5])]).unwrap_err().rule(), "E5");
    s.close()?;
    let f = gamut::open(&path)?;
    assert_eq!(f.get_field("p", .., ..)?, gamut::Array { shape: vec![3, 6], values: p });
    assert_eq!(f.get_field("p", 1..3, vec![0, 5])?.values, [6.0, 11.0, 12.0, 17.0]);
    assert_eq!(f.get_field("p", 2, ..)?.shape, [1, 6]);
    assert_eq!(f.get_field("p", 1, Selection::Positions(vec![]))?.shape, [1, 0]);
    let serial = f.get_field("p", 1..3, 2..5)?;
    f.set_threads(4)?;
    assert_eq!(f.get_field("p", 1..3, 2..5)?, serial);
    assert_eq!(f.get_points(None)?, gamut::Array { shape: vec![6, 2], values: points });
    assert_eq!((f.get_cells(None)?, f.get_mesh_label("zone", None)?), (cells, vec![0, 1]));
    assert_eq!(f.categories("zone")?, ["inlet", "wall"]);
    Ok(())
}

// A mesh whose points come with each run: a run's points are read by its
// row and not without one, and a run without them is refused (E2); its
// fields read across runs, as on any shared mesh.
#[test]
fn points_that_come_with_each_run() -> Result<(), gamut::Error> {
    let dir = Folder::new("per-run");
    let path = dir.path("moving.gamut");
    let (points, cells) = grid(2, 2);
    let moved: Vec<f64> = points.iter().map(|v| v + 0.5).collect();
    let mut s = gamut::create(&path, "tests", "shared", "run")?;
    s.declare_coordinates("m", 2)?;
    s.declare_parameter("t", "design", "s")?;
    s.declare_field("p", "node", "Pa")?;
    s.set_mesh_nodes(4, &cells, &[])?;
    for (t, at) in [(0.0, &points), (1.0, &moved)] {
        s.add_run_with_geometry(&[("t", t.into())], &[("p", &[t; 4])], &Geometry { points: at, ..Default::default() })?;
    }
    assert_eq!(s.add_run(&[("t", 2.0.into())], &[("p", &[2.0; 4])]).unwrap_err().rule(), "E2");
    s.close()?;
    let f = gamut::open(&path)?;
    assert_eq!(f.get_points(Some(1))?, gamut::Array { shape: vec![4, 2], values: moved });
    assert_eq!(f.get_points(None).unwrap_err().rule(), "");
    assert_eq!(f.get_field("p", .., ..)?.values, [0.0, 0.0, 0.0, 0.0, 1.0, 1.0, 1.0, 1.0]);
    assert_eq!(f.get_cells(None)?, cells);
    Ok(())
}

// A geometry per group member: it comes with the member's first run, the
// member given by name, never by code (E2), and each row reads its
// member's points. A study from open_append knows the group and the axes
// from the file, so it takes a new member's geometry too, and refuses a
// new member without one (E2).
#[test]
fn a_geometry_belongs_to_its_member() -> Result<(), gamut::Error> {
    let dir = Folder::new("family");
    let path = dir.path("family.gamut");
    let (small, cells) = grid(2, 2);
    let large: Vec<f64> = small.iter().map(|v| 3.0 * v).collect();
    let mut s = gamut::create(&path, "tests", "shared", "group:member")?;
    s.declare_coordinates("m", 2)?;
    s.declare_label("member", "group", &["a", "b"])?;
    s.declare_parameter("mach", "condition", "1")?;
    s.set_mesh_nodes(4, &cells, &[])?;
    let at_small = Geometry { points: &small, ..Default::default() };
    let by_code = s.add_run_with_geometry(&[("member", 0i64.into()), ("mach", 0.5.into())], &[], &at_small);
    assert_eq!(by_code.unwrap_err().rule(), "E2");
    s.add_run_with_geometry(&[("member", "a".into()), ("mach", 0.5.into())], &[], &at_small)?;
    s.add_run(&[("member", "a".into()), ("mach", 0.6.into())], &[])?;
    s.close()?;
    let mut s = gamut::open_append(&path)?;
    assert_eq!(s.add_run(&[("member", "b".into()), ("mach", 0.5.into())], &[]).unwrap_err().rule(), "E2");
    s.add_run_with_geometry(&[("member", "b".into()), ("mach", 0.5.into())], &[],
                            &Geometry { points: &large, ..Default::default() })?;
    s.close()?;
    let f = gamut::open(&path)?;
    assert_eq!((f.get_points(Some(1))?.values, f.get_points(Some(2))?.values), (small, large));
    Ok(())
}

// A changing mesh, each run with its own points, cells and mesh labels,
// whose codes pass as given: a field, the points, the cells and the labels
// are read one run at a time, and a selection across runs is refused, as is
// a run without its geometry (E2).
#[test]
fn a_changing_mesh_is_read_one_run_at_a_time() -> Result<(), gamut::Error> {
    let dir = Folder::new("changing");
    let path = dir.path("remeshed.gamut");
    let ((fine, fine_cells), (coarse, coarse_cells)) = (grid(4, 4), grid(2, 2));
    let mut s = gamut::create(&path, "tests", "changing", "run")?;
    s.declare_coordinates("m", 2)?;
    s.declare_parameter("r", "design", "m")?;
    s.declare_field("p", "node", "Pa")?;
    s.declare_mesh_label("zone", "cell", &[])?;
    let p: Vec<f64> = (0..16).map(f64::from).collect();
    s.add_run_with_geometry(&[("r", 1.0.into())], &[("p", &p)],
                            &Geometry { points: &fine, cells: Some(&fine_cells), labels: &[("zone", &[0; 9])] })?;
    let widest = i64::from(i32::MAX);
    s.add_run_with_geometry(&[("r", 2.0.into())], &[("p", &[100.0, 101.0, 102.0, 103.0])],
                            &Geometry { points: &coarse, cells: Some(&coarse_cells), labels: &[("zone", &[widest])] })?;
    assert_eq!(s.add_run(&[("r", 3.0.into())], &[("p", &[0.0; 4])]).unwrap_err().rule(), "E2");
    s.close()?;
    let f = gamut::open(&path)?;
    assert_eq!(f.get_field("p", 1, ..)?.values, [100.0, 101.0, 102.0, 103.0]);
    assert_eq!(f.get_field("p", 1, vec![0, 3])?.values, [100.0, 103.0]);
    assert_eq!(f.get_points(Some(0))?.shape, [16, 2]);
    assert_eq!((f.get_cells(Some(1))?, f.get_mesh_label("zone", Some(1))?), (coarse_cells, vec![widest]));
    for across in [f.get_field("p", .., ..).err(), f.get_field("p", 0..2, ..).err(), f.get_points(None).err(),
                   f.get_cells(None).err(), f.get_mesh_label("zone", None).err()] {
        assert_eq!(across.expect("refused").rule(), "");
    }
    Ok(())
}

// open_append adds runs whose ids continue the file's, and takes no reads
// until it is closed. An append abandoned leaves the file as it was; one
// dropped keeps its runs, as close does.
#[test]
fn appending_continues_the_ids() -> Result<(), gamut::Error> {
    let dir = Folder::new("append");
    let path = dir.path("table.gamut");
    let mut s = gamut::create(&path, "tests", "", "")?;
    s.declare_parameter("x", "design", "m")?;
    s.add_run(&[("x", 1.0.into())], &[])?;
    s.close()?;
    let before = std::fs::read(&path).unwrap();
    let mut a = gamut::open_append(&path)?;
    assert_eq!(a.add_run(&[("x", 2.0.into())], &[])?, 1);
    assert_eq!(a.row_count().unwrap_err().rule(), "");
    a.abandon(true);
    assert_eq!(std::fs::read(&path).unwrap(), before);
    {
        let mut a = gamut::open_append(&path)?;
        assert_eq!(a.add_runs(&[("x", vec![2.0, 3.0].into())], &[])?, [1, 2]);
    }
    let f = gamut::open(&path)?;
    assert_eq!((f.get_row_ids(..)?, f.get_parameter::<f64>("x", ..)?), (vec![0, 1, 2], vec![1.0, 2.0, 3.0]));
    Ok(())
}

// extract writes the runs chosen as a new file, their ids kept (none for an
// empty selection, and no file for a refused one); write_copy keeps the
// file's identity. Neither replaces a file.
#[test]
fn extract_and_write_copy() -> Result<(), gamut::Error> {
    let dir = Folder::new("copies");
    let src = dir.path("polar.gamut");
    let (some, tail, none, past) = (dir.path("some.gamut"), dir.path("tail.gamut"), dir.path("none.gamut"),
                                    dir.path("past.gamut"));
    polar(&src)?;
    gamut::extract(&src, &some, vec![1, 2])?;
    gamut::extract(&src, &tail, 2..4)?;
    gamut::extract(&src, &none, Selection::Positions(vec![]))?;
    assert_eq!(gamut::extract(&src, &past, 4).unwrap_err().rule(), "");
    assert!(!std::path::Path::new(&past).exists());
    let picked = gamut::open(&some)?;
    assert_eq!(picked.get_row_ids(..)?, [1, 2]);
    assert_eq!(picked.get_label("status", ..)?, ["converged", "failed"]);
    assert_eq!(gamut::open(&tail)?.get_row_ids(..)?, [2, 3]);
    assert_eq!(gamut::open(&none)?.row_count()?, 0);
    let copy = dir.path("copy.gamut");
    gamut::write_copy(&src, &copy)?;
    let (a, b) = (gamut::open(&src)?.describe("")?, gamut::open(&copy)?.describe("")?);
    assert_eq!((&a["file_id"], &a["created"]), (&b["file_id"], &b["created"]));
    assert!(gamut::write_copy(&src, &copy).is_err() && gamut::extract(&src, &tail, ..).is_err());
    Ok(())
}

// describe gives what the file says about itself and about each name;
// related gathers what describes a result: its quantiles in increasing q,
// whatever order the file keeps them in, and its derivatives by what each
// is taken with respect to. A name the file does not hold is refused.
#[test]
fn describe_and_related() -> Result<(), gamut::Error> {
    let dir = Folder::new("describe");
    let path = dir.path("related.gamut");
    let (points, cells) = grid(2, 2);
    let mut s = gamut::create(&path, "tests", "shared", "fixed")?;
    s.set_attribute("title", "Wing A polar")?;
    s.declare_coordinates("m", 2)?;
    s.declare_parameter("alpha", "condition", "degree")?;
    s.declare_scalar("cl", "1")?;
    s.declare_scalar_of("cl_hi", "1", quantile_of("cl", 0.95))?;      // the file keeps cl_hi first
    s.declare_scalar_of("cl_lo", "1", quantile_of("cl", 0.05))?;
    s.declare_scalar_of("dcl_dalpha", "degree-1", derivative_of("cl", "alpha"))?;
    s.declare_field_of("dcl_dx", "node", "m-1", derivative_of("cl", "coordinates").axis("x"))?;
    s.set_mesh(&points, &cells, &[])?;
    s.add_run(&[("alpha", 1.0.into()), ("cl", 0.1.into()), ("cl_hi", 0.2.into()), ("cl_lo", 0.0.into()),
                ("dcl_dalpha", 0.11.into())], &[("dcl_dx", &[0.0; 4])])?;
    s.close()?;
    let f = gamut::open(&path)?;
    let (file, format) = (f.describe("")?, gamut::format());
    assert_eq!([&file["title"], &file["writer"], &file["format"]], ["Wing A polar", "tests", format.as_str()]);
    let alpha = f.describe("alpha")?;
    assert_eq!([&alpha["units"], &alpha["role"]], ["degree", "condition"]);
    let cl = f.related("cl")?;
    assert_eq!(cl.quantiles, [(0.05, "cl_lo".to_string()), (0.95, "cl_hi".to_string())]);
    assert_eq!(cl.quantile(0.95), Some("cl_hi"));
    let by: Vec<(&str, &str)> = cl.derivatives.iter().map(|(k, v)| (k.as_str(), v.as_str())).collect();
    assert_eq!(by, [("alpha", "dcl_dalpha"), ("coordinates:x", "dcl_dx")]);
    assert_eq!(f.related("alpha")?, gamut::Related::default());
    assert_eq!(f.addons()?, ["gradients", "uncertainty"]);
    assert_eq!(f.describe("nothing").unwrap_err().path(), "nothing");
    assert_eq!(f.related("nothing").unwrap_err().path(), "nothing");
    Ok(())
}

// outside measures the rows chosen against a parameter's bounds, and is
// refused for a parameter without bounds, a name that is no parameter or
// array, and a row past the end.
#[test]
fn outside_follows_the_rows() -> Result<(), gamut::Error> {
    let dir = Folder::new("outside");
    let path = dir.path("polar.gamut");
    polar(&path)?;                                             // alpha 0, 2, 4, 6 in [0, 4]
    let f = gamut::open(&path)?;
    assert_eq!(f.outside("alpha", vec![0, 3])?, [0.0, 2.0]);
    assert_eq!(f.outside("alpha", 2..4)?, [0.0, 2.0]);
    assert_eq!(f.outside("alpha", 3)?, [2.0]);
    assert_eq!(f.outside("alpha", Selection::Positions(vec![]))?, Vec::<f64>::new());
    for (name, rows) in [("seed", Selection::All), ("cl", Selection::All), ("alpha", Selection::from(4))] {
        assert_eq!(f.outside(name, rows).unwrap_err().rule(), "", "{name}");
    }
    Ok(())
}

// validate's report: findings that leave a file valid are its warnings,
// each with its rule and the name it concerns, and the file is ok; a file
// that is not a Gamut file, or no file at all, is an error, and not ok.
#[test]
fn validate_reports_errors_and_warnings() -> Result<(), gamut::Error> {
    let dir = Folder::new("validate");
    let (path, damaged, missing) = (dir.path("polar.gamut"), dir.path("damaged.gamut"), dir.path("missing.gamut"));
    polar(&path)?;
    let report = gamut::validate(&path)?;
    assert!(report.ok && report.errors.is_empty());
    let found: Vec<(&str, &str, &str)> =
        report.warnings.iter().map(|w| (w.rule.as_str(), w.severity.as_str(), w.path.as_str())).collect();
    // A failed run, a missing cl, an alpha past its bound.
    assert_eq!(found, [("W2", "warning", "status"), ("W3", "warning", "cl"), ("W4", "warning", "alpha")]);
    std::fs::write(&damaged, "not a Gamut file").unwrap();
    for path in [&damaged, &missing] {
        let report = gamut::validate(path)?;
        let found: Vec<(&str, &str)> = report.errors.iter().map(|e| (e.rule.as_str(), e.severity.as_str())).collect();
        assert_eq!((report.ok, found), (false, vec![("E1", "error")]));
    }
    Ok(())
}

// A refusal carries the core's rule and the path of what it concerns, and
// reads as the rule and then the message, or as the message alone when no
// rule applies. A refused create leaves no file.
#[test]
fn an_error_carries_its_rule_and_path() {
    let dir = Folder::new("errors");
    let mut s = gamut::create(&dir.path("table.gamut"), "tests", "", "").unwrap();
    let units = s.declare_parameter("x", "design", "m//s").unwrap_err();
    assert_eq!((units.rule(), units.path()), ("E7", "x"));
    assert_eq!(units.to_string(), format!("E7: {}", units.message()));
    let role = s.declare_parameter("x", "nothing", "m").unwrap_err();
    assert_eq!((role.rule(), role.to_string()), ("", role.message().to_string()));
    s.declare_scalar("y", "m").unwrap();
    assert_eq!(s.declare_parameter("y", "design", "m").unwrap_err().rule(), "E8");      // a name used twice
    assert_eq!(s.declare_parameter("row", "design", "1").unwrap_err().rule(), "E8");    // a reserved name
    assert_eq!(s.declare_scalar_of("y_q", "m", quantile_of("y", 1.5)).unwrap_err().rule(), "E12");
    let reversed = Parameter::default().bounds(1.0, 0.0);
    assert_eq!(s.declare_parameter_with("z", "design", "m", reversed).unwrap_err().rule(), "E16");
    s.abandon(true);
    let mesh = dir.path("mesh.gamut");
    assert_eq!(gamut::create(&mesh, "tests", "shared", "").err().unwrap().rule(), "E6");    // no per
    assert!(!std::path::Path::new(&mesh).exists());
    let mut m = gamut::create(&mesh, "tests", "shared", "fixed").unwrap();
    assert_eq!(m.declare_coordinates("m", 4).unwrap_err().rule(), "E24");
    m.abandon(true);
}

// A study is used as it was opened: a writer takes no reads, and once
// closed it takes nothing, though closing it again does nothing. A writer
// dropped while its close would be refused is discarded, its file removed.
#[test]
fn a_study_is_used_as_it_was_opened() {
    let dir = Folder::new("modes");
    let (path, mesh) = (dir.path("table.gamut"), dir.path("mesh.gamut"));
    let mut w = gamut::create(&path, "tests", "", "").unwrap();
    w.declare_parameter("x", "design", "1").unwrap();
    w.add_run(&[("x", 1.0.into())], &[]).unwrap();
    assert_eq!(w.get_parameter::<f64>("x", ..).unwrap_err().rule(), "");
    w.close().unwrap();
    w.close().unwrap();
    assert!(w.add_run(&[("x", 2.0.into())], &[]).is_err() && w.row_count().is_err());
    assert_eq!(gamut::open(&path).unwrap().row_count().unwrap(), 1);
    let mut m = gamut::create(&mesh, "tests", "shared", "fixed").unwrap();
    m.declare_coordinates("m", 2).unwrap();
    drop(m);                                                   // its mesh never set
    assert!(!std::path::Path::new(&mesh).exists());
}

// The notice comes once per file. open_append, which reads a file before
// it opens it to append, shows it once; extract and write_copy keep the
// marking, and the copy write_copy makes is the same file, already shown.
#[test]
fn a_marked_file_shows_the_notice_once() -> Result<(), gamut::Error> {
    let _turn = SINK.lock().unwrap_or_else(std::sync::PoisonError::into_inner);
    let dir = Folder::new("noticed");
    let (marked, part, copy) = (dir.path("marked.gamut"), dir.path("part.gamut"), dir.path("copy.gamut"));
    let mut s = gamut::create(&marked, "tests", "", "")?;
    s.set_attribute("portion_marking", "PLACEHOLDER-A")?;
    s.declare_parameter("x", "design", "1")?;
    s.add_run(&[("x", 1.0.into())], &[])?;
    s.close()?;
    let shown = std::sync::Arc::new(std::sync::Mutex::new(Vec::<String>::new()));
    let into = shown.clone();
    gamut::set_marking_notice(Some(Box::new(move |path, _| into.lock().unwrap().push(path.to_string()))));
    let mut a = gamut::open_append(&marked)?;
    a.add_run(&[("x", 2.0.into())], &[])?;
    a.close()?;
    gamut::extract(&marked, &part, 1)?;
    gamut::write_copy(&marked, &copy)?;
    for path in [&part, &copy] {
        assert_eq!(gamut::open(path)?.describe("")?["portion_marking"], "PLACEHOLDER-A");
    }
    gamut::set_marking_notice(None);
    assert_eq!(*shown.lock().unwrap(), [marked, part]);
    Ok(())
}
