// Frames in gamut/2: along which axes a force, a coefficient or a mesh is given.
//
// One force in body axes; a lift coefficient that names its reference area; wind
// axes that turn with the angle of attack; and a store that falls away from an
// aircraft. The numbers stand for those of a solver. examples/13_frames.py is the
// same program in Python.
//
//   cargo run --example frames      (in rust/, with GAMUT_LIB_DIR set)
use gamut::study::{self, row, Entry, Mesh};

fn dot(a: [f64; 3], b: [f64; 3]) -> f64 {
    a[0] * b[0] + a[1] * b[1] + a[2] * b[2]
}
/// The directions of drag and lift at an angle of attack in degrees, in body axes with x aft and z up.
fn wind_axes(alpha: f64) -> ([f64; 3], [f64; 3]) {
    let (sine, cosine) = alpha.to_radians().sin_cos();
    ([cosine, 0.0, sine], [-sine, 0.0, cosine])
}

fn one_force() -> gamut::Result<()> {
    let mut one = study::create("one_force.gamut", "gamut/2")?;
    one.frame("body", "x aft, y to starboard, z up, origin at the nose")?;
    one.input("alpha", &[("units", "degree".into()), ("role", "condition".into())])?;
    one.result("force", &[("units", "N".into()), ("vector", ["x", "y", "z"].into()), ("frame", "body".into())])?;
    one.add_run(&[("alpha", 4.0.into()), ("force", vec![40.0, 0.0, 2800.0].into())], &[])?;
    one.close()?;

    let study = study::open("one_force.gamut")?;
    println!("{study}");
    println!("{:?} in {}", study.values::<f64>("force", row(0))?.values, study.describe("force")?.frame.unwrap_or_default());
    Ok(())
}

fn coefficient() -> gamut::Result<()> {
    let mut one = study::create("coefficient.gamut", "gamut/2")?;
    one.input("alpha", &[("units", "degree".into()), ("role", "condition".into())])?;
    one.input("q", &[("units", "Pa".into()), ("role", "condition".into())])?;
    one.constant("sref", 12.5, "m2")?;
    one.result("cl", &[("units", "1".into()),
                       ("reference_values", [("area", "sref"), ("dynamic_pressure", "q")].into())])?;
    one.add_run(&[("alpha", 4.0.into()), ("q", 520.0.into()), ("cl", 0.43.into())], &[])?;
    one.close()?;

    let study = study::open("coefficient.gamut")?;
    for (word, name) in study.describe("cl")?.reference_values {
        println!("{word}: {name}, {}", study.values::<f64>(&name, ..)?.values[0]);
    }
    Ok(())
}

fn wing() -> gamut::Result<()> {
    let mut wing = study::create("wing.gamut", "gamut/2")?;
    wing.frame("body", "x aft, y to starboard, z up, origin at the nose")?;
    wing.frame("wind", &[("parent", "body".into()), ("origin", "same".into()),
                         ("axes", [("x", "drag_direction"), ("z", "lift_direction")].into())])?;
    wing.input("alpha", &[("units", "degree".into()), ("role", "condition".into())])?;
    wing.input("q", &[("units", "Pa".into()), ("role", "condition".into())])?;
    wing.constant("sref", 12.5, "m2")?;
    wing.result("force", &[("units", "N".into()), ("vector", ["x", "y", "z"].into()), ("frame", "body".into())])?;
    let made_with = Entry::from([("area", "sref"), ("dynamic_pressure", "q")]);
    for (name, axis) in [("cd", "x"), ("cl", "z")] {
        wing.result(name, &[("units", "1".into()), ("component", axis.into()), ("frame", "wind".into()),
                            ("reference_values", made_with.clone())])?;
    }
    for (alpha, force) in [(0.0, [120.0, 0.0, 900.0]), (4.0, [40.0, 0.0, 2800.0])] {
        let (drag, lift) = wind_axes(alpha);
        wing.add_run(&[("alpha", alpha.into()), ("q", 520.0.into()), ("force", force.to_vec().into()),
                       ("cd", (dot(force, drag) / (520.0 * 12.5)).into()), ("cl", (dot(force, lift) / (520.0 * 12.5)).into()),
                       ("drag_direction", drag.to_vec().into()), ("lift_direction", lift.to_vec().into())], &[])?;
    }
    wing.close()?;

    let study = study::open("wing.gamut")?;
    println!("{study}");
    let made = study.describe("cl")?.reference_values;
    let (stored, force) = (study.values::<f64>("cl", ..)?, study.values::<f64>("force", ..)?);
    let lift = study.values::<f64>(&study.describe("wind")?.frame_axes["z"], ..)?;
    let (area, q) = (study.values::<f64>(&made["area"], ..)?, study.values::<f64>(&made["dynamic_pressure"], ..)?);
    for k in 0..study.n_rows()? {
        let along: f64 = (0..3).map(|axis| force[[k, axis]] * lift[[k, axis]]).sum();
        println!("stored {:.4}, from force {:.4}", stored[k], along / (q[k] * area.values[0]));
    }
    Ok(())
}

