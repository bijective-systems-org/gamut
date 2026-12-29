//! Frames and reference values of gamut/2: the cases that they are for, run by run and
//! by column, read back; what is refused; a mesh from another study; and the calls of
//! `gamut::exchange`.

use std::collections::BTreeMap;

use gamut::exchange::{self, Collection, Frame, FrameComponent, SupportFrame};
use gamut::study::{self, row, Data, Entry, FrameEntries, Mesh, NewStudy, OpenStudy, Shapes};
use gamut::Array;

const BODY: &str = "x aft, y to starboard, z up, origin at the nose";

struct Folder(std::path::PathBuf);

impl Folder {
    fn new(name: &str) -> Folder {
        let dir = std::env::temp_dir().join(format!("gamut-rust-frames-{name}-{}", std::process::id()));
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

// That a call is refused with a message that has `words`.
#[track_caller]
fn refused<T>(words: &str, result: gamut::Result<T>) {
    let said = result.err().expect("not refused").to_string();
    assert!(said.contains(words), "{said}");
}

fn texts(list: &[&str]) -> Vec<String> {
    list.iter().map(|&s| s.to_owned()).collect()
}
fn map(pairs: &[(&str, &str)]) -> BTreeMap<String, String> {
    pairs.iter().map(|&(a, b)| (a.to_owned(), b.to_owned())).collect()
}
fn made_with() -> Entry {
    [("area", "sref"), ("dynamic_pressure", "q")].into()
}
fn vector_in(frame: &str, units: &str) -> Vec<(&'static str, Entry)> {
    vec![("units", units.into()), ("vector", ["x", "y", "z"].into()), ("frame", frame.into())]
}
fn component(direction: &str, frame: &str, made: Entry) -> Vec<(&'static str, Entry)> {
    vec![("units", "1".into()), ("component", direction.into()), ("frame", frame.into()), ("reference_values", made)]
}
fn with_input(path: &str, name: &str, units: &str, role: &str) -> NewStudy<'static> {
    let mut s = study::create_with_format(path, "gamut/2").unwrap();
    s.input(name, &[("units", units.into()), ("role", role.into())]).unwrap();
    s
}
fn triangle(points: &[f64], dimensions: usize) -> Mesh {
    Mesh {
        points: points.to_vec(),
        dimensions,
        celltypes: vec![5],
        cell_offsets: vec![0, 3],
        cell_connectivity: vec![0, 1, 2],
        ..Mesh::default()
    }
}
fn array(shape: &[usize], values: &[f64]) -> Data {
    Array { shape: shape.to_vec(), values: values.to_vec() }.into()
}

fn dot(a: [f64; 3], b: [f64; 3]) -> f64 {
    a[0] * b[0] + a[1] * b[1] + a[2] * b[2]
}
fn cross(a: [f64; 3], b: [f64; 3]) -> [f64; 3] {
    [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]]
}
// A vector in one row, or for the whole study.
fn at(s: &OpenStudy, name: &str, position: usize) -> [f64; 3] {
    let v = match s.describe(name).unwrap().at {
        Some(_) => s.values::<f64>(name, row(position)),
        None => s.values::<f64>(name, ..),
    };
    v.unwrap().values.try_into().unwrap()
}
#[track_caller]
fn near(a: [f64; 3], b: [f64; 3]) {
    assert!(a.iter().zip(b).all(|(a, b)| (a - b).abs() < 1e-9), "{a:?} {b:?}");
}

