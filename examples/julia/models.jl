# The model examples/07_models.py fitted in Python, evaluated in Julia. Run
# that script first, in this folder: it writes lift_model.gamut. The model's
# type, example.polynomial, is this program's own software, registered
# below. Both print the same lines. The last part writes a model file from
# Julia, julia_model.gamut.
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
lift = GamutFile.values(answer, "cl")
close(answer)
println("the model's lift at 2.2 and 7.9 degrees: ", join([@sprintf("%.2f", v) for v in lift], " "))

# An angle outside the range the model was fitted on is evaluated, with a
# warning (W4), and the answer says for each row how far outside it lies.
answer = GamutFile.evaluate("lift_model.gamut", Dict("alpha" => [5.0, 12.0]))
outside = GamutFile.outside(answer, "alpha")
close(answer)
println("degrees outside the fitted range: ", join([@sprintf("%g", v) for v in outside], " "))

# To write a model, give its type a name and say which numbers to store.
GamutFile.model_type(::Polynomial) = "example.polynomial"
GamutFile.save(p::Polynomial) = Dict("coefficients" => p.coefficients)

alpha = [0.0, 2.0, 4.0, 6.0, 8.0, 10.0]
drag = 0.01 .+ 0.0005 .* alpha .^ 2
fitted = Polynomial([alpha .^ 2 alpha ones(6)] \ drag)     # least squares

GamutFile.create_model("julia_model.gamut"; writer="example fit",
                       parameters=Dict("alpha" => (units="degree", role="condition", lower=0.0, upper=10.0)),
                       scalars=Dict("cd" => (units="1", model="fit", output="cd"))) do model
    GamutFile.add_model!(model, "fit", fitted, ["alpha"])
end

answer = GamutFile.evaluate("julia_model.gamut", Dict("alpha" => [5.0]))
println("the Julia model's drag at 5 degrees: ", @sprintf("%.4f", GamutFile.values(answer, "cd")[1]))
close(answer)
