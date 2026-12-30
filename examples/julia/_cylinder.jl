# The ring of quadrilaterals around a cylinder that several examples share,
# as examples/_cylinder.py.

"""Points (nodes × 2), cells (types, offsets, connectivity, counted from 1) and
the polar coordinates of each node, for a ring of quads around a cylinder."""
function ring(; n_theta=48, n_r=12, radius=1.0, outer=6.0)
    theta = range(0, 2π; length=n_theta + 1)[1:end-1]
    rings = radius .* exp10.(range(0, log10(outer); length=n_r))
    t = vec([θ for θ in theta, ρ in rings])            # around each ring first
    r = vec([ρ for θ in theta, ρ in rings])
    points = hcat(r .* cos.(t), r .* sin.(t))
    node(i, j) = (j - 1) * n_theta + mod1(i, n_theta)
    quads = [[node(i, j), node(i + 1, j), node(i + 1, j + 1), node(i, j + 1)] for i in 1:n_theta, j in 1:n_r-1]
    cells = (fill(9, length(quads)),                    # VTK quadrilateral
             1:4:4 * length(quads) + 1,
             reduce(vcat, vec(quads)))
    return points, cells, t, r
end

"""Pressure coefficient of potential flow past a cylinder with circulation
gamma, free stream speed 1."""
function pressure(t, r; radius=1.0, gamma=0.0)
    u_r = cos.(t) .* (1 .- radius^2 ./ r .^ 2)
    u_t = -sin.(t) .* (1 .+ radius^2 ./ r .^ 2) .+ gamma ./ (2π .* r)
    return 1 .- (u_r .^ 2 .+ u_t .^ 2)
end