#[test]
fn forces_and_coefficients() {
    let folder = Folder::new("forces");
    let path = folder.path("force.gamut");
    let mut s = with_input(&path, "alpha", "degree", "design");
    s.frame("body", BODY).unwrap();
    s.result("force", &vector_in("body", "N")).unwrap();
    s.add_run(&[("alpha", 4.0.into()), ("force", vec![40.0, 0.0, 2800.0].into())], &[]).unwrap();
    s.add_run(&[("alpha", 6.0.into()), ("force", "failed".into())], &[]).unwrap();
    s.close().unwrap();
    let r = study::open(&path).unwrap();
    assert_eq!((r.names("frames").unwrap(), r.names("vectors").unwrap()), (texts(&["body"]), texts(&["force"])));
    assert_eq!(r.values::<f64>("force", ..).unwrap().shape, [2, 3]);
    assert_eq!(at(&r, "force", 0), [40.0, 0.0, 2800.0]);
    assert!(r.reasons("force", row(1)).unwrap().values.iter().all(|why| why.word() == "failed"));
    let (force, body) = (r.describe("force").unwrap(), r.describe("body").unwrap());
    assert_eq!((force.frame.as_deref(), force.directions, force.component), (Some("body"), texts(&["x", "y", "z"]), None));
    assert!(force.reference_values.is_empty());
    assert_eq!((body.name.as_str(), body.description.as_deref(), body.parent, body.origin), ("body", Some(BODY), None, None));
    assert!(body.frame_axes.is_empty() && body.cylindrical_axis.is_none());
    assert!(r.to_string().contains("one per row, along x, y, z of body"));
    refused("\"body\" is a frame, which has directions and no values", r.values::<f64>("body", ..));

    // Reference values need no frame.
    let path = folder.path("coefficient.gamut");
    let mut s = with_input(&path, "alpha", "degree", "design");
    s.input("q", &[("units", "Pa".into()), ("role", "condition".into())]).unwrap();
    s.constant("sref", 12.5, "m2").unwrap();
    s.result("cl", &[("units", "1".into()), ("reference_values", made_with())]).unwrap();
    s.add_run(&[("alpha", 4.0.into()), ("q", 520.0.into()), ("cl", 0.43.into())], &[]).unwrap();
    s.close().unwrap();
    let r = study::open(&path).unwrap();
    assert_eq!(r.describe("cl").unwrap().reference_values, map(&[("area", "sref"), ("dynamic_pressure", "q")]));
    assert!(r.names("frames").unwrap().is_empty() && r.to_string().contains("one per row; made with area sref, dynamic_pressure q"));
}

// A wind tunnel model with z down.
#[test]
fn a_balance_and_its_moments() {
    let folder = Folder::new("balance");
    let path = folder.path("balance.gamut");
    let (force, place, center) = ([-5.0, 2.0, -80.0], [-0.55, 0.01, 0.0], [-0.5, 0.0, 0.0]);
    let moment = cross([place[0] - center[0], place[1] - center[1], place[2] - center[2]], force);
    let mut s = with_input(&path, "alpha", "degree", "design");
    s.frame("model", &[("description", "x forward, y to starboard, z down, origin at the nose".into())]).unwrap();
    s.input("q", &[("units", "Pa".into()), ("role", "condition".into())]).unwrap();
    for (name, value, units) in [("sref", 0.3, "m2"), ("cref", 0.2, "m"), ("bref", 1.5, "m")] {
        s.constant(name, value, units).unwrap();
    }
    s.constant("balance_center", center, &vector_in("model", "m")).unwrap();
    s.result("force", &vector_in("model", "N")).unwrap();
    let mut about = vector_in("model", "N m");
    about.push(("reference_values", [("moment_center", "balance_center")].into()));
    s.result("moment", &about).unwrap();
    s.result("cn", &component("-z", "model", made_with())).unwrap();
    let with_length = |length| [("area", "sref"), ("dynamic_pressure", "q"), ("moment_center", "balance_center"), ("length", length)];
    s.result("pitching", &component("y", "model", with_length("cref").into())).unwrap();
    s.result("yawing", &component("z", "model", with_length("bref").into())).unwrap();
    let run = [("alpha", 4.0.into()), ("q", 900.0.into()), ("force", force.to_vec().into()), ("moment", moment.to_vec().into()),
               ("cn", (80.0 / 270.0).into()), ("pitching", (moment[1] / 54.0).into()), ("yawing", (moment[2] / 405.0).into())];
    s.add_run(&run, &[]).unwrap();
    s.close().unwrap();
    let r = study::open(&path).unwrap();
    let there = at(&r, "moment", 0);
    let arm = cross(at(&r, &r.describe("moment").unwrap().reference_values["moment_center"], 0), at(&r, "force", 0));
    near([there[0] + arm[0], there[1] + arm[1], there[2] + arm[2]], cross(place, force));
    assert_eq!(r.names("vectors").unwrap(), ["force", "moment", "balance_center"]);
    let cn = r.describe("cn").unwrap();
    assert_eq!((cn.component.as_deref(), cn.vector, cn.directions.len()), (Some("-z"), None, 0));
    assert_eq!(r.describe("yawing").unwrap().reference_values["length"], "bref");
    assert_eq!(r.values::<f64>("balance_center", ..).unwrap(), Array { shape: vec![3], values: center.to_vec() });
}

