//! Receive a study and a model contract, decide whether this application
//! evaluates the contract, and apply it to rows of the study.
//!
//!     cargo run --features exchange --example receiver -- NEW_DIR
//!
//! The program first plays the producer and writes runs.nc and model.nc in
//! NEW_DIR, a new directory it creates. As the receiver it reads the study
//! back exactly, inspects the contract without running anything, asks for
//! two rows in its own order, computes example.duct/1 and publishes
//! prediction.nc. The library checks the declarations and publishes; this
//! program alone computes.
//!
//! Exit codes are 0 for a verified prediction, 1 for no prediction published,
//! 2 for a usage error and 3 for a published prediction that failed readback.

use std::path::Path;
use std::process::ExitCode;

use gamut::exchange::{
    self, Answer, Contract, Dimension, Dtype, Numbers, NumbersView, Operation, Request, Role,
    Study, StudyView,
};

type Failure = Box<dyn std::error::Error>;

const MARKING: &str = "Example data for the design team";
// Row IDs are int64 and stay exact: 2^53 + 1 is not a float64.
const LARGE_ROW: i64 = (1 << 53) + 1;

const ROWS: [i64; 3] = [7, LARGE_ROW, 12];
const SPEED: [f64; 3] = [2.5, 4.0, 3.0]; // m/s
const WALL: [f64; 9] = [
    310.0, 312.0, 315.0, // K, [row, station]
    305.0, 306.0, 308.0, 320.0, 318.0, 316.0,
];

// Text from a file as a terminal shows it without acting on it: printable
// ASCII as is, backslash and every other byte as \xNN.
fn shown(text: &str) -> String {
    let mut out = String::new();
    for b in text.bytes() {
        if (0x20..0x7f).contains(&b) && b != b'\\' {
            out.push(char::from(b));
        } else {
            out.push_str(&format!("\\x{b:02X}"));
        }
    }
    out
}

fn notice(text: &str) {
    if !text.is_empty() {
        println!("  library notice: {}", shown(text));
    }
}

// --- the producer ----------------------------------------------------------------

fn write_runs(path: &str) -> gamut::Result<()> {
    let mut runs = Study::new()?;
    runs.set_text("file_id", Some("duct-runs"))?;
    runs.set_revision(1, None)?;
    runs.set_text("marking", Some(MARKING))?;
    runs.set_rows(&ROWS)?;
    runs.add_index_axis("station", 3)?;
    runs.quantity("speed", "m/s").add(&[3], &SPEED)?;
    runs.quantity("wall", "K")
        .axes(&["station"])
        .add(&[3, 3], &WALL)?;
    notice(&runs.create(path)?);
    Ok(())
}

// A layout of no rows declares what the operation takes, in order, and
// supplies. The conductances are data only this application interprets.
fn write_model(path: &str) -> gamut::Result<()> {
    let mut layout = Study::new()?;
    layout.set_text("marking", Some(MARKING))?;
    layout.add_index_axis("station", 3)?;
    layout.quantity("speed", "m/s").add::<f64>(&[0], &[])?;
    layout.declare_input("speed", Some("condition"), Some((0.5, 50.0)))?;
    layout
        .quantity("wall", "K")
        .axes(&["station"])
        .add::<f64>(&[0, 3], &[])?;
    layout.declare_input("wall", Some("condition"), Some((280.0, 500.0)))?;
    layout
        .quantity("heat_flux", "W m-2")
        .add::<f64>(&[0], &[])?;
    let mut numbers = Numbers::new()?;
    numbers.set_array("conductance", &[3], &[2.0, 1.5, 1.0])?;
    let data: &NumbersView = &numbers;
    let cooling = Operation {
        numbers: Some(data),
        ..Operation::new(
            "cooling",
            "example.duct/1",
            &["speed", "wall"],
            &[("heat_flux", "flux")],
        )
    };
    notice(&layout.create_contract("duct-model", 1, None, &[cooling], path)?);
    Ok(())
}

// --- the receiver ----------------------------------------------------------------

// The study as written: row IDs, values and units, bit for bit.
fn read_runs(runs: &StudyView) -> gamut::Result<bool> {
    let id = runs.text("file_id")?.unwrap_or_default();
    let marking = runs.text("marking")?;
    let rows = runs.rows()?;
    let speed = runs.typed_values::<f64>("speed")?;
    let units = runs.describe("speed")?.units;
    let revision = runs.revision()?.0.unwrap_or(0);
    println!(
        "study {} revision {revision}, {} rows",
        shown(&id),
        rows.len()
    );
    if let Some(marking) = &marking {
        println!("  marking: {}", shown(marking));
    }
    for (row, speed) in rows.iter().zip(&speed.values) {
        println!("  row {row}: speed {speed} {}", shown(&units));
    }
    let wall = runs.typed_values::<f64>("wall")?;
    Ok(id == "duct-runs"
        && revision == 1
        && marking.as_deref() == Some(MARKING)
        && rows == ROWS
        && speed.values == SPEED
        && units == "m/s"
        && wall.shape == [3, 3]
        && wall.values == WALL
        && runs.describe("wall")?.units == "K")
}

