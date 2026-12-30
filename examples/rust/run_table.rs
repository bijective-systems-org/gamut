// A study with no mesh: a table of runs, each with its inputs and results.
// A sweep of a wing over Mach number and angle of attack.
// examples/01_run_table.py and the MATLAB, Julia and C++ examples are the
// same program and print the same lines.
//
//   cargo run --example run_table      (in rust/, with GAMUT_LIB_DIR set)
use gamut::study::{self, rows};

fn main() -> Result<(), gamut::Error> {
    let mut polar = study::create("polar.gamut")?;
    polar.set("source", "example sweep")?;
    polar.set("title", "Wing A polar")?;
    polar.input("mach", &[("units", "1".into()), ("role", "condition".into())])?;
    polar.input("alpha", &[("units", "degree".into()), ("role", "condition".into())])?;
    polar.label("status", &[("role", "status".into()), ("categories", ["converged", "failed"].into())])?;
    polar.result("cl", "1")?;
    polar.result("cd", "1")?;
    polar.constant("reference_area", 12.5, "m2")?;
    for mach in [0.6_f64, 0.7, 0.8] {
        for alpha in (-2..=8).step_by(2).map(f64::from) {
            let cl = 0.11 * alpha / (1.0 - mach * mach).sqrt(); // stand-in for a solver
            let cd = 0.008 + 0.04 * cl * cl;
            let (status, cl, cd) =
                if mach == 0.8 && alpha == 8.0 { ("failed", "failed".into(), "failed".into()) } else { ("converged", cl.into(), cd.into()) };
            polar.add_run(&[("mach", mach.into()), ("alpha", alpha.into()), ("status", status.into()),
                            ("cl", cl), ("cd", cd)], &[])?;
        }
    }
    polar.close()?;

    let study = study::open("polar.gamut")?;
    println!("{} runs; {}", study.n_rows()?, study.describe("")?.title.unwrap_or_default());
    let mach = study.values::<f64>("mach", ..)?;
    let at_07: Vec<usize> = (0..mach.len()).filter(|&row| mach[row] == 0.7).collect();
    let cl = study.values::<f64>("cl", rows(&at_07))?;
    println!("lift at Mach 0.7:{}", cl.values.iter().map(|v| format!(" {v:.3}")).collect::<String>());
    let status = study.values::<String>("status", ..)?;
    let alpha = study.values::<f64>("alpha", ..)?;
    for row in (0..status.len()).filter(|&row| status[row] == "failed") {
        println!("failed: Mach {:.1}, alpha {} degree", mach[row], alpha[row]);
    }
    println!("reference area: {} {}", study.values::<f64>("reference_area", ..)?[0],
             study.describe("reference_area")?.units.unwrap_or_default());
    Ok(())
}