fn wind_axes(alpha: f64, beta: f64) -> ([f64; 3], [f64; 3]) {
    let (a, b) = (alpha.to_radians(), beta.to_radians());
    ([a.cos() * b.cos(), -b.sin(), a.sin() * b.cos()], [-a.sin(), 0.0, a.cos()])
}

#[test]
fn axes_that_turn_with_the_run() {
    let folder = Folder::new("wind");
    let points = [(0.0, 0.0), (4.0, 0.0), (8.0, 3.0)];
    let force = [12.0, 3.0, 150.0];
    let wind = [("parent", "body".into()), ("origin", "same".into()),
                ("axes", [("x", "drag_direction"), ("z", "lift_direction")].into())];
    let by_run = folder.path("wind.gamut");
    let mut s = with_input(&by_run, "alpha", "degree", "design");
    s.frame("wind", &wind).unwrap();
    s.frame("body", BODY).unwrap();
    s.input("beta", &[("units", "degree".into()), ("role", "condition".into())]).unwrap();
    s.input("q", &[("units", "Pa".into()), ("role", "condition".into())]).unwrap();
    s.constant("sref", 12.5, "m2").unwrap();
    s.result("force", &vector_in("body", "N")).unwrap();
    s.result("cd", &component("x", "wind", made_with())).unwrap();
    s.result("cl", &component("z", "wind", made_with())).unwrap();
    let (mut drags, mut lifts, mut cds, mut cls) = (vec![], vec![], vec![], vec![]);
    for (alpha, beta) in points {
        let (drag, lift) = wind_axes(alpha, beta);
        let run = |lift_direction: Vec<f64>| {
            [("alpha", alpha.into()), ("beta", beta.into()), ("q", 500.0.into()), ("force", force.to_vec().into()),
             ("cd", (dot(force, drag) / 6250.0).into()), ("cl", (dot(force, lift) / 6250.0).into()),
             ("drag_direction", drag.to_vec().into()), ("lift_direction", lift_direction.into())]
        };
        // An angle in place of a direction, and one that is along the other axis.
        refused("wind: its z axis, \"lift_direction\", has the length", s.add_run(&run(vec![0.0, 0.0, alpha + 4.0]), &[]));
        refused("wind: its x and z axes are not perpendicular", s.add_run(&run(drag.to_vec()), &[]));
        refused("lift_direction is missing; it is the z axis of wind", s.add_run(&run(lift.to_vec())[..7], &[]));
        s.add_run(&run(lift.to_vec()), &[]).unwrap();
        drags.extend(drag);
        lifts.extend(lift);
        cds.push(dot(force, drag) / 6250.0);
        cls.push(dot(force, lift) / 6250.0);
    }
    s.close().unwrap();

    let by_column = folder.path("wind_by_column.gamut");
    let mut s = study::create_with_format(&by_column, "gamut/2").unwrap();
    s.n_rows(3).unwrap();
    s.constant("sref", 12.5, "m2").unwrap();
    let column = |mut entries: Vec<(&'static str, Entry)>| {
        entries.push(("role", "result".into()));
        entries
    };
    let of = |values: &[f64]| Array { shape: vec![3, 3], values: values.to_vec() };
    s.add_quantity("alpha", &[("units", "degree".into()), ("role", "design".into())], &vec![0.0, 4.0, 8.0].into(), &[]).unwrap();
    refused("\"body\" is not declared as a frame", s.add_frame("wind", &wind));
    s.add_frame("body", BODY).unwrap();
    s.add_frame("wind", &wind).unwrap();
    refused("already", s.add_frame("wind", &wind));
    s.add_quantity("beta", &[("units", "degree".into()), ("role", "condition".into())], &vec![0.0, 0.0, 3.0].into(), &[]).unwrap();
    s.add_quantity("q", &[("units", "Pa".into()), ("role", "condition".into())], &vec![500.0; 3].into(), &[]).unwrap();
    s.add_quantity("cd", &column(component("x", "wind", made_with())), &cds.into(), &[]).unwrap();
    s.add_quantity("force", &column(vector_in("body", "N")), &of(&force.repeat(3)), &[]).unwrap();
    let mut twice = drags.clone();
    twice[3..6].iter_mut().for_each(|x| *x *= 2.0);
    let direction = vector_in("body", "1");
    refused("row ID 1: its x axis", s.add_quantity("drag_direction", &direction, &of(&twice), &[]));
    refused("drag_direction is the x axis of wind, so it is a vector", s.add_quantity("drag_direction", "1", &vec![1.0; 3].into(), &[]));
    s.add_quantity("drag_direction", &direction, &of(&drags), &[]).unwrap();
    refused("its z axis is \"lift_direction\", and the study has no vector of that name", s.close());
    s.add_quantity("lift_direction", &direction, &of(&lifts), &[]).unwrap();
    s.add_quantity("cl", &column(component("z", "wind", made_with())), &cls.into(), &[]).unwrap();
    s.close().unwrap();

    for path in [by_run, by_column] {
        let r = study::open(&path).unwrap();
        let (frame, cl) = (r.describe("wind").unwrap(), r.describe("cl").unwrap());
        assert_eq!((frame.parent.as_deref(), frame.origin.as_deref(), frame.axes.len()), (Some("body"), Some("same"), 0));
        assert_eq!(frame.frame_axes, map(&[("x", "drag_direction"), ("z", "lift_direction")]));
        assert_eq!((cl.frame.as_deref(), cl.component.as_deref()), (Some("wind"), Some("z")));
        // The directions that nobody declared are one per row, neither input nor result.
        assert_eq!((r.names("other").unwrap().len(), r.describe("drag_direction").unwrap().role), (6, None));
        let q = r.values::<f64>(&cl.reference_values["dynamic_pressure"], ..).unwrap();
        let area = r.values::<f64>(&cl.reference_values["area"], ..).unwrap()[0];
        for (k, stored) in r.values::<f64>("cl", ..).unwrap().values.into_iter().enumerate() {
            let there = dot(at(&r, "force", k), at(&r, &frame.frame_axes["z"], k)) / (area * q[k]);
            assert!((there - stored).abs() < 1e-12);
        }
        assert!(r.to_string().contains("wind  in body, same origin, x along drag_direction, z along lift_direction, y is z cross x"));
    }
}

