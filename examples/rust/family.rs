// A family of geometries that share one mesh topology.
//
// Three cylinders of different radius, meshed with the same topology, so
// node k is the same place on every member, each run at three circulations.
// examples/03_geometry_family.py and the MATLAB, Julia and C++ examples are
// the same program and print the same lines.
//
//   cargo run --example family      (in rust/, with GAMUT_LIB_DIR set)
use std::collections::BTreeSet;

use gamut::study::{self, node, row};

mod cylinder;
use cylinder::{pressure, ring};

fn main() -> Result<(), gamut::Error> {
    let members = [("slim", 0.8), ("base", 1.0), ("wide", 1.2)];

    let mut family = study::create("family.gamut", "gamut/1")?;
    family.set("source", "example family")?;
    family.set("generalisation_group", "member")?;
    family.label("member", &[("role", "group".into()), ("categories", ["slim", "base", "wide"].into())])?;
    family.label("split", &[("role", "split".into()), ("categories", ["train", "test"].into())])?;
    family.input("gamma", &[("units", "m2 s-1".into()), ("role", "condition".into())])?;
    family.result("cp", &[("units", "1".into()), ("at", "node".into())])?;
    family.mesh("mesh", &[("units", "m".into()), ("varies", "points".into()), ("group", "member".into())])?;
    for (name, radius) in members {
        let shape = ring(48, 12, radius);
        let split = if name == "wide" { "test" } else { "train" };
        for gamma in [0.0, 2.0, 4.0] {
            family.add_run(&[("member", name.into()), ("gamma", gamma.into()), ("split", split.into()),
                             ("cp", pressure(&shape.t, &shape.r, radius, gamma).into())], &[("mesh", &shape.mesh)])?;
        }
    }
    family.close()?;

    let study = study::open("family.gamut")?;
    let member = study.values::<String>("member", ..)?.values;
    println!("{} runs on {} members of one topology", member.len(), BTreeSet::from_iter(&member).len());
    for name in study.describe("member")?.categories {
        if let Some(first) = member.iter().position(|m| *m == name) {
            println!("  {name}: first node at x = {:.2} m", study.mesh("", row(first))?.points[0]);
        }
    }
    let first_node = study.values::<f64>("cp", node(0))?;
    println!("cp at the first node, run by run:{}",
             first_node.values.iter().map(|v| format!(" {v:.2}")).collect::<String>());
    let split = study.values::<String>("split", ..)?;
    let test: Vec<&str> = (0..split.len()).filter(|&row| split[row] == "test").map(|row| member[row].as_str()).collect();
    let held: BTreeSet<&str> = test.iter().copied().collect();
    println!("held out for testing: {} runs of {}", test.len(), Vec::from_iter(held).join(", "));
    Ok(())
}
