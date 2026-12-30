# Uncertainty and gradients beside the values they describe.
#
# Each run stores a lift coefficient with its standard deviation and two
# quantiles (from an ensemble), and its derivative with respect to angle of
# attack (from an adjoint). Each statistic names the result it describes, so
# a reader finds them without naming conventions.
# examples/06_uncertainty_gradients.py is the same program in Python and
# prints the same lines.
using GamutFile
using Printf

GamutFile.create("uncertain.gamut"; source="example ensemble",
                 inputs=(alpha=(units="degree", role="condition"),),
                 results=(cl="1",
                          cl_std=(units="1", of="cl", statistic="std"),
                          cl_p05=(units="1", of="cl", statistic="quantile", q=0.05),
                          cl_p95=(units="1", of="cl", statistic="quantile", q=0.95),
                          dcl_dalpha=(units="degree-1", of="cl", with_respect_to="alpha"))) do study
    for alpha in 0.0:8.0
        cl, spread = 0.11 * alpha, 0.01 + 0.002 * alpha
        GamutFile.add_run!(study, (; alpha, cl, cl_std=spread, cl_p05=cl - 1.645 * spread,
                                   cl_p95=cl + 1.645 * spread, dcl_dalpha=0.11))
    end
end

GamutFile.open("uncertain.gamut") do study
    quantiles, derivative = Dict{Float64,String}(), ""
    for name in GamutFile.names(study, "results")
        relation = GamutFile.describe(study, name).relation
        (relation === nothing || relation.of != "cl") && continue
        if relation.statistic == "std"
            println("the std of cl: ", name)
        elseif relation.statistic == "quantile"
            quantiles[relation.q] = name
        else
            derivative = name
        end
    end
    println("its 0.05 and 0.95 quantiles: ", quantiles[0.05], " ", quantiles[0.95])
    println("its derivative with respect to alpha: ", derivative)
    low, high = GamutFile.values(study, quantiles[0.05]), GamutFile.values(study, quantiles[0.95])
    @printf("90%% band at 8 degrees: %.3f to %.3f\n", low[end], high[end])
end
