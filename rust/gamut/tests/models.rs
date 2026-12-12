//! evaluate over model files: the core runs the built-in nearest model, a
//! type not built in is refused, and inputs are taken exactly or not at
//! all. The crate writes no model file, so each is written here through
//! gamut.h, as another language's package writes one.
use std::ffi::{CStr, CString};
use std::os::raw::{c_char, c_int};
use std::path::Path;
use std::ptr;

use gamut::{Array, Column};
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

fn cstring(s: &str) -> CString {
    CString::new(s).unwrap()
}

fn blank() -> sys::gamut_error {
    sys::gamut_error { rule: [0; 8], path: [0; 512], message: [0; 2048] }
}

// Fails the test with the core's refusal unless the call of gamut.h succeeded.
fn check(status: c_int, e: &sys::gamut_error) {
    let says = |chars: &[c_char]| unsafe { CStr::from_ptr(chars.as_ptr()) }.to_string_lossy().into_owned();
    assert_eq!(status, 0, "{}: {}", says(&e.rule), says(&e.message));
}

// Sets an array of a model's numbers: values of a dtype, in C order.
fn put<T>(tree: *mut sys::gamut_tree, key: &str, dtype: c_int, values: &[T], shape: &[i64]) {
    let (key, mut e) = (cstring(key), blank());
    let status = unsafe {
        sys::gamut_tree_set_array(tree, key.as_ptr(), dtype, values.as_ptr().cast(), values.len() as i64,
                                  shape.len() as c_int, shape.as_ptr(), &mut e)
    };
    check(status, &e);
}

// The numbers of the built-in nearest model (spec section 7.5): two stored
// points, each mach and then the two values of wall, and q at each.
fn nearest(tree: *mut sys::gamut_tree) {
    let (key, columns, mut e) = (cstring("columns"), [cstring("mach"), cstring("wall")], blank());
    let names = [columns[0].as_ptr(), columns[1].as_ptr()];
    check(unsafe { sys::gamut_tree_set_strings(tree, key.as_ptr(), names.as_ptr(), 2, &mut e) }, &e);
    put(tree, "widths", sys::GAMUT_INT64, &[1i64, 2], &[2]);
    put(tree, "lower", sys::GAMUT_FLOAT64, &[0.0, 200.0], &[2]);
    put(tree, "upper", sys::GAMUT_FLOAT64, &[1.0, 400.0], &[2]);
    put(tree, "x", sys::GAMUT_FLOAT64, &[0.5, 300.0, 300.0, 0.5, 400.0, 400.0], &[2, 3]);
    put(tree, "outputs/q", sys::GAMUT_FLOAT64, &[1.0, 2.0], &[2]);
}

// A model file: the parameter mach in [0, 1] and the array wall of two
// values in [200, 400], from which the model fit, of type `kind`, computes
// the scalar q; `numbers` gives the model's numbers.
fn write_model(path: &str, kind: &str, marking: Option<&str>, numbers: impl FnOnce(*mut sys::gamut_tree)) {
    let (path, writer, kind, fit, none) = (cstring(path), cstring("tests"), cstring(kind), cstring("fit"), cstring(""));
    let (mach, wall, q, condition) = (cstring("mach"), cstring("wall"), cstring("q"), cstring("condition"));
    let inputs = [mach.as_ptr(), wall.as_ptr()];
    let (mut f, mut tree, mut e) = (ptr::null_mut(), ptr::null_mut(), blank());
    unsafe {
        check(sys::gamut_create_model(path.as_ptr(), writer.as_ptr(), ptr::null(), ptr::null(), &mut f, &mut e), &e);
        if let Some(marking) = marking {
            check(sys::gamut_set_attribute(f, cstring("portion_marking").as_ptr(), cstring(marking).as_ptr(), &mut e),
                  &e);
        }
        check(sys::gamut_declare_parameter(f, mach.as_ptr(), condition.as_ptr(), cstring("1").as_ptr(),
                                           sys::GAMUT_FLOAT64, 1, 0.0, 1.0, none.as_ptr(), &mut e), &e);
        check(sys::gamut_declare_array(f, wall.as_ptr(), condition.as_ptr(), cstring("K").as_ptr(), 2,
                                       sys::GAMUT_FLOAT64, 1, 200.0, 400.0, &mut e), &e);
        check(sys::gamut_declare_result(f, q.as_ptr(), cstring("scalar").as_ptr(), cstring("W").as_ptr(),
                                        sys::GAMUT_FLOAT64, none.as_ptr(), none.as_ptr(), 0, 0.0, none.as_ptr(),
                                        none.as_ptr(), none.as_ptr(), none.as_ptr(), -1, fit.as_ptr(), q.as_ptr(),
                                        &mut e), &e);
        check(sys::gamut_tree_new(&mut tree, &mut e), &e);
        numbers(tree);
        check(sys::gamut_add_model(f, fit.as_ptr(), kind.as_ptr(), inputs.as_ptr(), 2, tree, none.as_ptr(), &mut e),
              &e);
        sys::gamut_tree_free(tree);
        check(sys::gamut_close(f, &mut e), &e);
    }
}

// wall's values, rows of two in C order, as a column of rows x 2.
fn wall(values: &[f64]) -> Column {
    Column::from(Array { shape: vec![values.len() / 2, 2], values: values.to_vec() })
}

