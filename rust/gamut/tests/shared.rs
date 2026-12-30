//! The calls that studies of both formats share, `gamut::study`: what is written is
//! read back as given, and what cannot be stored or answered is refused.

use std::collections::BTreeMap;
use std::panic::{catch_unwind, AssertUnwindSafe};
use std::path::Path;
use std::sync::{Arc, Mutex};

use gamut::study::{self, cells, node, row, row_id, rows, shape_id, Data, Entry, Mesh, Options, Reason, RunIds, Shapes, Values};
use gamut::Array;

struct Folder(std::path::PathBuf);

impl Folder {
    fn new(name: &str) -> Folder {
        let dir = std::env::temp_dir().join(format!("gamut-rust-shared-{name}-{}", std::process::id()));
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

// The message a call is refused with.
fn refused<T>(result: gamut::Result<T>) -> String {
    result.err().expect("not refused").to_string()
}

// The declaration of a design variable.
fn design(units: &str) -> [(&'static str, Entry); 2] {
    [("units", units.into()), ("role", "design".into())]
}

// Two triangles, their third coordinate moved.
fn wing(moved: f64, pressure: f64) -> Mesh {
    let mut m = Mesh {
        points: vec![0.0, 0.0, moved, 1.0, 0.0, moved, 0.0, 1.0, moved, 1.0, 1.0, moved],
        celltypes: vec![5, 5],
        cell_offsets: vec![0, 3, 6],
        cell_connectivity: vec![0, 1, 2, 1, 3, 2],
        ..Mesh::default()
    };
    m.cell_data.insert("pressure".into(), vec![pressure, pressure + 1.0].into());
    let velocity = Array { shape: vec![4, 2], values: (1..9).map(f64::from).collect() };
    m.point_data.insert("velocity".into(), velocity.into());
    m
}

#[test]
fn runs_in_both_formats() {
    let folder = Folder::new("runs");
    for format in ["gamut/1", "gamut/2"] {
        let one = format == "gamut/1";
        let (path, mesh) = (folder.path(&format.replace('/', "")), if one { "mesh" } else { "wing" });
        {
            let mut s = study::create_with_format(&path, format).unwrap();
            s.set("source", "tests").unwrap();
            s.set("title", "Wing").unwrap();
            let bounds = [("units", "degree".into()), ("role", "condition".into()), ("lower", 0.0.into()), ("upper", 9.0.into())];
            s.input("angle", &bounds).unwrap();
            s.input("count", &[("units", "1".into()), ("role", "design".into()), ("dtype", "int64".into())]).unwrap();
            s.result("cl", "1").unwrap();
            s.result("cl_std", &[("units", "1".into()), ("of", "cl".into()), ("statistic", "std".into())]).unwrap();
            s.result("pressure", &[("units", "Pa".into()), ("at", "cell".into())]).unwrap();
            s.result("velocity", &[("units", "m s-1".into()), ("at", "node".into()), ("vector", ["x", "y"].into())]).unwrap();
            s.label("status", &[("role", "status".into()), ("categories", ["converged"].into())]).unwrap();
            s.constant("area", 2.5, "m2").unwrap();
            s.mesh(mesh, &[("units", "m".into()), ("varies", "points".into())]).unwrap();
            s.note("solver", "a").unwrap();
            assert!(refused(s.input("mach", &[("unit", "1".into()), ("role", "design".into())])).contains("\"unit\" is none of"));
            let run = |k: i64| {
                [("angle", (1.0 + k as f64).into()), ("count", k.into()), ("status", "converged".into()),
                 ("cl", if k == 1 { if one { "unspecified" } else { "failed" }.into() } else { 0.5.into() }), ("cl_std", 0.1.into())]
            };
            for k in 0..3 {
                let m = wing(0.5 * k as f64, 10.0 * k as f64);
                assert_eq!(s.add_run(&run(k), &[("", &m)]).unwrap(), k);
            }
            assert!(refused(s.add_run(&run(0), &[])).contains("run 3"));
            let mut more = run(0).to_vec();
            more.push(("pressure", vec![1.0, 2.0].into()));
            assert!(refused(s.add_run(&more, &[("", &wing(0.0, 0.0))])).contains("given twice"));
            let mut m = wing(0.0, 0.0);
            m.cell_offsets.pop();
            assert!(refused(s.add_run(&run(0), &[("", &m)])).contains("cell_offsets"));
            let mut m = wing(0.0, 0.0);
            m.cell_data.insert("Normals".into(), vec![0.0, 0.0].into());
            s.add_run(&run(0), &[(mesh, &m)]).unwrap();
            assert!(s.remarks().len() == 1 && s.remarks()[0].contains("Normals"));
            s.close().unwrap();
            s.close().unwrap();
            assert!(refused(s.add_run(&run(0), &[])).contains("closed"));
        }
        let s = study::open(&path).unwrap();
        assert_eq!((s.format().as_str(), s.n_rows().unwrap(), s.row_ids().unwrap()), (format, 4, vec![0, 1, 2, 3]));
        assert_eq!(s.names("inputs").unwrap(), ["angle", "count"]);
        assert_eq!(s.values::<f64>("angle", ..).unwrap().values, [1.0, 2.0, 3.0, 1.0]);
        assert_eq!(s.values::<f64>("angle", row(1)).unwrap(), Array { shape: vec![], values: vec![2.0] });
        assert_eq!(s.values::<i64>("count", rows(&[2, 0])).unwrap().values, [2, 0]);
        assert_eq!(s.values::<f64>("count", row(2)).unwrap().values, [2.0]);
        assert!(refused(s.values::<i64>("cl", ..)).contains("float64"));
        assert!(refused(s.values::<f64>("status", ..)).contains("text"));
        assert_eq!(s.values::<String>("status", row(0)).unwrap().values, ["converged"]);
        assert_eq!(s.values::<f64>("area", ..).unwrap(), Array { shape: vec![], values: vec![2.5] });
        assert!(s.values::<f64>("cl", ..).unwrap()[1].is_nan());
        let why: Vec<_> = s.reasons("cl", ..).unwrap().values.into_iter().map(Reason::word).collect();
        assert_eq!(why, ["", if one { "unspecified" } else { "failed" }, "", ""]);
        assert_eq!(s.values::<f64>("pressure", ..).unwrap().shape, [4, 2]);
        let part = s.values::<f64>("pressure", rows(&[2, 1]).cells(&[1, 0])).unwrap();
        assert_eq!((part.shape, part.values), (vec![2, 2], vec![21.0, 20.0, 11.0, 10.0]));
        assert_eq!(s.values::<f64>("velocity", row(0).node(3)).unwrap().values, [7.0, 8.0]);
        assert_eq!(s.values::<f64>("pressure", rows(&[])).unwrap().shape, [0, 2]);

        let (m, want) = (s.mesh("", row(1)).unwrap(), wing(0.5, 10.0));
        assert_eq!((&m.points, m.dimensions, &m.celltypes), (&want.points, 3, &want.celltypes));
        assert_eq!((&m.cell_offsets, &m.cell_connectivity), (&want.cell_offsets, &want.cell_connectivity));
        assert_eq!((m.name.as_str(), m.units.as_str(), &m.cell_data), (mesh, "m", &want.cell_data));
        assert_eq!(m.point_data, want.point_data);
        assert!(s.mesh(mesh, row(1).without_data()).unwrap().cell_data.is_empty());

        let (angle, spread, held) = (s.describe("angle").unwrap(), s.describe("cl_std").unwrap(), s.describe(mesh).unwrap());
        assert_eq!((angle.role.as_deref(), angle.bounds), (Some("condition"), Some((0.0, 9.0))));
        let relation = spread.relation.unwrap();
        assert_eq!((relation.of.as_str(), relation.statistic.as_deref(), relation.q), ("cl", Some("std"), None));
        assert_eq!((held.varies.as_deref(), held.n_points, held.n_cells), (Some("points"), Some(4), Some(2)));
        assert_eq!(s.describe("velocity").unwrap().components, ["velocity_x", "velocity_y"]);
        let file = s.describe("").unwrap();
        assert_eq!((file.title.as_deref(), file.source.as_deref()), (Some("Wing"), Some("tests")));
        assert_eq!((file.kind.as_deref(), file.format.as_deref(), file.n_rows), (Some("study"), Some(format), Some(4)));
        assert_eq!((file.revision, file.parent_revision, file.model), (if one { None } else { Some(1) }, None, None));
        assert_eq!(s.notes().unwrap().into_iter().collect::<Vec<_>>(), [("solver".to_string(), Entry::from("a"))]);
        for (kind, want) in [
            ("results", &["cl", "cl_std", "pressure", "velocity_x", "velocity_y"][..]),
            ("other", &[]),
            ("labels", &["status"]),
            ("constants", &["area"]),
            ("meshes", &[mesh]),
            ("mesh_labels", &[]),
            ("axes", &[]),
            ("vectors", &["velocity"]),
            ("correspondences", &[]),
        ] {
            let mut names = s.names(kind).unwrap();
            names.sort();
            assert_eq!(names, want, "{kind}");
        }
        assert!(refused(s.names("quantities")).contains("quantities"));
        assert_eq!(s.to_string(), s.summary().unwrap());

        for (what, result) in [
            ("nope", s.values::<f64>("nope", ..)),
            ("9", s.values("cl", row(9))),
            ("cell", s.values("pressure", node(0))),
            ("not both", s.values("cl", row(0).row_id(0))),
            ("given twice", s.values("cl", row(0).row(1))),
            ("asked for with mesh", s.values("cl", shape_id(0))),
        ] {
            let said = refused(result);
            assert!(said.contains(what), "{said}");
        }
        assert!(refused(s.mesh("", ..)).contains("row"));
        assert!(refused(s.mesh("", rows(&[0]))).contains("one row"));
        assert!(refused(s.mesh("", cells(&[0]))).contains("whole"));
        // Several threads on one study.
        std::thread::scope(|scope| {
            for _ in 0..4 {
                scope.spawn(|| (0..20).for_each(|_| assert_eq!(s.values::<f64>("pressure", row(1)).unwrap()[0], 10.0)));
            }
        });
    }
}

#[test]
fn ids_shapes_and_studies_given_up() {
    let folder = Folder::new("ids");
    for format in ["gamut/1", "gamut/2"] {
        let path = folder.path("given-up");
        {
            let mut s = study::create_with_format(&path, format).unwrap();
            s.input("a", &design("1")).unwrap();
            s.add_run(&[("a", 1.0.into())], &[]).unwrap();
        }
        assert_eq!(
            study::open(&path)
                .unwrap()
                .values::<f64>("a", ..)
                .unwrap()
                .values,
            [1.]
        );
        let _ = std::fs::remove_file(&path);
    }
    let path = folder.path("ids");
    let mut s = study::create(&path).unwrap();
    s.result("pressure", &[("units", "Pa".into()), ("at", "cell".into())]).unwrap();
    s.mesh("wing", &[("units", "m".into()), ("varies", "points".into())]).unwrap();
    s.mesh_label("zone", &[("at", "cell".into()), ("categories", ["in", "out"].into())]).unwrap();
    let shape = |moved: f64, pressure: f64| {
        let mut m = wing(moved, pressure);
        m.point_data.clear();
        m.cell_data.insert("zone".into(), vec!["in", "out"].into());
        m
    };
    for (id, moved, shape_id) in [(30, 0.0, 7), (29, 1.0, 9), (28, 0.0, 7)] {
        let ids = RunIds { row_id: Some(id), shape_ids: &[("", shape_id)] };
        assert_eq!(s.add_run_as(&[], &[("", &shape(moved, id as f64))], &ids, &[]).unwrap(), id);
    }
    let ids = RunIds { row_id: Some(1), shape_ids: &[("", 7)] };
    assert!(refused(s.add_run_as(&[], &[("", &shape(5.0, 0.0))], &ids, &[])).contains("differs from the shape 7"));
    let ids = RunIds { row_id: Some(1), shape_ids: &[("tail", 7)] };
    assert!(refused(s.add_run_as(&[], &[("", &shape(0.0, 0.0))], &ids, &[])).contains("tail"));
    s.close().unwrap();
    let r = study::open(&path).unwrap();
    assert_eq!(r.format(), "gamut/2");
    assert_eq!((r.row_ids().unwrap(), r.find_rows(&[28]).unwrap()), (vec![30, 29, 28], vec![2]));
    assert_eq!(r.describe("wing").unwrap().n_shapes, Some(2));
    assert_eq!(r.mesh("wing", row_id(29)).unwrap().shape_id, Some(9));
    assert_eq!(r.mesh("wing", shape_id(9)).unwrap().points[2], 1.0);
    assert_eq!(r.values::<f64>("pressure", row_id(28)).unwrap().values, [28.0, 29.0]);
    let zone = r.values::<String>("zone", study::cell(1)).unwrap();
    assert_eq!((zone.shape, zone.values), (vec![], vec!["out".to_string()]));
}

// Why the values of a name are missing, or rows have no such mesh, in words.
fn why(s: &study::OpenStudy, name: &str) -> Vec<&'static str> {
    s.reasons(name, ..).unwrap().values.into_iter().map(Reason::word).collect()
}

// The notices about the files of one folder. The sink is that of the whole program, so
// the test that takes it is alone in doing so.
fn noticed(folder: &Folder, f: impl FnOnce()) -> Vec<String> {
    let said = Arc::new(Mutex::new(Vec::new()));
    let (to, of) = (said.clone(), folder.path(""));
    gamut::set_marking_notice(Some(Box::new(move |path: &str, text: &str| {
        if path.starts_with(&of) {
            to.lock().unwrap().push(text.to_owned());
        }
    })));
    f();
    gamut::set_marking_notice(None);
    let said = said.lock().unwrap().clone();
    said
}

#[test]
fn values_that_are_missing_say_why() {
    let folder = Folder::new("missing");
    let nan = f64::NAN;
    let declared = |path: &str| {
        let mut s = study::create_with_format(&folder.path(path), "gamut/2").unwrap();
        s.input("a", &design("1")).unwrap();
        s.result("cl", "1").unwrap();
        s.result("cp", &[("units", "1".into()), ("at", "node".into())]).unwrap();
        s.result("u", &[("units", "m s-1".into()), ("at", "node".into()), ("vector", ["x", "y"].into())]).unwrap();
        s.mesh("wing", "m").unwrap();
        s
    };
    let mut m = wing(0.0, 0.0);
    m.point_data.clear();
    m.cell_data.clear();
    let cp = vec![0.0, nan, 2.0, nan];
    let u = Array { shape: vec![4, 2], values: vec![0.0, 1.0, 2.0, 3.0, 4.0, nan, 6.0, 7.0] };
    let run = [("a", Data::from(1.0)), ("cl", nan.into()), ("cp", cp.clone().into()), ("u", u.clone().into())];
    let no_ids = RunIds::default();

    let mut s = declared("counted");
    let said = noticed(&folder, || {
        s.add_run(&run, &[("", &m)]).unwrap();
        s.add_run(&[("a", 2.0.into()), ("cl", 1.0.into()), ("cp", nan.into()), ("u", u.clone().into())], &[]).unwrap();
        s.close().unwrap();
    });
    assert_eq!(said.len(), 1, "{said:?}");
    assert!(said[0].contains("9 values of cl, cp and u are NaN without a reason, first in run 0"), "{said:?}");
    let r = study::open(&folder.path("counted")).unwrap();
    assert_eq!((why(&r, "cl"), why(&r, "cp")[..4].to_vec()), (vec!["unspecified", ""], vec!["", "unspecified", "", "unspecified"]));

    use Reason::{Failed, NotApplicable, Present, Withheld};
    let mut s = declared("told");
    let said = noticed(&folder, || {
        let each = vec![Present, Failed, Present, NotApplicable];
        let reasons = [("cl", "not applicable".into()), ("cp", each.into()), ("u", "not observed".into())];
        s.add_run_as(&run, &[("", &m)], &no_ids, &reasons).unwrap();
        let mut last = Array { shape: vec![4, 2], values: vec![Present; 8] };
        last.values[5] = Withheld;
        let mut on = m.clone();
        on.point_data.insert("cp".into(), cp.clone().into());
        let given = [run[0].clone(), ("cl", 2.0.into()), run[3].clone()];
        s.add_run_as(&given, &[("wing", &on)], &no_ids, &[("cp", "failed".into()), ("u", last.into())]).unwrap();
        s.close().unwrap();
    });
    assert_eq!(said, [""; 0]);
    let r = study::open(&folder.path("told")).unwrap();
    assert_eq!(r.reasons("cl", ..).unwrap().values, [NotApplicable, Present]);
    assert_eq!(why(&r, "cl"), ["not applicable", ""]);
    assert_eq!(why(&r, "cp"), ["", "failed", "", "not applicable", "", "failed", "", "failed"]);
    let of_u = r.reasons("u", node(2)).unwrap();
    assert_eq!((of_u.shape, of_u.values), (vec![2, 2], vec![Present, Reason::NotObserved, Present, Withheld]));
    assert!(r.values::<f64>("cp", row(0).node(1)).unwrap()[0].is_nan());

    let mut s = declared("refused");
    let turned = Array { shape: vec![2, 4], values: vec![Failed; 8] };
    let short = Array { shape: vec![4, 2], values: vec![Failed] };
    for (what, reasons) in [
        ("its reasons have none there", ("cp", vec![Present, Present, Present, Failed].into())),
        ("A missing value is NaN", ("cp", vec![Failed; 4].into())),
        ("its reasons are an array of 3 numbers and its values an array of 4 numbers", ("cp", vec![Failed; 3].into())),
        ("its reasons are an array of 2 x 4 and its values an array of 4 x 2", ("u", turned.into())),
        ("does not hold", ("u", short.into())),
        ("not \"lost\"", ("cp", "lost".into())),
        ("a is an input", ("a", "failed".into())),
        ("cq has reasons and is no declared result", ("cq", "failed".into())),
    ] {
        let said = refused(s.add_run_as(&run, &[("", &m)], &no_ids, &[reasons]));
        assert!(said.contains(what), "{said}");
    }
    let twice = [("cp", "failed".into()), ("cp", "withheld".into())];
    assert!(refused(s.add_run_as(&run, &[("", &m)], &no_ids, &twice)).contains("cp has reasons twice"));
    let mut input = run.clone();
    input[0].1 = nan.into();
    assert!(refused(s.add_run(&input, &[("", &m)])).contains("a holds NaN, and an input is a number"));
    let mut one = study::create_with_format(&folder.path("one"), "gamut/1").unwrap();
    one.result("cl", "1").unwrap();
    let said = refused(one.add_run_as(&[("cl", nan.into())], &[], &no_ids, &[("cl", "failed".into())]));
    assert!(said.contains("gamut/1 has no place for why a value is missing"), "{said}");

    // By column.
    let mut s = study::create_with_format(&folder.path("columns"), "gamut/2").unwrap();
    s.n_rows(2).unwrap();
    s.axis("k", &[("length", 2.into())]).unwrap();
    let on = [("units", "1".into()), ("axes", ["k"].into()), ("role", "result".into())];
    let two = Array { shape: vec![2, 2], values: vec![0.0, nan, nan, nan] };
    let said = noticed(&folder, || s.add_quantity("b", &on, &two, &[]).unwrap());
    assert!(said.is_empty(), "close says it of all: {said:?}");
    let each = Array { shape: vec![2, 2], values: vec![Present, Failed, Withheld, NotApplicable] };
    let said = noticed(&folder, || {
        s.add_quantity("c", &on, &two, "failed").unwrap();
        s.add_quantity("d", &on, &two, each.clone()).unwrap();
        let parts = [(vec![0.0, nan].into(), vec![]), (vec![nan, nan].into(), vec![Withheld, NotApplicable])];
        s.add_quantity_from("e", &on, parts, Some("failed")).unwrap();
        for (what, result) in [
            ("not \"lost\"", s.add_quantity("f", &on, &two, "lost")),
            ("its reasons have none there", s.add_quantity("f", &on, &two, &[Present, Present, Failed, Failed])),
            ("reasons have the shape", s.add_quantity("f", &on, &two, Array { shape: vec![1, 4], values: each.values.clone() })),
            ("a reason for each value", s.add_quantity("f", &on, &two, &[Failed])),
            ("an input is a number", s.add_quantity("f", &[("units", "1".into()), ("role", "design".into())], &vec![1.0, nan].into(), &[])),
        ] {
            let said = refused(result);
            assert!(said.contains(what), "{said}");
        }
        s.add_quantity("f", "1", &vec![1.0, nan].into(), "not applicable").unwrap();
    });
    assert_eq!(said, [""; 0]);
    let said = noticed(&folder, || s.close().unwrap());
    assert!(said.len() == 1 && said[0].contains("3 values of b are NaN without a reason, and stored"), "{said:?}");
    let r = study::open(&folder.path("columns")).unwrap();
    assert_eq!((why(&r, "b"), why(&r, "c")), (vec!["", "unspecified", "unspecified", "unspecified"], vec!["", "failed", "failed", "failed"]));
    assert_eq!((r.reasons("d", ..).unwrap(), why(&r, "e")), (each, vec!["", "failed", "withheld", "not applicable"]));
    assert_eq!(why(&r, "f"), ["", "not applicable"]);
}

#[test]
fn a_run_without_a_mesh_says_why() {
    let folder = Folder::new("no-mesh");
    let path = folder.path("runs");
    let varies = |what: &str| [("units", "m".into()), ("varies", what.into())];
    let declared = |path: &str, varies: Option<&str>| {
        let mut s = study::create_with_format(path, "gamut/2").unwrap();
        s.result("mass", "kg").unwrap();
        s.result("pressure", &[("units", "Pa".into()), ("mesh", "part".into()), ("at", "cell".into())]).unwrap();
        let mut entries = vec![("units", "m".into())];
        entries.extend(varies.map(|v| ("varies", v.into())));
        s.mesh("part", &entries).unwrap();
        s
    };
    let solved = |p: f64| {
        let mut m = wing(0.0, p);
        m.point_data.clear();
        m
    };
    let mass = |kg: f64| [("mass", Data::from(kg))];
    let mut s = declared(&path, Some("mesh"));
    // Nothing is known of the mesh yet.
    assert_eq!(s.add_run(&[("mass", "failed".into())], &[("", &"failed".into())]).unwrap(), 0);
    assert_eq!(s.add_run(&mass(2.0), &[("", &solved(5.0))]).unwrap(), 1);
    assert_eq!(s.add_run(&mass(3.0), &[("part", &"not observed".into())]).unwrap(), 2);
    assert_eq!(s.add_run(&mass(4.0), &[("", &"not applicable".into())]).unwrap(), 3);
    let both = Mesh { missing: "failed".into(), ..solved(0.0) };
    for (what, m) in [("not \"meshing failed\"", "meshing failed".into()), ("has no points", "".into()), ("give one of the two", both)] {
        let said = refused(s.add_run(&mass(1.0), &[("", &m)]));
        assert!(said.contains(what), "{said}");
    }
    let given = [("mass", 1.0.into()), ("pressure", vec![1.0, 2.0].into())];
    assert!(refused(s.add_run(&given, &[("", &"failed".into())])).contains("pressure is given, and the run has no part"));
    s.close().unwrap();
    let r = study::open(&path).unwrap();
    assert_eq!(why(&r, "part"), ["failed", "", "not observed", "not applicable"]);
    assert_eq!(r.reasons("part", row(2)).unwrap(), Array { shape: vec![], values: vec![Reason::NotObserved] });
    assert_eq!(r.values::<f64>("pressure", row(0)).unwrap().shape, [0]);
    assert_eq!(r.values::<f64>("pressure", row(1)).unwrap().values, [5.0, 6.0]);
    assert!(refused(r.mesh("part", row(0))).contains("row 0 has no part, for the reason \"failed\""));

    // Runs that share a shape share its reason.
    let mut s = declared(&folder.path("shared"), Some("mesh"));
    for (m, id) in [("failed".into(), 7), ("failed".into(), 7), (solved(1.0), 8)] {
        let ids = RunIds { shape_ids: &[("", id)], ..Default::default() };
        s.add_run_as(&mass(1.0), &[("", &m)], &ids, &[]).unwrap();
    }
    let ids = RunIds { shape_ids: &[("", 7)], ..Default::default() };
    let said = refused(s.add_run_as(&mass(1.0), &[("", &solved(1.0))], &ids, &[]));
    assert!(said.contains("the shape 7 has points in this run, and is \"failed\""), "{said}");
    s.close().unwrap();
    let r = study::open(&folder.path("shared")).unwrap();
    assert_eq!((why(&r, "part"), r.describe("part").unwrap().n_shapes), (vec!["failed", "failed", ""], Some(2)));

    for (varies, what) in [(None, "the same in every run"), (Some("points"), "Declare varies as \"mesh\"")] {
        let mut s = declared(&folder.path("same"), varies);
        assert!(refused(s.add_run(&mass(1.0), &[("", &"failed".into())])).contains(what));
    }
    let mut one = study::create_with_format(&folder.path("one"), "gamut/1").unwrap();
    one.mesh("mesh", &varies("mesh")).unwrap();
    assert!(refused(one.add_run(&[], &[("", &"failed".into())])).contains("gamut/1 has no place for a run without a mesh"));

    // By column, in a list or as they are made, also of points with two coordinates.
    let flat = Mesh {
        points: vec![0.0, 0.0, 1.0, 0.0, 0.0, 1.0],
        dimensions: 2,
        celltypes: vec![5],
        cell_offsets: vec![0, 3],
        cell_connectivity: vec![0, 1, 2],
        ..Mesh::default()
    };
    let all = ["failed".into(), flat.clone(), "withheld".into()];
    let which = Shapes::default();
    for made in [false, true] {
        let path = folder.path(&format!("columns-{made}"));
        let mut s = study::create_with_format(&path, "gamut/2").unwrap();
        s.n_rows(3).unwrap();
        if made {
            let counts = study::Counts { n_points: vec![0, 3, 0], n_cells: vec![0, 1, 0], n_corners: 3 };
            s.add_meshes_from("part", 3, |k| all[k].clone(), &varies("mesh"), &which, &counts).unwrap();
        } else {
            s.add_meshes("part", &all, &varies("mesh"), &which).unwrap();
        }
        assert!(refused(s.add_mesh("x", &"failed".into(), "m")).contains("all its shapes have the same points"));
        let moving = s.add_meshes("x", &["failed".into(), flat.clone(), flat.clone()], &varies("points"), &which);
        assert!(refused(moving).contains("have the same points"));
        let lost = s.add_meshes("x", &[flat.clone(), "lost".into(), flat.clone()], &varies("mesh"), &which);
        assert!(refused(lost).contains("not \"lost\""));
        s.add_meshes("none", &["failed".into(), "failed".into(), "failed".into()], &varies("mesh"), &which).unwrap();
        s.close().unwrap();
        let r = study::open(&path).unwrap();
        assert_eq!((why(&r, "part"), why(&r, "none")), (vec!["failed", "", "withheld"], vec!["failed"; 3]));
        assert_eq!((r.mesh("part", row(1)).unwrap().points, r.describe("part").unwrap().dimensions), (flat.points.clone(), Some(2)));
        assert_eq!(r.describe("none").unwrap().dimensions, Some(3));
    }
}

#[test]
fn fill_absent_results() -> gamut::Result<()> {
    use gamut::exchange::{append_files_with, Options};
    let folder = Folder::new("fill");
    let (a, b) = (folder.path("a"), folder.path("b"));
    for (path, row, name) in [(&a, 7, "lift"), (&b, 3, "drag")] {
        let mut s = study::create_with_format(path, "gamut/2")?;
        s.set_row_ids(&[row])?;
        let result = [("units", "N".into()), ("role", "result".into())];
        s.add_quantity(name, &result, &vec![1.0].into(), &[])?;
        s.close()?;
    }
    let options = Options::new().fill_missing_results();
    assert_eq!(append_files_with(&a, &[&b], &options)?, 1);
    let r = study::open(&a)?;
    assert_eq!(r.reasons("lift", ..)?.values, [Reason::Present, Reason::Unspecified]);
    assert_eq!(r.reasons("drag", ..)?.values, [Reason::Unspecified, Reason::Present]);
    Ok(())
}

#[test]
fn columns() {
    let folder = Folder::new("columns");
    let path = folder.path("columns");
    let units = |u: &str| ("units", u.into());
    let mut s = study::create_with_format(&path, "gamut/2").unwrap();
    s.set_row_ids(&[7, 3, 5]).unwrap();
    assert_eq!(s.row_ids().unwrap(), [7, 3, 5]);
    s.axis("frequency", &[("coordinates", vec![10.0, 20.0].into()), units("Hz")]).unwrap();
    s.axis("part", &[("labels", ["re", "im"].into())]).unwrap();
    s.add_mesh("wing", &wing(0.0, 0.0), &[units("m")]).unwrap();
    s.add_quantity("angle", &[units("degree"), ("role", "design".into())], &vec![1.0, 2.0, 3.0].into(), &[]).unwrap();
    let one_failed = [Reason::Present, Reason::Failed, Reason::Present];
    s.add_quantity("n", &[units("1")], &vec![1i64, 2, 3].into(), &[]).unwrap();
    s.add_quantity("cl", &[units("1"), ("role", "result".into())], &vec![1.0, f64::NAN, 3.0].into(), &one_failed).unwrap();
    let on = [units("Pa"), ("mesh", "wing".into()), ("at", "cell".into())];
    s.add_quantity_from("p", &on, (0..3).map(|k| (vec![k as f32, 0.5].into(), vec![])), None).unwrap();
    let spectrum = Array { shape: vec![3, 2, 2], values: (0..12).map(f64::from).collect() };
    s.add_quantity("spectrum", &[units("Pa"), ("axes", ["frequency", "part"].into())], &spectrum, &[]).unwrap();
    let varies = |what: &str| [("units", "m".into()), ("varies", what.into())];
    let which = Shapes { shape_ids: vec![40, 30], shape_of_row: vec![1, 0, 1] };
    s.add_meshes("jet", &[wing(0.0, 0.0), wing(1.0, 0.0)], &varies("mesh"), &which).unwrap();
    s.add_meshes_from("tail", 3, |k| wing(k as f64, 0.0), &varies("points"), &Shapes::default(), &Default::default()).unwrap();
    s.add_label("case", &["a", "a", "b"], &[("role", "group".into())]).unwrap();
    s.add_label_numbers("patch", &[4, 5], &[("mesh", "wing".into()), ("at", "cell".into())]).unwrap();
    let three: Array<f64> = vec![1.0, 2.0, 3.0].into();
    let infinite: Array<f64> = vec![1.0, f64::INFINITY, 3.0].into();
    for (what, result) in [
        ("infinity in row 1", s.add_quantity("x", &[units("1")], &infinite, &[])),
        ("rows", s.add_quantity::<f64>("x", &[units("1")], &vec![1.0, 2.0].into(), &[])),
        ("shape", s.add_quantity("x", &[units("1")], &Array { shape: vec![3], values: vec![1.0] }, &[])),
        ("a reason for each", s.add_quantity("x", &[units("1")], &three, &[Reason::Present])),
        ("add it first", s.add_quantity("x", &[units("1"), ("of", "cd".into()), ("statistic", "std".into())], &three, &[])),
        ("2 shapes for 3 rows", s.add_meshes("x", &[wing(0.0, 0.0), wing(1.0, 0.0)], &varies("points"), &Shapes::default())),
        ("column", s.add_run(&[], &[]).map(|_| ())),
    ] {
        let said = refused(result);
        assert!(said.contains(what), "{said}");
    }
    s.add_quantity("x", &[units("1")], &three, &[]).unwrap();
    s.close().unwrap();
    let r = study::open(&path).unwrap();
    assert_eq!(r.values::<f64>("angle", row_id(3)).unwrap().values, [2.0]);
    assert_eq!(r.data("p", row(2)).unwrap().values, Values::Float32(vec![2.0, 0.5]));
    assert_eq!(r.reasons("cl", ..).unwrap().values, one_failed);
    assert_eq!(r.values::<f64>("spectrum", row(1)).unwrap()[[1, 1]], 7.0);
    assert_eq!(r.values::<String>("part", ..).unwrap().values, ["re", "im"]);
    assert_eq!(r.mesh("jet", row(0)).unwrap().shape_id, Some(30));
    assert_eq!(r.mesh("tail", row(2)).unwrap().points[2], 2.0);
    assert_eq!(r.values::<i64>("patch", ..).unwrap().values, [4, 5]);
    assert_eq!(r.names("other").unwrap(), ["n", "p", "spectrum", "x"]);
}

#[test]
fn what_is_given_twice_is_refused() {
    let folder = Folder::new("twice");
    for format in ["gamut/1", "gamut/2"] {
        let mut s =
            study::create_with_format(&folder.path(&format.replace('/', "")), format).unwrap();
        let mesh = if format == "gamut/1" { "mesh" } else { "wing" };
        assert!(refused(s.input("a", &[("units", "1".into()), ("units", "m".into())])).contains("units is given twice"));
        s.input("a", &design("1")).unwrap();
        s.mesh(mesh, &[("units", "m".into()), ("varies", "points".into())]).unwrap();
        let (a, m) = ([("a", 1.0.into())], wing(0.0, 0.0));
        assert!(refused(s.add_run(&[("a", 1.0.into()), ("a", 2.0.into())], &[("", &m)])).contains("a is given twice"));
        assert!(refused(s.add_run(&a, &[(mesh, &m), (mesh, &m)])).contains("is given twice"));
        assert!(refused(s.add_run(&a, &[(mesh, &m), ("", &m)])).contains("is given twice"));
        let ids = RunIds { row_id: None, shape_ids: &[("", 7), ("", 8)] };
        assert!(refused(s.add_run_as(&a, &[("", &m)], &ids, &[])).contains("is given twice"));
        assert_eq!(s.add_run(&a, &[("", &m)]).unwrap(), 0);
        s.close().unwrap();
    }
}

#[test]
fn declarations_end_with_start_and_constants_keep_their_type() {
    let folder = Folder::new("declared");
    for format in ["gamut/1", "gamut/2"] {
        let mut wrong = study::create_with_format(&folder.path("wrong"), format).unwrap();
        let of = [("units", "1".into()), ("of", "cl".into()), ("statistic", "std".into())];
        wrong.result("cl_std", &of).unwrap();
        assert!(refused(wrong.start()).contains("cl"));

        let path = folder.path(&format.replace('/', ""));
        let mut s = study::create_with_format(&path, format).unwrap();
        assert!(refused(s.input("a", "1")).contains("a: say its role: \"design\" for what is built"));
        s.input("a", &design("1")).unwrap();
        let words = vec![("units", "m".into()), ("long_name", "Chord".into()), ("description", "at the root".into())];
        if format == "gamut/2" {
            s.constant("chord", 0.1f32, &words).unwrap();
        } else {
            assert!(refused(s.constant("chord", 0.1f32, &words)).contains("no place for a long_name"));
            s.constant("chord", 0.1f32, "m").unwrap();
        }
        s.constant("span", 0.1f32, &[("units", "m".into()), ("dtype", "float64".into())]).unwrap();
        s.constant("blades", 3, "1").unwrap();          // a number as any other: float64 unless asked
        s.constant("seed", 7, &[("units", "1".into()), ("dtype", "int64".into())]).unwrap();
        assert!(refused(s.constant("x", 1.0, &[("units", "1".into()), ("value", 2.0.into())])).contains("given twice"));
        s.note("solver", "a").unwrap();
        s.note("cells", 4_000_000_000).unwrap();
        s.note("cfl", 0.5).unwrap();
        s.start().unwrap();
        s.start().unwrap();
        assert!(refused(s.input("b", &design("1"))).contains('b'));
        s.add_run(&[("a", 1.0.into())], &[]).unwrap();
        s.close().unwrap();

        let r = study::open(&path).unwrap();
        assert_eq!(r.data("chord", ..).unwrap().values, Values::Float32(vec![0.1]));
        assert_eq!(r.data("span", ..).unwrap().values, Values::Float64(vec![f64::from(0.1f32)]));
        assert_eq!(r.data("blades", ..).unwrap().values, Values::Float64(vec![3.0]));
        assert_eq!(r.data("seed", ..).unwrap().values, Values::Int64(vec![7]));
        if format == "gamut/2" {
            let chord = r.describe("chord").unwrap();
            assert_eq!((chord.long_name.as_deref(), chord.description.as_deref()), (Some("Chord"), Some("at the root")));
        }
        let notes = r.notes().unwrap();
        assert_eq!((&notes["solver"], &notes["cells"]), (&Entry::from("a"), &Entry::Int(4_000_000_000)));
        assert_eq!(notes["cfl"], Entry::Float(0.5));
    }
}

#[test]
fn options_revisions_and_files_that_do_not_open() {
    let folder = Folder::new("opening");
    let all = Options::new().check_all().memory(1 << 28);
    let (one, two) = (folder.path("one"), folder.path("two"));
    for (path, format) in [(&one, "gamut/1"), (&two, "gamut/2")] {
        let mut s = study::create_with_format(path, format).unwrap();
        if format == "gamut/2" {
            for (key, value) in [("file_id", "cone"), ("revision", "2"), ("parent_revision", "1")] {
                s.set(key, value).unwrap();
            }
        }
        s.input("a", &design("1")).unwrap();
        s.add_run(&[("a", 1.0.into())], &[]).unwrap();
        s.close().unwrap();
    }
    assert!(refused(study::open_with(&one, &all)).contains("gamut/2"));
    assert_eq!(study::open_with(&two, &all).unwrap().values::<f64>("a", ..).unwrap().values, [1.0]);
    let r = study::open(&two).unwrap();
    let file = r.describe("").unwrap();
    assert_eq!((file.file_id.as_deref(), file.revision, file.parent_revision), (Some("cone"), Some(2), Some(1)));
    assert!(r.to_string().contains("cone revision 2"), "{r}");
    // A damaged file is refused as what it is, not as no gamut/1.
    let bytes = std::fs::read(&two).unwrap();
    std::fs::write(folder.path("cut"), &bytes[..bytes.len() / 2]).unwrap();
    assert!(refused(study::open(&folder.path("cut"))).contains("cut"));
    assert!(refused(study::open(&folder.path("nowhere"))).contains("nowhere"));
    assert!(refused(study::add_to(&folder.path("nowhere"))).contains("nowhere"));
    drop(r);
    let mut more = study::add_to(&two).unwrap();
    assert_eq!(more.row_ids().unwrap(), [0]);
    more.add_run(&[("a", 2.0.into())], &[]).unwrap();
    assert_eq!(more.row_ids().unwrap(), [0, 1]);
    more.close().unwrap();
    let both = study::open(&two).unwrap();
    assert_eq!(both.describe("").unwrap().revision, Some(3));
    assert_eq!(both.values::<f64>("a", ..).unwrap().values, [1.0, 2.0]);
}

#[test]
fn the_runs_of_a_member_share_its_shape() {
    let folder = Folder::new("group");
    for (format, varies) in [("gamut/1", "points"), ("gamut/1", "mesh"), ("gamut/2", "points"), ("gamut/2", "mesh")] {
        let one = format == "gamut/1";
        let path = folder.path(&format!("{}-{varies}", format.replace('/', "")));
        let shape = |member: &str| {
            let mut m = wing(f64::from(member.as_bytes()[0] - b'a'), 0.0);
            m.point_data.clear();
            m.cell_data.clear();
            if varies == "mesh" && member == "b" {
                m.points.truncate(9);
                m.celltypes.truncate(1);
                m.cell_offsets.truncate(2);
                m.cell_connectivity.truncate(3);
            }
            m
        };
        let run = |member: &str, alpha: f64| {
            [("alpha", Data::from(alpha)), ("member", member.into()), ("cp", vec![alpha; shape(member).n_points()].into())]
        };
        let mut s = study::create_with_format(&path, format).unwrap();
        s.input("alpha", &[("units", "degree".into()), ("role", "condition".into())]).unwrap();
        s.result("cp", &[("units", "1".into()), ("at", "node".into())]).unwrap();
        if one {
            s.label("member", &[("role", "group".into())]).unwrap();
        } else {
            s.label("member", &[("role", "group".into()), ("categories", ["c", "b", "a"].into())]).unwrap();
        }
        s.mesh("mesh", &[("units", "m".into()), ("varies", varies.into()), ("group", "member".into())]).unwrap();
        let mut order = vec!["b", "a", "b", "a"];
        for member in &order {
            s.add_run(&run(member, 1.0), &[("", &shape(member))]).unwrap();
        }
        let mut other = shape("a");
        other.points[0] = 1e-9;
        let ids = RunIds { shape_ids: &[("", 0)], ..Default::default() };
        for (what, result) in [
            (if one { "one geometry" } else { "one shape" }, s.add_run(&run("a", 2.0), &[("", &other)])),
            ("give the mesh of its member with every run", s.add_run(&run("a", 2.0), &[])),
            ("the label member says which shape each run has", s.add_run_as(&run("a", 2.0), &[("", &shape("a"))], &ids, &[])),
        ] {
            let said = refused(result);
            assert!(said.contains(what), "{said}");
        }
        s.close().unwrap();
        if one {
            let mut more = study::add_to(&path).unwrap();
            for member in ["b", "c"] {                      // a new member brings its shape
                more.add_run(&run(member, 2.0), &[("", &shape(member))]).unwrap();
                order.push(member);
            }
            assert!(refused(more.add_run(&run("a", 2.0), &[("", &other)])).contains("already has other geometry"));
            more.close().unwrap();
        }
        let r = study::open(&path).unwrap();
        let held = r.describe("mesh").unwrap();
        if !one {
            assert_eq!(r.describe("member").unwrap().without_rows, ["c"]);
        }
        assert_eq!((held.group.as_deref(), held.n_shapes), (Some("member"), Some(if one { 3 } else { 2 })));
        for (k, member) in order.iter().enumerate() {
            let (got, want) = (r.mesh("mesh", row(k)).unwrap(), shape(member));
            assert_eq!((got.points, got.cell_connectivity), (want.points, want.cell_connectivity));
        }
        assert!(gamut::validate(&path).unwrap().ok);
    }
}

#[test]
fn a_file_that_joins_two_studies_takes_notes() {
    use gamut::exchange::{self, Adding, Note, StudyView};
    let folder = Folder::new("notes");
    let write = |name: &str, ids: &[i64], notes: &[(&str, Entry)], from: Option<&str>| {
        let mut s = study::create_with_format(&folder.path(name), "gamut/2").unwrap();
        for (key, value) in notes {
            s.note(key, value.clone()).unwrap();
        }
        if let Some(from) = from {
            s.set("computed_from_version_id", from).unwrap();
        }
        s.set_row_ids(ids).unwrap();
        let x: Array<f64> = ids.iter().map(|&id| id as f64).collect::<Vec<_>>().into();
        s.add_quantity("a", &[("units", "1".into()), ("role", "design".into())], &x, &[]).unwrap();
        if from.is_some() {
            s.add_quantity("y", &[("units", "N".into()), ("role", "result".into())], &x, &[]).unwrap();
        }
        s.close().unwrap();
        exchange::open(&folder.path(name)).unwrap()
    };
    let notes = |all: &[(&str, Note)]| all.iter().map(|(k, v)| (k.to_string(), v.clone())).collect::<BTreeMap<_, _>>();
    let text = |t: &str| Note::Text(t.into());
    let joined = |base: &StudyView, more: &StudyView, to: &str, options: &Options| {
        base.create_revision_with(more, 2, &folder.path(to), options)
    };
    let base = write("base", &[0, 1], &[("solver", "v1".into()), ("tolerance", 0.5.into()), ("cores", 8.into())], None);
    let more = write("more", &[2, 3], &[("solver", "v2".into()), ("tolerance", 0.5.into())], None);
    let said = refused(joined(&base, &more, "no", &Options::new()));
    assert!(said.contains("of the file that is added says \"v2\", and that of the study \"v1\""), "{said}");
    let checked = notes(&[("checked_by", text("L"))]);
    assert!(refused(joined(&base, &more, "no", &Options::new().notes(&checked))).contains("says \"v2\""));
    let mut given = notes(&[("solver", text("v2 from run 2")), ("cores", Note::Int64(16)), ("cfl", Note::Float64(0.25))]);
    given.extend(checked);
    assert_eq!(joined(&base, &more, "two", &Options::new().notes(&given)).unwrap().0, 2);
    given.insert("tolerance".into(), Note::Float64(0.5));
    assert_eq!(exchange::open(&folder.path("two")).unwrap().notes().unwrap(), given);

    let version = study::open(&folder.path("base")).unwrap().describe("").unwrap().version_id;
    let late = write("late", &[1, 0], &[("solver", "C".into())], version.as_deref());
    let add = |options: &Options| base.add_results(&late, 2, &folder.path("loads"), &Adding::default(), options);
    assert!(refused(add(&Options::new())).contains("says \"C\""));
    add(&Options::new().notes(&notes(&[("solver", text("v1, loads by C"))]))).unwrap();
    let loads = study::open(&folder.path("loads")).unwrap();
    assert_eq!(loads.notes().unwrap()["solver"], Entry::from("v1, loads by C"));
    assert_eq!(loads.values::<f64>("y", ..).unwrap().values, [0.0, 1.0]);

    let elsewhere = base.create_with(&folder.path("no"), &Options::new().notes(&given));
    assert!(refused(elsewhere).contains("an option of a call that joins two studies"));
    assert!(refused(joined(&base, &more, "no", &Options::new().notes(&notes(&[("a\0b", text("x"))])))).contains("NUL"));
    assert!(!Path::new(&folder.path("no")).exists());
}

#[test]
fn a_mesh_keeps_its_units() {
    let folder = Folder::new("units");
    let mut s = study::create_with_format(&folder.path("mm"), "gamut/2").unwrap();
    s.result("cl", "1").unwrap();
    s.mesh("wing", "mm").unwrap();
    s.add_run(&[("cl", 1.0.into())], &[("", &wing(0.0, 0.0))]).unwrap();
    s.close().unwrap();
    let in_mm = study::open(&folder.path("mm")).unwrap().mesh("wing", ..).unwrap();
    for format in ["gamut/1", "gamut/2"] {
        let mut s =
            study::create_with_format(&folder.path(&format.replace('/', "")), format).unwrap();
        s.result("cl", "1").unwrap();
        s.mesh("mesh", "m").unwrap();
        let said = refused(s.add_run(&[("cl", 1.0.into())], &[("", &in_mm)]));
        assert!(said.contains("its points are in mm, and it is declared in m"), "{said}");
        s.add_run(&[("cl", 1.0.into())], &[("", &wing(0.0, 0.0))]).unwrap();
        s.close().unwrap();
    }
    let mut s = study::create_with_format(&folder.path("columns"), "gamut/2").unwrap();
    s.n_rows(1).unwrap();
    assert!(refused(s.add_mesh("wing", &in_mm, "m")).contains("in mm"));
    let varies = [("units", "m".into()), ("varies", "mesh".into())];
    assert!(refused(s.add_meshes("wing", std::slice::from_ref(&in_mm), &varies, &Shapes::default())).contains("in mm"));
    s.add_mesh("wing", &in_mm, "mm").unwrap();
    s.close().unwrap();
}

// A run that is refused here, before the core sees it whole, does not hold up the
// study, whose file can be finished after it.
#[test]
fn a_refused_run_leaves_the_study_to_be_finished() {
    let folder = Folder::new("refused");
    for format in ["gamut/1", "gamut/2"] {
        let path = folder.path(&format.replace('/', ""));
        let mut s = study::create_with_format(&path, format).unwrap();
        s.result("cl", "1").unwrap();
        s.result("pressure", &[("units", "Pa".into()), ("at", "cell".into())]).unwrap();
        s.mesh("mesh", "m").unwrap();
        s.mesh_label("zone", &[("at", "cell".into()), ("categories", ["in", "out"].into())]).unwrap();
        let good = || {
            let mut m = wing(0.0, 3.0);
            m.point_data.clear();
            m.cell_data.insert("zone".into(), vec!["in", "out"].into());
            m
        };
        let cl = |v: f64| [("cl", Data::from(v))];
        type Change = fn(&mut Mesh);
        let bad: [(&str, Change); 10] = [
            ("cell_offsets", |m| m.cell_offsets.truncate(2)),
            ("ID for every point", |m| m.point_ids = vec![1]),
            ("ID for every cell", |m| m.cell_ids = vec![1]),
            ("points x dimensions", |m| m.points.truncate(11)),
            ("points x dimensions", |m| m.dimensions = 0),
            ("mesh", |m| m.cell_connectivity[5] = 4),
            ("mesh", |m| m.cell_offsets[2] = 60),
            ("shape", |m| {
                m.cell_data.insert("pressure".into(), Data { shape: vec![2], values: Values::Float64(vec![1.0]), ..Data::default() });
            }),
            ("shape", |m| {
                let zone = Data { shape: vec![usize::MAX, 2], values: Values::Text(vec!["in".into()]), ..Data::default() };
                m.cell_data.insert("zone".into(), zone);
            }),
            ("NUL", |m| m.units = "m\0m".into()),
        ];
        for k in 0..2 {
            for (words, change) in &bad {
                let mut m = good();
                change(&mut m);
                let said = refused(s.add_run(&cl(1.0), &[("", &m)]));
                assert!(said.contains(words), "{said}");
            }
            let two = Data { shape: vec![2], values: Values::Float64(vec![1.0]), ..Data::default() };
            assert!(refused(s.add_run(&[("cl", two)], &[("", &good())])).contains("shape"));
            assert!(refused(s.add_run(&[("c\0l", 1.0.into())], &[("", &good())])).contains("NUL"));
            assert!(refused(s.add_run(&[("cl", vec!["failed", "failed"].into())], &[("", &good())])).contains("one category"));
            let ids = RunIds { row_id: None, shape_ids: &[("tail", 1)] };
            assert!(refused(s.add_run_as(&cl(1.0), &[("", &good())], &ids, &[])).contains("tail"));
            s.add_run(&cl(1.0 + f64::from(k)), &[("", &good())]).unwrap();
        }
        // One that is the last thing before the file is finished.
        assert!(refused(s.add_run(&[("c\0l", 1.0.into())], &[])).contains("NUL"));
        s.close().unwrap();
        let r = study::open(&path).unwrap();
        assert_eq!(r.values::<f64>("cl", ..).unwrap().values, [1.0, 2.0]);
        assert_eq!(r.values::<f64>("pressure", ..).unwrap().values, [3.0, 4.0, 3.0, 4.0]);
        assert_eq!(r.values::<String>("zone", ..).unwrap().values, ["in", "out"]);
    }
}

// Runs on a mesh that varies as said, each on another one where it does.
fn grow(s: &mut study::NewStudy, varies: Option<&str>, which: std::ops::Range<usize>) {
    for k in which {
        let x = k as f64;
        let mut m = wing(if varies.is_some() { x } else { 0.0 }, x);
        m.point_data.insert("velocity".into(), Array { shape: vec![4, 2], values: vec![x; 8] }.into());
        if varies == Some("mesh") && k % 2 == 1 {
            m.celltypes.truncate(1);
            m.cell_offsets.truncate(2);
            m.cell_connectivity.truncate(3);
            m.cell_data.insert("pressure".into(), vec![x].into());
        }
        let cl = if k == 3 { "unspecified".into() } else { x.into() };
        s.add_run(&[("a", x.into()), ("cl", cl), ("status", format!("s{k}").into())], &[("", &m)]).unwrap();
    }
}

#[test]
fn runs_are_added_to_a_study_that_is_there() {
    let folder = Folder::new("adding");
    for varies in [None, Some("points"), Some("mesh")] {
        let (grown, whole) = (folder.path("grown"), folder.path("whole"));
        let declared = |path: &str| {
            let _ = std::fs::remove_file(path);
            let mut s = study::create_with_format(path, "gamut/1").unwrap();
            s.input("a", &design("1")).unwrap();
            s.result("cl", "1").unwrap();
            s.result("pressure", &[("units", "Pa".into()), ("at", "cell".into())]).unwrap();
            s.result("velocity", &[("units", "m s-1".into()), ("vector", ["x", "y"].into()), ("at", "node".into())]).unwrap();
            s.label("status", &[("role", "status".into())]).unwrap();
            let mut mesh = vec![("units", "m".into()), ("dtype", "float64".into())];
            mesh.extend(varies.map(|v| ("varies", v.into())));
            s.mesh("mesh", &mesh).unwrap();
            s
        };
        let mut s = declared(&grown);
        grow(&mut s, varies, 0..2);
        s.close().unwrap();
        let mut more = study::add_to(&grown).unwrap();
        assert_ne!(refused(more.input("late", &design("1"))), "");
        grow(&mut more, varies, 2..3);
        assert!(refused(more.add_run(&[("a", 1.0.into())], &[])).contains("run 3"));
        if varies.is_none() {
            let run = [("a", 3.0.into()), ("cl", "unspecified".into()), ("status", "s3".into())];
            assert!(refused(more.add_run(&run, &[("", &wing(1.0, 0.0))])).contains("moved"));
            // The mesh is there.
            let velocity = Array { shape: vec![4, 2], values: vec![3.0; 8] };
            let mut run = run.to_vec();
            run.extend([("pressure", vec![3.0, 4.0].into()), ("velocity", velocity.into())]);
            assert_eq!(more.add_run(&run, &[]).unwrap(), 3);
        } else {
            grow(&mut more, varies, 3..4);
        }
        more.close().unwrap();
        grow(&mut declared(&whole), varies, 0..4);                 // not closed, and keeps its runs
        let (a, b) = (study::open(&grown).unwrap(), study::open(&whole).unwrap());
        assert_eq!(a.to_string().replace("grown", "whole"), b.to_string());
        assert_eq!(a.values::<f64>("a", ..).unwrap(), b.values::<f64>("a", ..).unwrap());
        assert_eq!(a.values::<String>("status", ..).unwrap().values, ["s0", "s1", "s2", "s3"]);
        assert!(a.values::<f64>("cl", row(3)).unwrap()[0].is_nan());
        for k in 0..4 {
            let (x, y) = (a.mesh("", row(k)).unwrap(), b.mesh("", row(k)).unwrap());
            assert_eq!(x, y);
            assert_eq!(x.point_data["velocity"].values, Values::Float64(vec![k as f64; 8]));
        }
        assert!(gamut::validate(&grown).unwrap().ok);
    }
}

#[test]
fn vectors_in_parts_and_a_panic_between_them() {
    let folder = Folder::new("vectors");
    let mut small = wing(1.0, 0.0);
    small.points.truncate(9);
    small.celltypes.truncate(1);
    small.cell_offsets.truncate(2);
    small.cell_connectivity.truncate(3);
    let mut s = study::create_with_format(&folder.path("v"), "gamut/2").unwrap();
    s.n_rows(2).unwrap();
    s.add_meshes("own", &[wing(0.0, 0.0), small], &[("units", "m".into()), ("varies", "mesh".into())], &Shapes::default()).unwrap();
    s.add_mesh("same", &wing(0.0, 0.0), "m").unwrap();
    let on = |mesh: &'static str| [("units", "m s-1".into()), ("mesh", mesh.into()), ("vector", ["x", "y"].into())];
    let part = |shape: &[usize], from: u8| {
        let n: usize = shape.iter().product();
        Array { shape: shape.to_vec(), values: (0..n).map(|k| f64::from(from) + k as f64).collect() }
    };
    let (four, three) = (part(&[4, 2], 0), part(&[3, 2], 10));
    let wrong = [(three.clone(), vec![]), (four.clone(), vec![])];
    assert!(refused(s.add_quantity_from("u", &on("own"), wrong, None)).contains("4 x 2"));
    // A panic of the caller's code goes on, and leaves the study as it was.
    let parts = (0..2).map(|k| if k == 0 { (part(&[4, 2], 0), vec![]) } else { panic!("the solver's") });
    assert!(catch_unwind(AssertUnwindSafe(|| s.add_quantity_from("u", &on("own"), parts, None))).is_err());
    let varies = [("units", "m".into()), ("varies", "points".into())];
    let shape = |k| if k == 0 { wing(0.0, 0.0) } else { panic!("the mesher's") };
    let (each, none) = (Shapes::default(), study::Counts::default());
    assert!(catch_unwind(AssertUnwindSafe(|| s.add_meshes_from("late", 2, shape, &varies, &each, &none))).is_err());

    let mut last = three.clone();
    last.values[5] = f64::NAN;
    let mut why = vec![Reason::Present; 6];
    why[5] = Reason::Failed;
    s.add_quantity_from("u", &on("own"), [(four.clone(), vec![]), (last, why.clone())], None).unwrap();
    let one = Array { shape: vec![1, 4, 2], values: four.values.clone() };
    s.add_quantity_from("v", &on("same"), [(one, vec![]), (four.clone(), vec![])], None).unwrap();
    s.close().unwrap();
    let r = study::open_with(&folder.path("v"), &Options::new().check_all()).unwrap();
    assert_eq!((r.names("vectors").unwrap(), r.names("meshes").unwrap()), (vec!["u".into(), "v".into()], vec!["own".to_string(), "same".into()]));
    assert_eq!(r.values::<f64>("u", row(0)).unwrap(), four);
    assert_eq!(r.values::<f64>("u", row(1)).unwrap().values[..5], three.values[..5]);
    assert_eq!(r.reasons("u", row(1)).unwrap().values, why);
    assert_eq!(r.values::<f64>("v", row(1)).unwrap(), four);
}

#[test]
fn points_have_the_type_declared() {
    let folder = Folder::new("points");
    for (dtype, want) in [("float32", f64::from(0.1f32)), ("float64", 0.1)] {
        let mut s = study::create_with_format(&folder.path(dtype), "gamut/1").unwrap();
        s.result("cl", "1").unwrap();
        s.mesh("mesh", &[("units", "m".into()), ("dtype", dtype.into()), ("varies", "points".into())]).unwrap();
        s.add_run(&[("cl", 1.0.into())], &[("", &wing(0.1, 0.0))]).unwrap();
        s.close().unwrap();
        assert_eq!(study::open(&folder.path(dtype)).unwrap().mesh("", row(0)).unwrap().points[2], want);
    }
    let mut s = study::create_with_format(&folder.path("x"), "gamut/2").unwrap();
    assert!(refused(s.mesh("wing", &[("units", "m".into()), ("dtype", "float32".into())])).contains("float64"));
}

// What is said on stderr where nobody would hear of it otherwise: this test runs
// itself in a process of its own, whose stderr it reads.
#[test]
fn a_study_that_is_never_closed_says_so() {
    let add = |path: String, format: &str| {
        let mut s = study::create_with_format(&path, format).unwrap();
        s.input("a", &design("1")).unwrap();
        s.add_run(&[("a", 1.0.into())], &[]).unwrap();
        s
    };
    if let Ok(folder) = std::env::var("GAMUT_TEST_NEVER_CLOSED") {
        let path = |name: &str| format!("{folder}/{name}");
        drop(add(path("lost"), "gamut/2"));
        drop(add(path("kept"), "gamut/1"));
        add(path("closed"), "gamut/2").close().unwrap();
        study::create_with_format(&path("empty"), "gamut/2").unwrap();
        add(path("moved"), "gamut/2").move_to(&path("elsewhere")).unwrap();
        study::create_with_format(&path("columns"), "gamut/2")
            .unwrap()
            .n_rows(1)
            .unwrap();
        // Its caller was told by close.
        let mut taken = add(path("taken"), "gamut/2");
        std::fs::write(path("taken"), "x").unwrap();
        refused(taken.close());
        return;
    }
    let folder = Folder::new("said");
    let out = std::process::Command::new(std::env::current_exe().unwrap())
        .args(["--exact", "a_study_that_is_never_closed_says_so", "--nocapture"])
        .env("GAMUT_TEST_NEVER_CLOSED", folder.path(""))
        .output()
        .unwrap();
    assert!(out.status.success());
    let said = String::from_utf8(out.stderr).unwrap();
    let lines: Vec<_> = said.lines().filter(|l| l.starts_with("gamut: ")).collect();
    assert_eq!(lines.len(), 4, "{said}");
    for name in ["lost", "elsewhere"] {
        assert!(
            said.contains(&format!("{name}\" is saved with the 1 run")),
            "{said}"
        );
        assert_eq!(
            study::open(&folder.path(name)).unwrap().row_ids().unwrap(),
            [0]
        );
    }
    assert!(
        said.contains("columns was not written") && said.contains("taken"),
        "{said}"
    );
}
