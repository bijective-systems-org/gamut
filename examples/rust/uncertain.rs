// Uncertainty and gradients beside the values they describe.
//
// Each run stores a lift coefficient with its standard deviation and two
// quantiles, and its derivative with respect to angle of attack. Each names
// the result it describes, so a reader finds them without naming conventions.
// examples/06_uncertainty_gradients.py and the MATLAB, Julia and C++
// examples are the same program and print the same lines.
//
//   cargo run --example uncertain      (in rust/, with GAMUT_LIB_DIR set)
use gamut::study::{self, row};

fn main() -> Result<(), gamut::Error> {
    let mut ensemble = study::create("uncertain.gamut", "gamut/1")?;
    ensemble.set("source", "example ensemble")?;
    ensemble.input("alpha", &[("units", "degree".into()), ("role", "condition".into())])?;
    ensemble.result("cl", "1")?;
    ensemble.result("cl_std", &[("units", "1".into()), ("of", "cl".into()), ("statistic", "std".into())])?;
    for (name, q) in [("cl_p05", 0.05), ("cl_p95", 0.95)] {
        ensemble.result(name, &[("units", "1".into()), ("of", "cl".into()), ("statistic", "quantile".into()),
                                ("q", q.into())])?;
    }
    ensemble.result("dcl_dalpha", &[("units", "degree-1".into()), ("of", "cl".into()),
                                    ("with_respect_to", "alpha".into())])?;
    for alpha in (0..=8).map(f64::from) {
        let (cl, spread) = (0.11 * alpha, 0.01 + 0.002 * alpha);
        ensemble.add_run(&[("alpha", alpha.into()), ("cl", cl.into()), ("cl_std", spread.into()),
                           ("cl_p05", (cl - 1.645 * spread).into()), ("cl_p95", (cl + 1.645 * spread).into()),
                           ("dcl_dalpha", 0.11.into())], &[])?;
    }
    ensemble.close()?;

    let study = study::open("uncertain.gamut")?;
    let (mut p05, mut p95, mut derivative) = (String::new(), String::new(), String::new());
    for name in study.names("results")? {
        let Some(relation) = study.describe(&name)?.relation.filter(|r| r.of == "cl") else { continue };
        match (relation.statistic.as_deref(), relation.q) {
            (Some("std"), _) => println!("the std of cl: {name}"),
            (Some("quantile"), Some(0.05)) => p05 = name,
            (Some("quantile"), Some(0.95)) => p95 = name,
            _ => derivative = name,
        }
    }
    println!("its 0.05 and 0.95 quantiles: {p05} {p95}");
    println!("its derivative with respect to alpha: {derivative}");
    let last = row(study.n_rows()? - 1);
    let (low, high) = (study.values::<f64>(&p05, last.clone())?, study.values::<f64>(&p95, last)?);
    println!("90% band at 8 degrees: {:.3} to {:.3}", low[0], high[0]);
    Ok(())
}
