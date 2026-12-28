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
    let base = ring(48, 12, 1.0).mesh;
    let cells = gamut::Cells { types: base.celltypes, offsets: base.cell_offsets, connectivity: base.cell_connectivity };

    let mut family = gamut::create("family.gamut", "example family", "shared", "group:member")?;
    family.declare_coordinates("m", 2)?;
    family.declare_label("member", "group", &["slim", "base", "wide"])?;
    family.declare_label("split", "split", &["train", "test"])?;
    family.set_generalisation_group("member")?;
    family.declare_parameter("gamma", "condition", "m2 s-1")?;
    family.declare_field("cp", "node", "1")?;
    family.set_mesh_nodes(base.points.len() / 2, &cells, &[])?;
    for (name, radius) in members {
        let member = ring(48, 12, radius);
        for gamma in [0.0, 2.0, 4.0] {
            let split = if name == "wide" { "test" } else { "train" };
            family.add_run_with_geometry(&[("member", name.into()), ("gamma", gamma.into()), ("split", split.into())],
                                         &[("cp", &pressure(&member.t, &member.r, radius, gamma))],
                                         &gamut::Geometry { points: &member.mesh.points, ..Default::default() })?;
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
