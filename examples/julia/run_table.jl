# A study with no mesh: a table of runs, each with its inputs and results.
#
# A sweep of a wing over Mach number and angle of attack. Each run records
# its inputs, whether the solver converged (a label), and its force
# coefficients, every one with its units. examples/01_run_table.py is the
# same program in Python and prints the same lines.
using GamutFile
using Printf

GamutFile.create("polar.gamut"; source="example sweep",
                 inputs=(mach=(units="1", role="condition"),
                         alpha=(units="degree", role="condition")),
                 labels=(status=(role="status", categories=["converged", "failed"]),),
                 results=(cl="1", cd="1"),
                 constants=(reference_area=(12.5, "m2"),),
                 title="Wing A polar") do study
    for mach in (0.6, 0.7, 0.8), alpha in -2:2:8
        cl = 0.11 * alpha / sqrt(1 - mach^2)          # stand-in for a solver
        cd = 0.008 + 0.04 * cl^2
        if mach == 0.8 && alpha == 8
            GamutFile.add_run!(study, (; mach, alpha, status="failed", cl="failed", cd="failed"))
        else
            GamutFile.add_run!(study, (; mach, alpha, status="converged", cl, cd))
        end
    end
end

GamutFile.open("polar.gamut") do study
    println(study.n_rows, " runs; ", GamutFile.describe(study).title)
    mach, alpha = GamutFile.values(study, "mach"), GamutFile.values(study, "alpha")
    cl = GamutFile.values(study, "cl"; rows=mach .== 0.7)
    println("lift at Mach 0.7: ", join((@sprintf("%.3f", v) for v in cl), " "))
    failed = GamutFile.values(study, "status") .== "failed"
    @printf("failed: Mach %.1f, alpha %g degree\n", mach[failed][1], alpha[failed][1])
    area = GamutFile.values(study, "reference_area")
    @printf("reference area: %g %s\n", area, GamutFile.describe(study, "reference_area").units)
end
