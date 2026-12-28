// Transient runs: every saved step is a row.
//
// Two transient runs, each saved at 101 time steps. Time is an input with
// the role time, and a group label says which run each step belongs to.
// examples/05_time_series.py and the MATLAB, Julia and C++ examples are the
// same program and print the same lines.
//
//   cargo run --example transient      (in rust/, with GAMUT_LIB_DIR set)
use std::f64::consts::PI;

use gamut::study::{self, rows};

fn main() -> Result<(), gamut::Error> {
    let mut transient = study::create("transient.gamut", "gamut/1")?;
    transient.set("source", "example transient")?;
    transient.label("run", &[("role", "group".into())])?;
    transient.input("t", &[("units", "s".into()), ("role", "time".into()), ("run_group", "run".into())])?;
    transient.input("speed", &[("units", "m s-1".into()), ("role", "condition".into())])?;
    transient.result("cl", "1")?;
    for (name, speed) in [("slow", 20.0), ("fast", 35.0)] {
        let frequency = 0.2 * speed / 10.0; // shedding, Strouhal 0.2
        for t in (0..=100).map(|k| 0.1 * k as f64) {
            let cl = 0.8 * (2.0 * PI * frequency * t).sin() * (1.0 - (-t).exp());
            transient.add_run(&[("run", name.into()), ("t", t.into()), ("speed", speed.into()), ("cl", cl.into())], &[])?;
        }
    }
    transient.close()?;

    let study = study::open("transient.gamut")?;
    println!("{} rows, {} runs", study.n_rows()?, study.describe("run")?.categories.len());
    let run = study.values::<String>("run", ..)?;
    let fast: Vec<usize> = (0..run.len()).filter(|&row| run[row] == "fast").collect();
    let (t, cl) = (study.values::<f64>("t", rows(&fast))?, study.values::<f64>("cl", rows(&fast))?);
    let peak = (0..cl.len()).fold(0, |p, k| if cl[k].abs() > cl[p].abs() { k } else { p });
    println!("fast run: {} steps, peak |cl| {:.2} at t = {:.1} s", t.len(), cl[peak].abs(), t[peak]);
    Ok(())
}