#[test]
fn bodies_that_move_and_axes_that_are_fixed() {
    let folder = Folder::new("move");
    let path = folder.path("store.gamut");
    let mut s = with_input(&path, "time", "s", "time");
    s.frame("aircraft", BODY).unwrap();
    s.frame("store", &[("parent", "aircraft".into()), ("origin", "store_position".into()),
                       ("axes", [("x", "store_x"), ("y", "same"), ("z", "store_z")].into())]).unwrap();
    s.mesh("skin", &[("units", "m".into()), ("frame", "store".into())]).unwrap();
    s.result("store_position", &vector_in("aircraft", "m")).unwrap();
    s.result("pressure", &[("units", "Pa".into()), ("at", "node".into())]).unwrap();
    let skin = triangle(&[0.0, 0.0, 0.0, 2.0, 0.0, 0.0, 1.0, 0.2, 0.0], 3);
    for t in [0.0, 0.1] {
        let (sine, cosine) = f64::sin_cos(0.3 * t);
        s.add_run(&[("time", t.into()), ("store_position", vec![5.0, 2.0, -1.0 - 4.9 * t * t].into()),
                    ("store_x", vec![cosine, 0.0, -sine].into()), ("store_z", vec![sine, 0.0, cosine].into()),
                    ("pressure", vec![1.0; 3].into())], &[("", &skin)]).unwrap();
    }
    s.close().unwrap();
    let r = study::open(&path).unwrap();
    let (told, store) = (r.describe("skin").unwrap(), r.describe("store").unwrap());
    assert_eq!((told.frame.as_deref(), told.coordinates, told.varies), (Some("store"), texts(&["x", "y", "z"]), None));
    let m = r.mesh("", row(1)).unwrap();
    assert_eq!((m.frame.as_str(), &m.coordinates, &m.points), ("store", &texts(&["x", "y", "z"]), &skin.points));
    assert!(m.point_data["pressure"].directions.is_empty() && m.point_data["pressure"].frame.is_empty());
    assert_eq!(r.mesh("skin", ..).unwrap().frame, "store");
    let (origin, x) = (at(&r, store.origin.as_deref().unwrap(), 1), at(&r, &store.frame_axes["x"], 1));
    let (sine, cosine) = 0.03f64.sin_cos();
    near([origin[0] + 2.0 * x[0], origin[1] + 2.0 * x[1], origin[2] + 2.0 * x[2]], [5.0 + 2.0 * cosine, 2.0, -1.049 - 2.0 * sine]);

    let path = folder.path("elevator.gamut");
    let mut s = with_input(&path, "deflection", "degree", "design");
    s.frame("body", "x aft, y to starboard, z up").unwrap();
    s.frame("elevator", &[("parent", "body".into()), ("origin", ([6.0, 0.0, 0.5], "m").into()),
                          ("axes", [("x", "elevator_chord"), ("y", "same")].into())]).unwrap();
    let fixed = [("x", [1.0, 0.0, 0.0]), ("y", [0.0, 0.0, 1.0]), ("z", [0.0, -1.0, 0.0])];
    s.frame("fin", &[("parent", "body".into()), ("axes", fixed.into())]).unwrap();
    let mut hinge = component("y", "elevator", [("moment_center", "elevator_origin")].into());
    hinge[0].1 = "N m".into();
    s.result("hinge_moment", &hinge).unwrap();
    for d in [-10.0f64, 0.0, 10.0] {
        let (sine, cosine) = d.to_radians().sin_cos();
        s.add_run(&[("deflection", d.into()), ("elevator_chord", vec![cosine, 0.0, -sine].into()), ("hinge_moment", (-3.0 * d).into())], &[]).unwrap();
    }
    s.close().unwrap();
    let r = study::open(&path).unwrap();
    assert_eq!((at(&r, "elevator_origin", 0), at(&r, "fin_y_axis", 0)), ([6.0, 0.0, 0.5], [0.0, 0.0, 1.0]));
    assert_eq!(r.describe("elevator_origin").unwrap().units.as_deref(), Some("m"));
    assert_eq!((r.describe("elevator").unwrap().origin.as_deref(), r.describe("fin").unwrap().origin), (Some("elevator_origin"), None));

    // Velocities along r and theta of a frame that turns.
    let path = folder.path("blade.gamut");
    let mut s = with_input(&path, "time", "s", "time");
    s.frame("casing", &[("cylindrical_axis", "x".into())]).unwrap();
    s.frame("rotor", &[("parent", "casing".into()), ("origin", "same".into()), ("cylindrical_axis", "x".into()),
                       ("description", "turns with the blades".into()),
                       ("axes", [("x", "same"), ("y", "rotor_y"), ("z", "rotor_z")].into())]).unwrap();
    s.input("speed", &[("units", "rad/s".into()), ("role", "condition".into())]).unwrap();
    s.mesh("blade", &[("units", "m".into()), ("frame", "rotor".into())]).unwrap();
    let field = [("units", "m/s".into()), ("mesh", "blade".into()), ("at", "node".into()), ("vector", ["r", "theta", "x"].into()),
                 ("frame", "rotor".into())];
    s.result("w", &field).unwrap();
    s.result("c", &field).unwrap();
    let w = [0.0, -100.0, 150.0].repeat(3);
    let c: Vec<f64> = [0.5, 0.6, 0.7].iter().flat_map(|radius| [0.0, -100.0 + 800.0 * radius, 150.0]).collect();
    for t in [0.0, 0.001] {
        let (sine, cosine) = f64::sin_cos(800.0 * t);
        s.add_run(&[("time", t.into()), ("speed", 800.0.into()), ("rotor_y", vec![0.0, cosine, sine].into()),
                    ("rotor_z", vec![0.0, -sine, cosine].into()), ("w", array(&[3, 3], &w)), ("c", array(&[3, 3], &c))],
                  &[("", &triangle(&[0.0, 0.5, 0.0, 0.0, 0.0, 0.6, 0.1, 0.7, 0.0], 3))]).unwrap();
    }
    s.close().unwrap();
    let r = study::open(&path).unwrap();
    let (along, rotor) = (r.describe("w").unwrap(), r.describe("rotor").unwrap());
    assert_eq!((along.directions, along.components), (texts(&["r", "theta", "x"]), texts(&["w_r", "w_theta", "w_x"])));
    assert_eq!((rotor.cylindrical_axis.as_deref(), rotor.description.as_deref()), (Some("x"), Some("turns with the blades")));
    let there = r.mesh("blade", row(1)).unwrap().point_data.remove("c").unwrap();
    assert_eq!((there.frame.as_str(), &there.directions), ("rotor", &texts(&["r", "theta", "x"])));
    assert_eq!(there.read::<f64>().unwrap().values, c);
}

