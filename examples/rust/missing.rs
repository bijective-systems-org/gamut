// What some runs do not have, and why, in gamut/2: three brackets.
//
// The first is welded and has no bolt. The solver gave no stress in one cell
// of the second, and the mesher failed on the third.
// examples/12_missing_values.py and the MATLAB, Julia and C++ examples are
// the same program and print the same lines.
//
//   cargo run --example missing      (in rust/, with GAMUT_LIB_DIR set)
use gamut::study::{self, row, Mesh, RunIds};

// Stands for the mesher: n square cells in a row.
fn strip(n: i64) -> Mesh {
    let mut mesh = Mesh { dimensions: 2, cell_offsets: vec![0], ..Default::default() };
    for y in 0..2 {
        for x in 0..=n {
            mesh.points.extend([10.0 * x as f64, 10.0 * y as f64]);
        }
    }
    for k in 0..n {
        mesh.celltypes.push(9);
        mesh.cell_connectivity.extend([k, k + 1, k + n + 2, k + n + 1]);
        mesh.cell_offsets.push(4 * k + 4);
    }
    mesh
}

fn main() -> Result<(), gamut::Error> {
    let mut brackets = study::create("brackets.gamut", "gamut/2")?;
    brackets.input("width", &[("units", "mm".into()), ("role", "design".into())])?;
    brackets.result("mass", "kg")?;
    brackets.result("bolt_force", "N")?;
    brackets.result("stress", &[("units", "MPa".into()), ("at", "cell".into())])?;
    brackets.mesh("bracket", &[("units", "mm".into()), ("varies", "mesh".into())])?;
    brackets.add_run(&[("width", 20.0.into()), ("mass", 0.11.into()), ("bolt_force", "not applicable".into()),
                       ("stress", vec![80.0, 95.0].into())], &[("bracket", &strip(2))])?;
    brackets.add_run_as(&[("width", 30.0.into()), ("mass", 0.16.into()), ("bolt_force", 410.0.into()),
                          ("stress", vec![61.0, f64::NAN, 70.0].into())], &[("bracket", &strip(3))],
                        &RunIds::default(), &[("stress", "failed".into())])?;
    brackets.add_run(&[("width", 40.0.into()), ("mass", 0.21.into()), ("bolt_force", "failed".into())],
                     &[("bracket", &"failed".into())])?;
    brackets.close()?;

    let study = study::open("brackets.gamut")?;
    println!("{study}");
    let (width, force) = (study.values::<f64>("width", ..)?, study.values::<f64>("bolt_force", ..)?);
    let (no_force, no_mesh) = (study.reasons("bolt_force", ..)?, study.reasons("bracket", ..)?); // "" where there is one
    for k in 0..study.n_rows()? {
        let bolt = match no_force[k].word() {
            "" => format!("{} N", force[k]),
            why => why.to_string(),
        };
        let stress = match no_mesh[k].word() {
            // f64::max passes over NaN.
            "" => format!("highest stress {} MPa", study.values::<f64>("stress", row(k))?.values.into_iter().fold(0.0, f64::max)),
            why => format!("no mesh, {why}"),
        };
        println!("{} mm: bolt force {bolt}; {stress}", width[k]);
    }

    let mut plates = study::create("plates.gamut", "gamut/2")?;
    plates.n_rows(3)?;
    plates.add_quantity("width", &[("units", "mm".into()), ("role", "design".into())], &vec![20.0, 30.0, 40.0].into(), &[])?;
    plates.add_quantity("hole", "mm", &vec![f64::NAN, 6.0, 8.0].into(), "not applicable")?; // no role
    plates.add_quantity("mass", &[("units", "kg".into()), ("role", "result".into())], &vec![0.12, 0.17, 0.23].into(), &[])?;
    plates.close()?;

    let study = study::open("plates.gamut")?;
    println!("inputs: {}", study.names("inputs")?.join(" "));
    println!("neither input nor result: {}", study.names("other")?.join(" "));
    let (hole, no_hole) = (study.values::<f64>("hole", ..)?.values, study.reasons("hole", ..)?.values);
    let each = hole.iter().zip(no_hole).map(|(d, why)| if why.word().is_empty() { format!("{d} mm") } else { why.word().into() });
    println!("hole: {}", each.collect::<Vec<_>>().join(", "));
    Ok(())
}
