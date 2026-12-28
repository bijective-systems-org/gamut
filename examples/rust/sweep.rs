// Write three runs to first.gamut, print what the file holds, and read one result.
//
//   cargo run --example sweep      (in rust/, with GAMUT_LIB_DIR set)
use gamut::study;

fn main() -> Result<(), gamut::Error> {
    let runs = [(0.0, 0.0), (2.0, 0.22), (4.0, 0.44)]; // alpha, cl

    let mut sweep = study::create("first.gamut", "gamut/1")?;
    sweep.set("source", "example sweep")?;
    sweep.input("alpha", &[("units", "degree".into()), ("role", "condition".into())])?;
    sweep.result("cl", "1")?;
    for (alpha, cl) in runs {
        sweep.add_run(&[("alpha", alpha.into()), ("cl", cl.into())], &[])?;
    }
    sweep.close()?;

    let study = study::open("first.gamut")?;
    println!("{study}");
    let lift = study.values::<f64>("cl", ..)?;

    print!("cl:");
    for value in lift.values {
        print!(" {value:.2}");
    }
    println!();
    Ok(())
}
