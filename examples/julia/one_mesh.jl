# Fields on one mesh shared by every run: eight runs written, a ninth
# added, then read.
#
# Flow past a cylinder with circulation (potential flow): every run uses the
# same mesh, so node k is the same point in every run, and a field reads as
# one block of runs x nodes. examples/02_one_mesh.py is the same program in
# Python and prints the same lines. Positions count from 1, also those of the
# points of a cell.
using GamutFile
using Printf

# A ring of quadrilaterals around a unit cylinder: 48 points round, 12 out.
n_theta, n_r = 48, 12
theta = range(0, 2π; length=n_theta + 1)[1:end-1]
radius = exp10.(range(0, log10(6); length=n_r))
t = vec([θ for θ in theta, ρ in radius])                # around each ring first
r = vec([ρ for θ in theta, ρ in radius])
points = hcat(r .* cos.(t), r .* sin.(t))
node(i, j) = (j - 1) * n_theta + mod1(i, n_theta)
quads = [[node(i, j), node(i + 1, j), node(i + 1, j + 1), node(i, j + 1)]
         for i in 1:n_theta, j in 1:n_r-1]
cells = (fill(9, length(quads)),                         # VTK type 9, a quadrilateral
         1:4:4 * length(quads) + 1,                      # where each cell starts
         reduce(vcat, vec(quads)))                       # the points of the cells
surface = [k <= n_theta ? "wall" : "field" for k in eachindex(t)]     # the first ring is the wall

# Stands for the solver: cp at every node for one value of circulation.
function solve(gamma)
    u_theta = -sin.(t) .* (1 .+ 1 ./ r .^ 2) .+ gamma ./ (2π .* r)
    u_r = cos.(t) .* (1 .- 1 ./ r .^ 2)
    return 1 .- (u_r .^ 2 .+ u_theta .^ 2)               # free stream speed 1
end

cylinder = GamutFile.Mesh(points, cells; point_data=(; surface))
GamutFile.create("cylinder.gamut"; source="example sweep",
                 inputs=(gamma=(units="m2 s-1", role="design"),),
                 results=(cp=(units="1", at="node"),),
                 mesh_labels=(surface=(at="node", categories=["field", "wall"]),),
                 meshes=(mesh="m",)) do study
    for gamma in range(0.0, 3.5; length=8)
        GamutFile.add_run!(study, (; gamma, cp=solve(gamma)); mesh=cylinder)
    end
end

GamutFile.open("cylinder.gamut"; mode="a") do study
    GamutFile.add_run!(study, (gamma=4.0, cp=solve(4.0)))
end

GamutFile.open("cylinder.gamut") do study
    println(study.type, " mesh, ", study.n_rows, " runs, ", GamutFile.describe(study, "mesh").n_points, " nodes")
    on_wall = GamutFile.values(study, "surface") .== "wall"          # true or false for each node
    lowest = minimum(GamutFile.values(study, "cp"; nodes=on_wall); dims=2)   # runs x wall nodes; each run's lowest
    println("lowest cp on the wall, by run: ", join((@sprintf("%.2f", v) for v in lowest), " "))
    top = GamutFile.values(study, "cp"; nodes=13)                    # node 13, the top, in every run
    println("cp at the top of the cylinder, run by run: ", join((@sprintf("%.2f", v) for v in top), " "))
end
