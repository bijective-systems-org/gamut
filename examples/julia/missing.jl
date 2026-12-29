# What some runs do not have, and why, in gamut/2: three brackets.
#
# The first is welded and has no bolt. The solver gave no stress in one cell
# of the second, and the mesher failed on the third.
# examples/12_missing_values.py is the same program in Python and prints the
# same lines. Positions count from 1.
using GamutFile
using Printf

"""Stands for the mesher: n square cells in a row."""
function strip_of(n)
    points = reduce(vcat, [10.0x 10.0y] for y in 0:1 for x in 0:n)
    corners = [k + step for k in 1:n for step in (0, 1, n + 2, n + 1)]
    return GamutFile.Mesh(points, (fill(9, n), 1:4:4n + 1, corners))
end

GamutFile.create("brackets.gamut"; format="gamut/2",
                 inputs=(width=(units="mm", role="design"),),
                 results=(mass="kg", bolt_force="N", stress=(units="MPa", at="cell")),
                 meshes=(bracket=(units="mm", varies="mesh"),)) do study
    GamutFile.add_run!(study, (width=20.0, mass=0.11, bolt_force="not applicable", stress=[80.0, 95.0]);
                       mesh=strip_of(2))
    GamutFile.add_run!(study, (width=30.0, mass=0.16, bolt_force=410.0, stress=[61.0, NaN, 70.0]);
                       mesh=strip_of(3), reasons=(stress="failed",))
    GamutFile.add_run!(study, (width=40.0, mass=0.21, bolt_force="failed"); mesh="failed")
end

GamutFile.open("brackets.gamut") do study
    println(study)
    width, force = GamutFile.values(study, "width"), GamutFile.values(study, "bolt_force")
    no_force, no_mesh = GamutFile.reasons(study, "bolt_force"), GamutFile.reasons(study, "bracket")   # "" where there is one
    for row in 1:study.n_rows
        bolt = isempty(no_force[row]) ? @sprintf("%g N", force[row]) : no_force[row]
        stress = if isempty(no_mesh[row])
            @sprintf("highest stress %g MPa", maximum(filter(!isnan, GamutFile.values(study, "stress"; rows=row))))
        else
            "no mesh, " * no_mesh[row]
        end
        @printf("%g mm: bolt force %s; %s\n", width[row], bolt, stress)
    end
end

GamutFile.create("plates.gamut"; format="gamut/2", n_rows=3) do study
    GamutFile.add_quantity!(study, "width", "mm", [20.0, 30.0, 40.0]; role="design")
    GamutFile.add_quantity!(study, "hole", "mm", [NaN, 6.0, 8.0]; reasons="not applicable")    # no role
    GamutFile.add_quantity!(study, "mass", "kg", [0.12, 0.17, 0.23]; role="result")
end

GamutFile.open("plates.gamut") do study
    println("inputs: ", join(GamutFile.names(study, "inputs"), " "))
    println("neither input nor result: ", join(GamutFile.names(study, "other"), " "))
    hole, no_hole = GamutFile.values(study, "hole"), GamutFile.reasons(study, "hole")
    println("hole: ", join((isempty(why) ? @sprintf("%g mm", d) : why for (d, why) in zip(hole, no_hole)), ", "))
end