fn store() -> gamut::Result<()> {
    let skin = Mesh {
        points: vec![0.0, 0.0, 0.0, 2.0, 0.0, 0.0, 1.0, 0.2, 0.0],
        celltypes: vec![5],
        cell_offsets: vec![0, 3],
        cell_connectivity: vec![0, 1, 2],
        ..Default::default()
    };
    let mut falling = study::create("store.gamut", "gamut/2")?;
    falling.frame("aircraft", "x aft, y to starboard, z up, origin at the nose")?;
    falling.frame("store", &[("parent", "aircraft".into()), ("origin", "store_position".into()),
                             ("axes", [("x", "store_x"), ("y", "same"), ("z", "store_z")].into())])?;
    falling.input("time", &[("units", "s".into()), ("role", "time".into())])?;
    falling.mesh("skin", &[("units", "m".into()), ("frame", "store".into())])?;
    falling.result("store_position", &[("units", "m".into()), ("vector", ["x", "y", "z"].into()), ("frame", "aircraft".into())])?;
    falling.result("pressure", &[("units", "Pa".into()), ("at", "node".into())])?;
    for time in [0.0, 0.1, 0.2] {
        let (sine, cosine) = f64::sin_cos(0.3 * time); // the pitch in radians, nose up
        falling.add_run(&[("time", time.into()), ("store_position", vec![5.0, 2.0, -1.0 - 4.9 * time * time].into()),
                          ("store_x", vec![cosine, 0.0, -sine].into()), ("store_z", vec![sine, 0.0, cosine].into()),
                          ("pressure", vec![101.0, 99.0, 98.0].into())], &[("skin", &skin)])?;
    }
    falling.close()?;

    let study = study::open("store.gamut")?;
    println!("{study}");
    let (mesh, axes) = (study.mesh("skin", row(2))?, study.describe("store")?.frame_axes);
    let of_run = |name: &str| study.values::<f64>(name, row(2)).map(|a| a.values);
    let (origin, x, z) = (of_run("store_position")?, of_run(&axes["x"])?, of_run(&axes["z"])?);
    let y = [z[1] * x[2] - z[2] * x[1], z[2] * x[0] - z[0] * x[2], z[0] * x[1] - z[1] * x[0]];
    let p = &mesh.points[3..6]; // the second point
    let there: Vec<f64> = (0..3).map(|k| origin[k] + p[0] * x[k] + p[1] * y[k] + p[2] * z[k]).collect();
    println!("{p:?} in {} is {there:.3?} in aircraft", mesh.frame);
    Ok(())
}

fn main() -> gamut::Result<()> {
    one_force()?;
    coefficient()?;
    wing()?;
    store()
}