#[test]
fn meshes_with_two_coordinates() {
    let folder = Folder::new("sections");
    let path = folder.path("sections.gamut");
    let wall = triangle(&[0.0, 1.0, 1.0, 1.0, 1.0, 2.0], 2);
    let section = triangle(&[0.0, 0.0, 1.0, 0.0, 0.3, 0.1], 2);
    let turned = Mesh { frame: "duct".into(), coordinates: texts(&["x", "r"]), ..wall.clone() };
    let mut s = with_input(&path, "mach", "1", "design");
    s.frame("duct", &[("cylindrical_axis", "x".into())]).unwrap();
    s.frame("body", "x aft, y to starboard, z up").unwrap();
    let placed = [("units", "m".into()), ("frame", "duct".into()), ("coordinates", ["r", "x"].into())];
    s.mesh("wall", &placed).unwrap();
    s.mesh("section", &[("units", "m".into()), ("frame", "body".into()), ("coordinates", ["x", "z"].into()), ("varies", "points".into())]).unwrap();
    s.result("v", &[("units", "m/s".into()), ("mesh", "wall".into()), ("at", "node".into()), ("vector", ["r", "x"].into())]).unwrap();
    s.result("lone", &[("units", "Pa".into()), ("mesh", "section".into()), ("at", "node".into()), ("component", "x".into()),
                       ("frame", "body".into())]).unwrap();
    let run = [("mach", 0.3.into()), ("v", array(&[3, 2], &[2.0; 6])), ("lone", vec![1.0, 2.0, 3.0].into())];
    s.add_run(&run, &[("wall", &wall), ("section", &section)]).unwrap();
    refused("wall is along x and r where it comes from, and is declared along r and x",
            s.add_run(&run, &[("wall", &turned), ("section", &section)]));
    s.close().unwrap();
    let r = study::open(&path).unwrap();
    assert_eq!(r.describe("wall").unwrap().coordinates, ["r", "x"]);
    // What names no frame is along the coordinates of its mesh, and so of its frame.
    assert_eq!((r.describe("v").unwrap().frame.as_deref(), r.describe("v_r").unwrap().component.as_deref()), (Some("duct"), Some("r")));
    let back = r.mesh("section", row(0)).unwrap();
    assert_eq!((back.frame.as_str(), &back.coordinates), ("body", &texts(&["x", "z"])));
    assert_eq!((back.point_data["lone"].frame.as_str(), &back.point_data["lone"].directions), ("body", &texts(&["x"])));

    let path = folder.path("by_column.gamut");
    let mut s = study::create_with_format(&path, "gamut/2").unwrap();
    s.n_rows(2).unwrap();
    refused("wall: \"duct\" is not declared as a frame", s.add_mesh("wall", &wall, &placed));
    s.add_frame("duct", &[("cylindrical_axis", "x".into()), ("description", "the outlet at x = 1".into())]).unwrap();
    refused("say which of duct", s.add_mesh("wall", &wall, &placed[..2]));
    refused("never negative", s.add_mesh("wall", &triangle(&[1.0, 0.0, 1.0, 1.0, -2.0, 1.0], 2), &placed));
    refused("wall is along x and r where it comes from", s.add_mesh("wall", &turned, &placed));
    s.add_mesh("wall", &wall, &placed).unwrap();
    let mut moving = placed.to_vec();
    moving.push(("varies", "points".into()));
    refused("moving is along x and r where it comes from", s.add_meshes("moving", &[wall.clone(), turned], &moving, &Shapes::default()));
    s.add_meshes("moving", &[wall.clone(), wall.clone()], &moving, &Shapes::default()).unwrap();
    s.add_mesh("plain", &wall, "m").unwrap();
    s.close().unwrap();
    let r = study::open(&path).unwrap();
    assert_eq!(r.mesh("moving", row(1)).unwrap().coordinates, ["r", "x"]);
    let plain = r.mesh("plain", ..).unwrap();
    assert!(plain.frame.is_empty() && plain.coordinates.is_empty());
    assert_eq!(r.describe("duct").unwrap().description.as_deref(), Some("the outlet at x = 1"));
}

