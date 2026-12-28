// A sweep on one mesh: eight runs written, a ninth added, then read.
//
// Potential flow past a cylinder at nine values of circulation, on one ring
// of quadrilaterals. The Python, MATLAB, Julia and C++ examples of this
// name are the same program and print the same lines.
//
//   cargo run --example one_mesh      (in rust/, with GAMUT_LIB_DIR set)
use std::f64::consts::PI;

use gamut::study::{self, node, nodes, Mesh};

const N_THETA: usize = 48;
const N_R: usize = 12;
const N_NODES: usize = N_THETA * N_R;
const N_CELLS: usize = N_THETA * (N_R - 1);

// Stands for the solver: cp at every node for one value of circulation.
fn solve(t: &[f64], r: &[f64], gamma: f64) -> Vec<f64> {
    (0..N_NODES)
        .map(|k| {
            let u_t = -t[k].sin() * (1.0 + 1.0 / (r[k] * r[k])) + gamma / (2.0 * PI * r[k]);
            let u_r = t[k].cos() * (1.0 - 1.0 / (r[k] * r[k]));
            1.0 - (u_r * u_r + u_t * u_t)
        })
        .collect()
}

fn main() -> Result<(), gamut::Error> {
    let t: Vec<f64> = (0..N_NODES).map(|k| 2.0 * PI * (k % N_THETA) as f64 / N_THETA as f64).collect();
    let r: Vec<f64> = (0..N_NODES).map(|k| 6f64.powf((k / N_THETA) as f64 / (N_R - 1) as f64)).collect();
    let mut ring = Mesh {
        points: (0..N_NODES).flat_map(|k| [r[k] * t[k].cos(), r[k] * t[k].sin()]).collect(),
        dimensions: 2,
        cell_offsets: vec![0],
        ..Default::default()
    };
    for c in 0..N_CELLS as i64 {
        let (a, b) = (c, c - c % N_THETA as i64 + (c + 1) % N_THETA as i64);
        ring.celltypes.push(9); // VTK type 9, a quadrilateral
        ring.cell_connectivity.extend([a, b, b + N_THETA as i64, a + N_THETA as i64]);
        ring.cell_offsets.push(4 * (c + 1));
    }
    // The first ring is the wall.
    let surface: Vec<&str> = (0..N_NODES).map(|k| if k < N_THETA { "wall" } else { "field" }).collect();

    ring.point_data.insert("surface".into(), surface.into());
    let mut sweep = study::create("cylinder.gamut", "gamut/1")?;
    sweep.set("source", "example sweep")?;
    sweep.input("gamma", &[("units", "m2 s-1".into()), ("role", "design".into())])?;
    sweep.result("cp", &[("units", "1".into()), ("at", "node".into())])?;
    sweep.mesh_label("surface", &[("at", "node".into()), ("categories", ["field", "wall"].into())])?;
    sweep.mesh("mesh", "m")?;
    for gamma in (0..8).map(|i| 0.5 * i as f64) {
        sweep.add_run(&[("gamma", gamma.into()), ("cp", solve(&t, &r, gamma).into())], &[("mesh", &ring)])?;
    }
    sweep.close()?;

    let mut sweep = study::add_to("cylinder.gamut")?;
    sweep.add_run(&[("gamma", 4.0.into()), ("cp", solve(&t, &r, 4.0).into())], &[])?;
    sweep.close()?;

    let study = study::open("cylinder.gamut")?;
    println!("{} mesh, {} runs, {} nodes", gamut::open("cylinder.gamut")?.type_()?, study.n_rows()?,
             study.describe("mesh")?.n_points.unwrap_or(0));
    let zone = study.values::<String>("surface", ..)?;
    let on_wall: Vec<usize> = (0..zone.len()).filter(|&k| zone[k] == "wall").collect();
    let block = study.values::<f64>("cp", nodes(&on_wall))?; // runs x wall nodes
    let lowest = block.values.chunks(on_wall.len()).map(|run| run.iter().copied().fold(f64::INFINITY, f64::min));
    println!("lowest cp on the wall, by run:{}", lowest.map(|v| format!(" {v:.2}")).collect::<String>());
    let top = study.values::<f64>("cp", node(12))?; // node 12, the top, in every run
    println!("cp at the top of the cylinder, run by run:{}",
             top.values.iter().map(|v| format!(" {v:.2}")).collect::<String>());
    Ok(())
}
