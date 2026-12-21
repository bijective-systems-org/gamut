# The model examples/07_models.py fitted in Python, evaluated in Julia. Run
# that script first, in this folder: it writes lift_model.gamut. The model's
# type, example.polynomial, is this program's own software, registered
# below. Both print the same lines.
using GamutFile
using Printf

# A polynomial in alpha, its coefficients highest power first.
struct Polynomial
    coefficients::Vector{Float64}
end

function GamutFile.call(p::Polynomial, inputs, wanted)
    x = Float64.(inputs["alpha"])
    y = foldl((acc, c) -> acc .* x .+ c, p.coefficients; init=zeros(length(x)))
    return Dict(w[1] => Dict("values" => y) for w in wanted)
end

GamutFile.register_model_type("example.polynomial", numbers -> Polynomial(numbers["coefficients"]))

answer = GamutFile.evaluate("lift_model.gamut", Dict("alpha" => [2.2, 7.9]))
lift = GamutFile.get_scalar(answer, "cl")
close(answer)
println("the model's lift at 2.2 and 7.9 degrees: ", join([@sprintf("%.2f", v) for v in lift], " "))

# An angle outside the range the model was fitted on is evaluated, with a
# warning (W4), and the answer says for each row how far outside it lies.
answer = GamutFile.evaluate("lift_model.gamut", Dict("alpha" => [5.0, 12.0]))
outside = GamutFile.outside(answer, "alpha")
close(answer)
println("degrees outside the fitted range: ", join([@sprintf("%g", v) for v in outside], " "))