#[test]
fn a_mesh_and_its_values_say_the_frame_they_come_from() {
    let folder = Folder::new("another");
    let skin = triangle(&[0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0, 0.0], 3);
    let ones = || array(&[3, 3], &[1.0; 9]);
    let new = |file: &str, frame: Option<&str>, along: [&str; 3], of: Option<&str>| {
        let mut s = with_input(&folder.path(file), "a", "1", "design");
        s.frame("body", "as told").unwrap();
        s.frame("store", "as told").unwrap();
        let mut mesh = vec![("units", Entry::from("m"))];
        mesh.extend(frame.map(|f| ("frame", f.into())));
        s.mesh("skin", &mesh).unwrap();
        let mut shear = vec![("units", Entry::from("Pa")), ("at", "node".into()), ("vector", along.into())];
        shear.extend(of.map(|f| ("frame", f.into())));
        s.result("shear", &shear).unwrap();
        s
    };
    let (down, up) = (["x", "y", "-z"], ["x", "y", "z"]);
    let bare = [("a", 1.0.into())];
    let run = [("a", 1.0.into()), ("shear", ones())];
    let mut s = new("from", Some("store"), down, Some("store"));
    s.add_run(&run, &[("", &skin)]).unwrap();
    s.close().unwrap();
    let there = study::open(&folder.path("from")).unwrap().mesh("", row(0)).unwrap();
    assert_eq!((there.point_data["shear"].frame.as_str(), &there.point_data["shear"].directions), ("store", &texts(&down)));

    let mut s = new("same", Some("store"), down, Some("store"));
    s.add_run(&bare, &[("", &there)]).unwrap();
    s.close().unwrap();

    let mut s = new("body", Some("body"), down, Some("body"));
    refused("skin is in the frame store where it comes from, and is declared in the frame body", s.add_run(&bare, &[("", &there)]));
    let mut moved = Mesh { frame: "body".into(), ..there.clone() };
    refused("shear is in the frame store where it comes from, and is declared in the frame body", s.add_run(&bare, &[("", &moved)]));
    moved.point_data.insert("shear".into(), ones()); // new values, of which nothing is known
    s.add_run(&bare, &[("", &moved)]).unwrap();
    s.close().unwrap();

    let outline = Mesh { point_data: BTreeMap::new(), ..there.clone() };
    let mut s = new("up", Some("store"), up, None);
    refused("shear is along x, y and -z where it comes from, and is declared along x, y and z", s.add_run(&bare, &[("", &there)]));
    s.add_run(&run, &[("", &outline)]).unwrap();
    s.close().unwrap();
    let mut s = new("plain", None, up, None);
    refused("in the frame store where it comes from, and is declared without a frame", s.add_run(&run, &[("", &outline)]));
    s.add_run(&run, &[("", &skin)]).unwrap();
    s.close().unwrap();

    let mut s = study::create_with_format(&folder.path("old"), "gamut/1").unwrap();
    s.input("a", &[("units", "1".into()), ("role", "design".into())]).unwrap();
    s.mesh("mesh", "m").unwrap();
    s.result("shear", &[("units", "Pa".into()), ("at", "node".into()), ("vector", up.into())]).unwrap();
    refused("declared without a frame", s.add_run(&run, &[("", &outline)]));
    s.add_run(&run, &[("", &skin)]).unwrap();
    s.close().unwrap();
}

