# A family of geometries that share one mesh topology.
#
# Three cylinders of different radius, meshed with the same topology, so
# node k is the same place on every member, each run at three circulations.
# The coordinates are stored once per member, which the earlier form of
# create declares. examples/03_geometry_family.py is the same program in
# Python and prints the same lines. Positions count from 1.
using GamutFile
using Printf
include(joinpath(@__DIR__, "_cylinder.jl"))

base, (types, offsets, corners), _, _ = ring()
members = ["slim" => 0.8, "base" => 1.0, "wide" => 1.2]

GamutFile.create("family.gamut"; writer="example family", mesh="shared", per="group:member",
                 coordinates=(units="m", axes=2),
                 labels=(member=(role="group", categories=first.(members)),
                         split=(role="split", categories=["train", "test"])),
                 generalisation_group="member",
                 parameters=(gamma=(units="m2 s-1", role="condition"),),
                 fields=(cp=(units="1", at="node"),)) do study
    # set_mesh! counts the points of cells from 0, as the file does.
    GamutFile.set_mesh!(study; cells=(types, offsets .- 1, corners .- 1), n_nodes=size(base, 1))
    for (name, radius) in members
        points, _, t, r = ring(; radius)
        for gamma in (0.0, 2.0, 4.0)
            GamutFile.add_run!(study, (; member=name, gamma, split=name == "wide" ? "test" : "train");
                               fields=(cp=pressure(t, r; radius, gamma),), points)
        end
    end
end

GamutFile.open("family.gamut") do study
    member = GamutFile.values(study, "member")
    println(study.n_rows, " runs on ", length(unique(member)), " members of one topology")
    for name in GamutFile.describe(study, "member").categories
        row = findfirst(==(name), member)
        @printf("  %s: first node at x = %.2f m\n", name, GamutFile.mesh(study; row).points[1, 1])
    end
    cp = GamutFile.values(study, "cp"; nodes=1)
    println("cp at the first node, run by run: ", join((@sprintf("%.2f", v) for v in cp), " "))
    test = GamutFile.values(study, "split") .== "test"
    println("held out for testing: ", sum(test), " runs of ", join(unique(member[test]), ", "))
end
