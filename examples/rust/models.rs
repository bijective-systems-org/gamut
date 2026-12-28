// Run examples/07_models.py in this folder first. This application
// evaluates the stored quadratic. Gamut writes the answers as studies.
use gamut::study::OpenStudy;

fn polynomial(request: &gamut::ModelRequest<'_>) -> gamut::Result<gamut::Answer> {
    if request.model_type != "example.polynomial" || request.kind != "values" || request.output != "cl" {
        return Err(gamut::Error::new("", format!("unsupported request for {}", request.model_type)));
    }
    let c = request.model.model_array::<f64>(request.id, "coefficients")?;
    let alpha = request.input::<f64>("alpha")?;
    if c.shape != [3] || alpha.shape.len() != 1 {
        return Err(gamut::Error::new("", "expected three coefficients and one angle per row"));
    }
    let lift = alpha.values.iter().map(|x| (c.values[0] * x + c.values[1]) * x + c.values[2]);
    Ok(lift.collect::<Vec<f64>>().into())
}

fn main() -> Result<(), gamut::Error> {
    let (answer, _) =
        gamut::evaluate("lift_model.gamut", &[("alpha", vec![2.2, 7.9].into())], "rust_answer.gamut", polynomial)?;
    let lift = OpenStudy::of_file(&answer)?.values::<f64>("cl", ..)?.values;
    println!("the model's lift at 2.2 and 7.9 degrees:{}",
             lift.iter().map(|v| format!(" {v:.2}")).collect::<String>());

    // An angle outside the range the model was fitted on is evaluated, and
    // reported (W4); the answer says for each row how far outside it lies.
    let (answer, warnings) =
        gamut::evaluate("lift_model.gamut", &[("alpha", vec![5.0, 12.0].into())], "rust_outside.gamut", polynomial)?;
    for warning in warnings {
        eprintln!("{warning}");
    }
    let outside = answer.outside("alpha", ..)?;
    println!("degrees outside the fitted range:{}", outside.iter().map(|v| format!(" {v}")).collect::<String>());
    Ok(())
}
