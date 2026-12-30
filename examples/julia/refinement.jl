# Runs on different meshes: a refinement study.
#
# The same flow on three meshes of increasing resolution, with the pressure
# stored per cell as a finite-volume solver reports it. Each run keeps its
# own mesh; reads take one run at a time. examples/04_changing_mesh.py is the
# same program in Python and prints the same lines. Positions count from 1.
using GamutFile
using Printf
include(joinpath(@__DIR__, "_cylinder.jl"))

GamutFile.create("refinement.gamut"; source="example refinement",
                 inputs=(cells_round=(units="1", role="condition"),),
                 results=(cp_min="1", cp=(units="1", at="cell")),
                 meshes=(mesh=(units="m", varies="mesh"),)) do study
    for n in (24, 48, 96)
        points, cells, _, _ = ring(; n_theta=n, n_r=n ÷ 4)
        corners = reshape(cells[3], 4, :)                             # four nodes per quad
        x = vec(sum(points[corners, 1]; dims=1)) ./ 4
        y = vec(sum(points[corners, 2]; dims=1)) ./ 4
        cp = pressure(atan.(y, x), hypot.(x, y))
        GamutFile.add_run!(study, (; cells_round=n, cp_min=minimum(cp), cp); mesh=GamutFile.Mesh(points, cells))
    end
end

GamutFile.open("refinement.gamut") do study
    rounds = GamutFile.values(study, "cells_round")
    for row in 1:study.n_rows
        mesh = GamutFile.mesh(study; row)
        @printf("%g cells round: %d nodes, %d cells, lowest cell cp %.3f\n", rounds[row],
                mesh.n_points, mesh.n_cells, minimum(mesh.cell_data["cp"]))
    end
end
