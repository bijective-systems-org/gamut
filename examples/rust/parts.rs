// Reading only what you need: rows by condition, nodes by zone.
//
// Runs are chosen by the values of their inputs and nodes by a mesh label.
// Values arrive in the units they were stored in. This program
// writes pressure relative to the free stream, and converts pressure to
// kPa and speed to km/h for display.
// examples/08_selecting_parts.py and the MATLAB, Julia and C++ examples are
// the same program and print the same lines.
//
//   cargo run --example parts      (in rust/, with GAMUT_LIB_DIR set)
use gamut::study::{self, rows};

mod cylinder;
use cylinder::{pressure, ring};

fn main() -> Result<(), gamut::Error> {
    let g = ring(48, 12, 1.0);
    let r_wall = g.r.iter().copied().fold(f64::INFINITY, f64::min);
    let surface: Vec<&str> = g.r.iter().map(|&r| if r == r_wall { "wall" } else { "field" }).collect();
    let mut cylinder = g.mesh;
    cylinder.point_data.insert("surface".into(), surface.into());

    let mut parts = study::create_with_format("parts.gamut", "gamut/1")?;
    parts.set("source", "example parts")?;
    parts.input("gamma", &[("units", "m2 s-1".into()), ("role", "condition".into())])?;
    parts.input("speed", &[("units", "m s-1".into()), ("role", "condition".into())])?;
    parts.label("status", &[("role", "status".into()), ("categories", ["converged", "failed"].into())])?;
    parts.result("p", &[("units", "Pa".into()), ("at", "node".into())])?;
    parts.mesh_label("surface", &[("at", "node".into()), ("categories", ["field", "wall"].into())])?;
    parts.mesh("mesh", "m")?;
    for speed in [10.0, 20.0, 40.0] {
        for gamma in [0.0, 2.0, 4.0] {
            let q = 0.5 * 1.225 * speed * speed; // dynamic pressure, air at sea level
            let cp = pressure(&g.t, &g.r, 1.0, gamma / speed); // the helper has free stream speed 1
            let p: Vec<f64> = cp.iter().map(|v| v * q).collect(); // relative to the free stream
            parts.add_run(&[("gamma", gamma.into()), ("speed", speed.into()), ("status", "converged".into()),
                            ("p", p.into())], &[("mesh", &cylinder)])?;
        }
    }
    parts.close()?;

    let study = study::open("parts.gamut")?;
    let (speed, gamma) = (study.values::<f64>("speed", ..)?, study.values::<f64>("gamma", ..)?);
    let status = study.values::<String>("status", ..)?;
    let chosen: Vec<usize> =
        (0..speed.len()).filter(|&k| speed[k] >= 20.0 && gamma[k] > 1.0 && status[k] == "converged").collect();
    println!("chosen: {} runs", chosen.len());
    let zone = study.values::<String>("surface", ..)?;
    let on_wall: Vec<usize> = (0..zone.len()).filter(|&k| zone[k] == "wall").collect();
    let p_wall = study.values::<f64>("p", rows(&chosen).nodes(&on_wall))?; // stored in Pa, shown in kPa
    let lowest = p_wall.values.iter().copied().fold(f64::INFINITY, f64::min) / 1000.0;
    println!("wall pressure: {} runs x {} nodes, lowest {lowest:.3} kPa", p_wall.shape[0], p_wall.shape[1]);
    // Stored in m s-1.
    println!("speeds in km/h:{}", chosen.iter().map(|&k| format!(" {:.1}", speed[k] * 3.6)).collect::<String>());
    Ok(())
}