// Whether this application evaluates the contract, decided from its
// declarations alone; if so, the conductances.
fn recognize(model: &Contract) -> Result<Vec<f64>, Failure> {
    let id = model.identity();
    let ops = model.operations();
    println!("model {} revision {}", shown(&id.file_id), id.revision);
    for op in &ops {
        println!("  operation {}, type {}", shown(&op.name), shown(&op.type_));
    }
    let known = |op: &Operation<'_>| {
        op.type_ == "example.duct/1"
            && op.inputs == ["speed", "wall"]
            && op
                .results
                .iter()
                .map(|(r, k)| (r.as_str(), k.as_str()))
                .eq([("heat_flux", "flux")])
    };
    let numbers = match ops.as_slice() {
        [op] if known(op) => op.numbers,
        _ => None,
    };
    let Some(numbers) = numbers else {
        return Err("unsupported operation; example.duct/1 takes speed and wall".into());
    };

    let layout = model.layout();
    let wall = layout.describe("wall")?;
    let bounds = layout.input("wall")?.and_then(|input| input.bounds);
    let declared = wall.dtype == Dtype::Float64
        && wall.units == "K"
        && wall.shape() == [0, 3]
        && wall.dimensions[1].role == Role::Axis;
    let (true, Some((lower, upper))) = (declared, bounds) else {
        return Err("unsupported declaration of wall".into());
    };
    println!("  wall takes 3 temperatures per run, each from {lower} to {upper} K");

    let conductance = numbers.get_array::<f64>("conductance")?;
    if conductance.shape != [3] {
        return Err("invalid conductance data".into());
    }
    Ok(conductance.values)
}

// heat_flux = speed x sum over stations of conductance x (wall - 300 K), for
// the request's rows in its order.
fn evaluate(request: &Request, conductance: &[f64]) -> Result<Vec<f64>, Failure> {
    let inputs = request.inputs();
    let speed = inputs.typed_values::<f64>("speed")?;
    let wall = inputs.typed_values::<f64>("wall")?;
    let n = inputs.row_count()?;
    if speed.shape != [n] || wall.shape != [n, 3] {
        return Err("the request does not match the recognized model".into());
    }
    Ok(speed
        .values
        .iter()
        .zip(wall.values.chunks_exact(3))
        .map(|(speed, wall)| {
            speed
                * wall
                    .iter()
                    .zip(conductance)
                    .map(|(t, k)| k * (t - 300.0))
                    .sum::<f64>()
        })
        .collect())
}

fn run(dir: &Path, published: &mut bool) -> Result<(), Failure> {
    let file = |name: &str| dir.join(name).to_string_lossy().into_owned();
    let (runs_path, model_path, result_path) =
        (file("runs.nc"), file("model.nc"), file("prediction.nc"));
    write_runs(&runs_path)?;
    write_model(&model_path)?;

    let runs = exchange::open(&runs_path)?;
    if !read_runs(&runs)? {
        return Err("the study did not read back as written".into());
    }
    println!("read back exactly");
    let model = exchange::open_contract(&model_path)?;
    let conductance = recognize(&model)?;

    // The rows and their order are this program's choice.
    let request = model.prepare_request(&runs, &[12, LARGE_ROW], "duct-flux", 1)?;
    let rows = request.rows();
    let flux = evaluate(&request, &conductance)?;
    // The answer states its own shape and units; the library compares them
    // with the contract before it reads a value.
    let dimensions = [Dimension {
        role: Role::Row,
        name: "row".into(),
        extent: rows.len(),
    }];
    let answer = Answer {
        result: "heat_flux",
        units: "W m-2",
        dimensions: &dimensions,
        entities: &[],
        values: (&flux).into(),
    };
    let said = request.publish(rows, &[answer], &result_path)?;
    *published = true;
    notice(&said);

    let result = exchange::open(&result_path)?;
    let claim = result.attribution()?;
    let read = result.typed_values::<f64>("heat_flux")?;
    let claim = claim.ok_or("missing prediction attribution")?;
    if result.text("file_id")?.as_deref() != Some("duct-flux")
        || result.revision()? != (Some(1), None)
        || result.text("marking")?.as_deref() != Some(MARKING)
        || claim.model.file_id != "duct-model"
        || claim.model.revision != 1
        || claim.query.file_id != "duct-runs"
        || claim.query.revision != 1
        || result.describe("heat_flux")?.units != "W m-2"
        || result.rows()? != rows
        || read.values != flux
    {
        return Err("the prediction did not read back as written".into());
    };
    println!("prediction duct-flux revision 1, rows in the requested order");
    for (row, value) in rows.iter().zip(&read.values) {
        println!("  row {row}: heat_flux {value} W m-2");
    }
    // The attribution is this program's claim; no reader verifies it.
    println!(
        "  claims model {} revision {}, query {} revision {}",
        shown(&claim.model.file_id),
        claim.model.revision,
        shown(&claim.query.file_id),
        claim.query.revision
    );
    Ok(())
}

fn main() -> ExitCode {
    let args: Vec<String> = std::env::args().collect();
    let [_, dir] = args.as_slice() else {
        eprintln!("usage: receiver NEW_DIR");
        return ExitCode::from(2);
    };
    let dir = Path::new(dir);
    if let Err(e) = std::fs::create_dir(dir) {
        eprintln!("receiver: {e}; choose a new directory, an existing one is never reused");
        return ExitCode::from(2);
    }
    let mut published = false;
    match run(dir, &mut published) {
        Ok(()) => ExitCode::SUCCESS,
        Err(e) => {
            let state = if published {
                "prediction published, but "
            } else {
                "no prediction published: "
            };
            eprintln!("receiver: {state}{}", shown(&e.to_string()));
            ExitCode::from(if published { 3 } else { 1 })
        }
    }
}
