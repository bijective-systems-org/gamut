//! The crate's own behavior over the core: what it converts, what it
//! refuses before the core, and what reaches the caller as an Error.
use std::ffi::CString;

use gamut::{quantile_of, std_of, Column, Parameter, Selection};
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