// The core evaluates the built-in model: each row takes q at the stored
// point nearest it. An input outside its bounds is evaluated and reported
// (W4), and the answer, which keeps the inputs and the model's bounds,
// says by how much; it names the model file it was evaluated from.
#[test]
fn the_built_in_model_is_evaluated() -> Result<(), gamut::Error> {
    let dir = Folder::new("nearest");
    let (path, out) = (dir.path("nearest.gamut"), dir.path("answer.gamut"));
    write_model(&path, "nearest", None, nearest);
    let inputs = [("mach", Column::from(vec![0.5, 0.5])), ("wall", wall(&[310.0, 310.0, 390.0, 500.0]))];
    let (answer, warnings) = gamut::evaluate(&path, &inputs, &out)?;
    assert_eq!(answer.get_scalar("q", ..)?, [1.0, 2.0]);
    assert_eq!(answer.get_array::<f64>("wall", .., ..)?.values, [310.0, 310.0, 390.0, 500.0]);
    assert_eq!(answer.outside("wall", ..)?, [0.0, 0.0, 0.0, 100.0]);
    assert!(warnings.len() == 1 && warnings[0].starts_with("W4:"), "{warnings:?}");
    assert_eq!(answer.describe("")?["evaluated_from"], gamut::open(&path)?.describe("")?["file_id"]);
    Ok(())
}

// A model of a type the core does not run is refused with the type's name,
// since its software is not registered in Rust, and with no rule, since
// the file breaks none; the answer it would have made is not left behind.
// The model file itself reads. (Only the name tells this refusal from the
// core's when a model leaves its outputs unanswered, so no path here holds
// it.)
#[test]
fn a_type_not_built_in_is_refused() -> Result<(), gamut::Error> {
    let dir = Folder::new("not-built-in");
    let (path, out) = (dir.path("model.gamut"), dir.path("answer.gamut"));
    write_model(&path, "linear", None, |tree| put(tree, "slope", sys::GAMUT_FLOAT64, &[2.0], &[1]));
    let inputs = [("mach", Column::from(vec![0.5])), ("wall", wall(&[300.0, 300.0]))];
    let refused = gamut::evaluate(&path, &inputs, &out).err().unwrap();
    assert!(refused.rule().is_empty() && refused.message().contains("linear"), "{refused}");
    assert!(!Path::new(&out).exists());
    assert_eq!(gamut::open(&path)?.describe("models/fit")?["type"], "linear");
    assert!(gamut::validate(&path)?.ok);
    Ok(())
}

// Inputs reach the model exactly or not at all: an integer float64 would
// round (E4), a name the model does not read or an input left out (E2),
// an array given length x rows (E5); none leaves an answer. Integers a
// float64 holds exactly are taken, an int64 array's too.
#[test]
fn inputs_reach_the_model_exactly() -> Result<(), gamut::Error> {
    let dir = Folder::new("inputs");
    let (path, out) = (dir.path("nearest.gamut"), dir.path("answer.gamut"));
    write_model(&path, "nearest", None, nearest);
    let sideways = Column::from(Array { shape: vec![2, 3], values: vec![300.0; 6] });   // three rows of two
    let refusals = [
        ("E4", vec![("mach", Column::from(vec![(1i64 << 53) + 1])), ("wall", wall(&[300.0, 300.0]))]),
        ("E2", vec![("mach", vec![0.5].into()), ("wall", wall(&[300.0, 300.0])), ("material", vec!["steel"].into())]),
        ("E2", vec![("mach", vec![0.5].into())]),
        ("E5", vec![("mach", vec![0.5, 0.5, 0.5].into()), ("wall", sideways)]),
    ];
    for (rule, inputs) in refusals {
        assert_eq!(gamut::evaluate(&path, &inputs, &out).err().unwrap().rule(), rule, "{inputs:?}");
        assert!(!Path::new(&out).exists());
    }
    let whole = Array { shape: vec![1, 2], values: vec![300i64, 400] };
    let (answer, _) = gamut::evaluate(&path, &[("mach", vec![1i64].into()), ("wall", whole.into())], &out)?;
    assert_eq!(answer.get_parameter::<f64>("mach", ..)?, [1.0]);
    assert_eq!(answer.get_array::<f64>("wall", .., ..)?.values, [300.0, 400.0]);
    Ok(())
}

// A data file is no model: evaluating one is refused (E16), and leaves no
// answer.
#[test]
fn only_a_model_file_is_evaluated() -> Result<(), gamut::Error> {
    let dir = Folder::new("data");
    let (data, out) = (dir.path("data.gamut"), dir.path("answer.gamut"));
    let mut s = gamut::create(&data, "tests", "", "")?;
    s.declare_parameter("mach", "condition", "1")?;
    s.add_run(&[("mach", 0.5.into())], &[])?;
    s.close()?;
    assert_eq!(gamut::evaluate(&data, &[("mach", vec![0.5].into())], &out).err().unwrap().rule(), "E16");
    assert!(!Path::new(&out).exists());
    Ok(())
}

// A marked model's answer carries its marking, and the two show the notice
// once between them: the answer is known by the model it was evaluated
// from. No other test here opens a marked file, so none reaches the sink
// meanwhile.
#[test]
fn a_marked_model_and_its_answer_show_the_notice_once() -> Result<(), gamut::Error> {
    let dir = Folder::new("marked");
    let (path, out) = (dir.path("marked.gamut"), dir.path("answer.gamut"));
    write_model(&path, "nearest", Some("PLACEHOLDER-M"), nearest);
    let shown = std::sync::Arc::new(std::sync::Mutex::new(Vec::<String>::new()));
    let into = shown.clone();
    gamut::set_marking_notice(Some(Box::new(move |path, _| into.lock().unwrap().push(path.to_string()))));
    let evaluated = gamut::evaluate(&path, &[("mach", vec![0.5].into()), ("wall", wall(&[300.0, 300.0]))], &out);
    gamut::set_marking_notice(None);
    assert_eq!(evaluated?.0.describe("")?["portion_marking"], "PLACEHOLDER-M");
    assert_eq!(*shown.lock().unwrap(), [path]);
    Ok(())
}
