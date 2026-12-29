// Forces with the direction of each axis, and axes that turn, in gamut/2.
//
// The force of each run is in body axes. A matrix for each run gives the wind
// axes in body axes, and the program turns the forces into lift and drag.
// The last part of examples/11_several_meshes.py and the MATLAB, Julia and
// C++ examples are the same program and print the same lines.
//
//   cargo run --example forces      (in rust/, with GAMUT_LIB_DIR set)
use gamut::study::{self, row};
use gamut::Array;

fn main() -> Result<(), gamut::Error> {
    let mut forces = study::create("forces.gamut", "gamut/2")?;
    forces.input("alpha", &[("units", "degree".into()), ("role", "condition".into()),
                            ("description", "Angle of attack, positive nose up".into())])?;
    forces.axis("body", &[("labels", ["x aft", "y starboard", "z up"].into())])?;
    forces.axis("wind", &[("labels", ["x downstream", "y starboard", "z along lift"].into())])?;
    forces.result("force", &[("units", "N".into()), ("axes", ["body"].into())])?;
    forces.result("wind_axes", &[("units", "1".into()), ("axes", ["wind", "body"].into()),
                                 ("description", "Each wind axis in body axes; wind_axes times force is in wind axes".into())])?;
    for (alpha, force) in [(0.0_f64, [12.0, 0.0, 300.0]), (8.0, [-30.0, 0.0, 820.0])] {
        let (s, c) = alpha.to_radians().sin_cos();
        let turn = Array { shape: vec![3, 3], values: vec![c, 0.0, s, 0.0, 1.0, 0.0, -s, 0.0, c] };
        forces.add_run(&[("alpha", alpha.into()), ("force", force.to_vec().into()), ("wind_axes", turn.into())], &[])?;
    }
    forces.close()?;

    let study = study::open("forces.gamut")?;
    println!("{study}");
    let alpha = study.values::<f64>("alpha", ..)?;
    for k in 0..study.n_rows()? {
        let (force, turn) = (study.values::<f64>("force", row(k))?, study.values::<f64>("wind_axes", row(k))?);
        let wind: Vec<f64> = (0..3).map(|i| (0..3).map(|j| turn[[i, j]] * force[j]).sum()).collect();
        println!("{} degree: drag {:.1} N, lift {:.1} N", alpha[k], wind[0], wind[2]);
    }
    Ok(())
}
