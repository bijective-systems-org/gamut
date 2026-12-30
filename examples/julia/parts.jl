# Select runs by condition and nodes by zone.
#
# This example writes pressure relative to the free stream in Pa and speed
# in m s⁻¹. It converts the selected values to kPa and km/h for display.
# examples/08_selecting_parts.py is the same program in Python and prints
# the same lines. Positions count from 1.
using GamutFile
using Printf
include(joinpath(@__DIR__, "_cylinder.jl"))

points, cells, t, r = ring()
surface = [ρ == minimum(r) ? "wall" : "field" for ρ in r]
cylinder = GamutFile.Mesh(points, cells; point_data=(; surface))
GamutFile.create("parts.gamut"; format="gamut/1", source="example parts",
                 inputs=(gamma=(units="m2 s-1", role="condition"),
                         speed=(units="m s-1", role="condition")),
                 labels=(status=(role="status", categories=["converged", "failed"]),),
                 results=(p=(units="Pa", at="node"),),
                 mesh_labels=(surface=(at="node", categories=["field", "wall"]),),
                 meshes=(mesh="m",)) do study
    for speed in (10.0, 20.0, 40.0), gamma in (0.0, 2.0, 4.0)
        q = 0.5 * 1.225 * speed^2                               # dynamic pressure, air at sea level
        cp = pressure(t, r; gamma=gamma / speed)                # the helper has free stream speed 1
        GamutFile.add_run!(study, (; gamma, speed, status="converged", p=q .* cp);
                           mesh=cylinder)                       # relative to the free stream
    end
end

GamutFile.open("parts.gamut") do study
    speed, gamma = GamutFile.values(study, "speed"), GamutFile.values(study, "gamma")
    rows = (speed .>= 20) .& (gamma .> 1) .& (GamutFile.values(study, "status") .== "converged")
    println("chosen: ", sum(rows), " runs")
    on_wall = GamutFile.values(study, "surface") .== "wall"
    p_wall = GamutFile.values(study, "p"; rows, nodes=on_wall) ./ 1000          # stored in Pa, shown in kPa
    @printf("wall pressure: %d runs x %d nodes, lowest %.3f kPa\n", size(p_wall)..., minimum(p_wall))
    println("speeds in km/h: ", join((@sprintf("%.1f", v) for v in speed[rows] .* 3.6), " "))   # stored in m s-1
end
