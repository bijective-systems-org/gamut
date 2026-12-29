// Runs on different meshes: a refinement study.
//
// The same flow on three meshes of increasing resolution, with the pressure
// stored per cell. examples/04_changing_mesh.py and the MATLAB, Julia and
// C++ examples are the same program and print the same lines.
//
//   cargo run --example refinement      (in rust/, with GAMUT_LIB_DIR set)
use gamut::study::{self, row};

mod cylinder;
use cylinder::{pressure, ring};

fn main() -> Result<(), gamut::Error> {
    let mut refinement = study::create("refinement.gamut", "gamut/1")?;
    refinement.set("source", "example refinement")?;
    refinement.input("cells_round", &[("units", "1".into()), ("role", "condition".into())])?;
    refinement.result("cp_min", "1")?;
    refinement.result("cp", &[("units", "1".into()), ("at", "cell".into())])?;
    refinement.mesh("mesh", &[("units", "m".into()), ("varies", "mesh".into())])?;
    for n in [24, 48, 96] {
        let mesh = ring(n, n / 4, 1.0).mesh;
        let (mut t, mut r) = (Vec::new(), Vec::new()); // each cell's center, in polar coordinates
        for quad in mesh.cell_connectivity.chunks(4) {
            let x = quad.iter().map(|&k| mesh.points[2 * k as usize]).sum::<f64>() / 4.0;
            let y = quad.iter().map(|&k| mesh.points[2 * k as usize + 1]).sum::<f64>() / 4.0;
            t.push(y.atan2(x));
            r.push(x.hypot(y));
        }
        let cp = pressure(&t, &r, 1.0, 0.0);
        let cp_min = cp.iter().copied().fold(f64::INFINITY, f64::min);
        refinement.add_run(&[("cells_round", (n as f64).into()), ("cp_min", cp_min.into()), ("cp", cp.into())],
                           &[("mesh", &mesh)])?;
    }
    refinement.close()?;

    let study = study::open("refinement.gamut")?;
    for (k, round) in study.values::<f64>("cells_round", ..)?.values.into_iter().enumerate() {
        let mesh = study.mesh("", row(k))?;
        let cp = mesh.cell_data["cp"].clone().read::<f64>()?.values;
        println!("{round} cells round: {} nodes, {} cells, lowest cell cp {:.3}", mesh.n_points(), mesh.n_cells(),
                 cp.iter().copied().fold(f64::INFINITY, f64::min));
    }
    Ok(())
}