#[test]
fn what_frames_are_refused_for() {
    let folder = Folder::new("refused");
    let path = folder.path("s");
    let declared = |words: &str, f: &dyn Fn(&mut NewStudy) -> gamut::Result<()>| {
        let mut s = with_input(&path, "a", "1", "design");
        s.frame("b", "x aft").unwrap();
        refused(words, f(&mut s).and_then(|()| s.start()));
        drop(s);
        assert!(!std::path::Path::new(&path).exists());
    };
    let frame = |words: &str, part: &'static str, value: Entry| {
        declared(words, &|s| s.frame("c", &[("parent", "b".into()), (part, value.clone())]));
    };
    declared("f: a vector that is not on a mesh needs the frame", &|s| s.result("f", &vector_in("b", "N")[..2]));
    declared("f: \"bdy\" is not declared as a frame; the frames are b", &|s| s.result("f", &vector_in("bdy", "N")));
    declared("c: \"d\" is not declared as a frame", &|s| s.frame("c", &[("parent", "d".into())]));
    let left = [("x", Entry::from("same")), ("y", "same".into()), ("z", [0.0, 0.0, -1.0].into())];
    frame("its axes are left-handed", "axes", left.into());
    frame("c: its x axis, \"c_x_axis\", has the length 2", "axes", [("x", [2.0, 0.0, 0.0])].into());
    frame("An angle is turned into directions first", "axes", [("x", 4.0)].into());
    frame("Axes are given as directions, not as angles", "angles", [0.0, 10.0, 0.0].into());
    frame("c: axes gives the direction of each axis by its letter", "axes", "same".into());
    frame("the axes of a frame are x, y and z, not \"r\"", "axes", [("r", "same")].into());
    frame("c: its origin is three numbers without units", "origin", [1.0, 0.0, 0.0].into());
    let made = |words: &str, value: Entry| {
        declared(words, &|s| s.result("f", &[("units", "1".into()), ("reference_values", value.clone())]));
    };
    made("the reference value area is the name of a constant", [("area", 12.5)].into());
    made("which is no constant, quantity or vector", [("area", "Sref")].into());
    declared("value needs 3 numbers, along x, y and z", &|s| s.constant("h", [1.0, 2.0], &vector_in("b", "m")));
    // Two entries of one name, and a "/", which the core would read as a dictionary's.
    made("area is given twice", [("area", "a"), ("area", "b")].into());
    made("\"a/b\" in reference_values has a \"/\"", [("a/b", "a")].into());

    // gamut/1 has none of it.
    let one = |words: &str, f: &dyn Fn(&mut NewStudy) -> gamut::Result<()>| {
        let mut s = study::create_with_format(&path, "gamut/1").unwrap();
        refused(&format!("{words}; use format gamut/2"), f(&mut s).and_then(|()| s.start()));
        drop(s);
        let _ = std::fs::remove_file(&path);
    };
    one("b: gamut/1 has no frames", &|s| s.frame("b", FrameEntries::from("x aft")));
    one("f: gamut/1 has no frames", &|s| s.result("f", &component("x", "b", made_with())[..3]));
    one("f: gamut/1 has no frames", &|s| s.result("f", &vector_in("b", "1")));
    one("f: gamut/1 has no reference values", &|s| s.result("f", &[("units", "1".into()), ("reference_values", made_with())]));
    one("f: gamut/1 has no constant that is a vector", &|s| s.constant("f", [1.0, 2.0, 3.0], &vector_in("b", "1")[..2]));
    one("mesh: gamut/1 has no frames", &|s| s.mesh("mesh", &[("units", "m".into()), ("frame", "b".into())]));
}

