//! The calls that studies of both formats share, `gamut::study`: what is written is
//! read back as given, and what cannot be stored or answered is refused.

use std::path::Path;

use gamut::study::{self, cells, node, row, row_id, rows, shape_id, Mesh, Reason, RunIds, Shapes, Values};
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
            let mut s = study::create(&path, format).unwrap();
            if one {
                s.set("writer", "tests").unwrap();
            }
            s.set("title", "Wing").unwrap();
            let bounds = [("units", "degree".into()), ("role", "condition".into()), ("lower", 0.0.into()), ("upper", 9.0.into())];
            s.input("angle", &bounds).unwrap();
            s.input("count", &[("units", "1".into()), ("dtype", "int64".into())]).unwrap();
            s.result("cl", &[("units", "1".into())]).unwrap();
            s.result("cl_std", &[("units", "1".into()), ("of", "cl".into()), ("statistic", "std".into())]).unwrap();
            s.result("pressure", &[("units", "Pa".into()), ("at", "cell".into())]).unwrap();
            s.result("velocity", &[("units", "m s-1".into()), ("at", "node".into()), ("vector", ["x", "y"].into())]).unwrap();
            s.label("status", &[("role", "status".into()), ("categories", ["converged"].into())]).unwrap();
            s.constant("area", 2.5, "m2").unwrap();
            s.mesh(mesh, &[("units", "m".into()), ("varies", "points".into())]).unwrap();
            s.note("solver", "a").unwrap();
            assert!(refused(s.input("mach", &[("unit", "1".into())])).contains("\"unit\" is none of"));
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
        assert_eq!(s.about().unwrap()["title"], "Wing");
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
            let mut s = study::create(&path, format).unwrap();
            if format == "gamut/1" {
                s.set("writer", "tests").unwrap();
            }
            s.input("a", &[("units", "1".into())]).unwrap();
            s.add_run(&[("a", 1.0.into())], &[]).unwrap();
        }
        assert_eq!(Path::new(&path).exists(), format == "gamut/1");
        let _ = std::fs::remove_file(&path);
    }
    let path = folder.path("ids");
    let mut s = study::create(&path, "gamut/2").unwrap();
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
        assert_eq!(s.add_run_as(&[], &[("", &shape(moved, id as f64))], &ids).unwrap(), id);
    }
    let ids = RunIds { row_id: Some(1), shape_ids: &[("", 7)] };
    assert!(refused(s.add_run_as(&[], &[("", &shape(5.0, 0.0))], &ids)).contains("differs from the shape 7"));
    let ids = RunIds { row_id: Some(1), shape_ids: &[("tail", 7)] };
    assert!(refused(s.add_run_as(&[], &[("", &shape(0.0, 0.0))], &ids)).contains("tail"));
    s.close().unwrap();
    let r = study::open(&path).unwrap();
    assert_eq!((r.row_ids().unwrap(), r.find_rows(&[28]).unwrap()), (vec![30, 29, 28], vec![2]));
    assert_eq!(r.describe("wing").unwrap().n_shapes, Some(2));
    assert_eq!(r.mesh("wing", row_id(29)).unwrap().shape_id, Some(9));
    assert_eq!(r.mesh("wing", shape_id(9)).unwrap().points[2], 1.0);
    assert_eq!(r.values::<f64>("pressure", row_id(28)).unwrap().values, [28.0, 29.0]);
    let zone = r.values::<String>("zone", study::cell(1)).unwrap();
    assert_eq!((zone.shape, zone.values), (vec![], vec!["out".to_string()]));
}

#[test]
fn columns() {
    let folder = Folder::new("columns");
    let path = folder.path("columns");
    let units = |u: &str| ("units", u.into());
    let mut s = study::create(&path, "gamut/2").unwrap();
    s.row_ids(&[7, 3, 5]).unwrap();
    s.axis("frequency", &[("coordinates", vec![10.0, 20.0].into()), units("Hz")]).unwrap();
    s.axis("part", &[("labels", ["re", "im"].into())]).unwrap();
    s.add_mesh("wing", &wing(0.0, 0.0), &[units("m")]).unwrap();
    s.add_quantity("angle", &[units("degree"), ("role", "design".into())], &vec![1.0, 2.0, 3.0].into(), &[]).unwrap();
    let one_failed = [Reason::Present, Reason::Failed, Reason::Present];
    s.add_quantity("n", &[units("1")], &vec![1i64, 2, 3].into(), &[]).unwrap();
    s.add_quantity("cl", &[units("1"), ("role", "result".into())], &vec![1.0, f64::NAN, 3.0].into(), &one_failed).unwrap();
    let on = [units("Pa"), ("mesh", "wing".into()), ("at", "cell".into())];
    s.add_quantity_from("p", &on, (0..3).map(|k| (vec![k as f32, 0.5].into(), vec![]))).unwrap();
    let spectrum = Array { shape: vec![3, 2, 2], values: (0..12).map(f64::from).collect() };
    s.add_quantity("spectrum", &[units("Pa"), ("axes", ["frequency", "part"].into())], &spectrum, &[]).unwrap();
    let varies = |what: &str| [("units", "m".into()), ("varies", what.into())];
    let which = Shapes { shape_ids: vec![40, 30], shape_of_row: vec![1, 0, 1] };
    s.add_meshes("jet", &[wing(0.0, 0.0), wing(1.0, 0.0)], &varies("mesh"), &which).unwrap();
    s.add_meshes_from("tail", 3, |k| wing(k as f64, 0.0), &varies("points"), &Shapes::default(), &Default::default()).unwrap();
    s.add_label("case", &["a", "a", "b"], &[("role", "group".into())]).unwrap();
    s.add_label_numbers("patch", &[4, 5], &[("mesh", "wing".into()), ("at", "cell".into())]).unwrap();
    let three: Array<f64> = vec![1.0, 2.0, 3.0].into();
    let missing: Array<f64> = vec![1.0, f64::NAN, 3.0].into();
    for (what, result) in [
        ("Give reasons", s.add_quantity("x", &[units("1")], &missing, &[])),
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