#[test]
fn the_calls_of_gamut_exchange() {
    let folder = Folder::new("exchange");
    let path = folder.path("s");
    let text = |s: &str| Some(s.to_owned());
    let duct = Frame { cylindrical_axis: text("x"), ..Frame::default() };
    let turned = Frame { parent: text("duct"), origin: text(exchange::SAME), x_axis: text(exchange::SAME), ..Frame::default() };
    let placed = SupportFrame { frame: "duct".into(), coordinates: texts(&["r", "x"]) };
    let along = FrameComponent { direction: "-z".into(), frame: text("duct"), vector: None };
    let made = map(&[("area", "sref")]);
    let mut s = exchange::Study::new().unwrap();
    s.set_rows(&[3, 4]).unwrap();
    s.add_frame("duct", &duct).unwrap();
    s.add_frame("turned", &turned).unwrap();
    s.set_description("duct", Some("the outlet at x = 1")).unwrap();
    s.add_support("wall", "m", 2, &[0, 1], &[0.0, 1.0, 1.0, 1.0]).unwrap();
    assert_eq!(s.support_frame("wall").unwrap(), None);
    s.set_support_frame("wall", Some(&placed)).unwrap();
    s.add_constant("sref", "m2", 2.0).unwrap();
    s.quantity("load", "N").add(&[2], &[1.0, 2.0]).unwrap();
    assert_eq!((s.frame_component("load").unwrap(), s.reference_values("load").unwrap()), (None, BTreeMap::new()));
    s.set_frame_component("load", Some(&along)).unwrap();
    s.set_reference_values("load", &made).unwrap();
    assert!(s.set_frame_component("load", Some(&FrameComponent { frame: text("dcut"), ..along.clone() })).is_err());
    s.create(&path).unwrap();
    s.set_reference_values("load", &BTreeMap::new()).unwrap();
    s.set_frame_component("load", None).unwrap();
    s.set_support_frame("wall", None).unwrap();
    assert_eq!((s.frame_component("load").unwrap(), s.reference_values("load").unwrap()), (None, BTreeMap::new()));
    assert_eq!(s.support_frame("wall").unwrap(), None);

    let r = exchange::open(&path).unwrap();
    assert_eq!(r.names(Collection::Frames).unwrap(), ["duct", "turned"]);
    assert_eq!((r.frame("duct").unwrap(), r.frame("turned").unwrap()), (duct, turned));
    assert_eq!((r.support_frame("wall").unwrap(), r.frame_component("load").unwrap()), (Some(placed), Some(along)));
    assert_eq!(r.reference_values("load").unwrap(), made);
    assert!(r.frame("dcut").is_err());
}
