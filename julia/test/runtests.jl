# The Julia package over the shared core: each kind of study written with
# the package and read back with it, the refusals, and model files evaluated
# by test-only model types registered here; then the gamut/2 exchange
# (exchange.jl), the calls for both formats (shared.jl) and frames (frames.jl).
using Test
using GamutFile

# A test-only model type: offset + weights · each row's input values side by
# side in the order of columns (an array gives all of its values).
struct Affine
    columns::Vector{String}
    weights::Vector{Float64}
    offset::Float64
end
GamutFile.model_type(::Affine) = "test.affine"
GamutFile.save(m::Affine) =
    Dict{String,Any}("columns" => m.columns, "weights" => m.weights, "offset" => m.offset)
load_affine(n) = Affine(n["columns"], n["weights"], n["offset"])
# The array type each input last reached an Affine model as.
const INPUT_TYPES = Dict{String,Type}()
function GamutFile.call(m::Affine, inputs, wanted)
    for c in m.columns
        INPUT_TYPES[c] = typeof(inputs[c])
    end
    x = hcat((Float64.(inputs[c]) for c in m.columns)...)       # rows × values
    y = m.offset .+ x * m.weights
    return Dict{String,Any}(w[1] => Dict{String,Any}("values" => y) for w in wanted)
end

# Any type's numbers, stored as given; nothing here computes them.
struct Stored
    type::String
    numbers::Dict{String,Any}
end
GamutFile.model_type(m::Stored) = m.type
GamutFile.save(m::Stored) = m.numbers

# A test-only model type: its field answer is the array it reads, rows ×
# sites × 1, or sites × rows when its layout says so.
struct Passthrough
    input::String
    layout::String
end
GamutFile.model_type(::Passthrough) = "test.passthrough"
GamutFile.save(m::Passthrough) = Dict{String,Any}("input" => m.input, "layout" => m.layout)
load_passthrough(n) = Passthrough(n["input"], n["layout"])
function GamutFile.call(m::Passthrough, inputs, wanted)
    v = inputs[m.input]
    answer = m.layout == "sites first" ? permutedims(v) : reshape(v, size(v)..., 1)
    return Dict{String,Any}(w[1] => Dict{String,Any}("values" => answer) for w in wanted)
end

# A test type registered while f runs, and removed after.
function registered(f, name, loader)
    GamutFile.register_model_type(name, loader)
    try
        f()
    finally
        delete!(GamutFile.LOADERS, name)
    end
end

function grid(nx, ny)
    # Node k = j * nx + i at (i, j), one row per node.
    pts = zeros(nx * ny, 2)
    for j in 0:ny-1, i in 0:nx-1
        pts[j * nx + i + 1, :] = [i, j]
    end
    conn = Int64[]
    for j in 0:ny-2, i in 0:nx-2
        a = j * nx + i
        append!(conn, (a, a + 1, a + nx + 1, a + nx))
    end
    n = (nx - 1) * (ny - 1)
    return pts, (fill(UInt8(9), n), collect(Int64, 0:4:4n), conn)
end

# A matrix whose transpose is one of its own type, as a sparse or a diagonal
# one's is: it is not in memory as the core reads it.
struct Permuted{T} <: AbstractMatrix{T}
    values::Matrix{T}
end
Base.size(a::Permuted) = size(a.values)
Base.getindex(a::Permuted, i::Int, j::Int) = a.values[i, j]
Base.permutedims(a::Permuted, order) = Permuted(permutedims(a.values, order))

# A logger that throws on every message, for the marking notice's fallback.
struct Throwing <: Base.CoreLogging.AbstractLogger end
Base.CoreLogging.min_enabled_level(::Throwing) = Base.CoreLogging.Debug
Base.CoreLogging.shouldlog(::Throwing, args...) = true
Base.CoreLogging.catch_exceptions(::Throwing) = false
Base.CoreLogging.handle_message(::Throwing, args...; kw...) = error("logger failed")

mktempdir() do tmp
    @testset "only a core of this major version is called" begin
        # Gamut 2 looks for these names, beside it and in build/: it never finds this core.
        @test !(GamutFile.library_name() in ("libgamut.so", "libgamut.dylib", "gamut.dll"))
        @test GamutFile.CORE_MAJOR == pkgversion(GamutFile).major
        @test first(split(GamutFile.version(), '.')) == string(GamutFile.CORE_MAJOR)
        @test GamutFile.check_major("core", "$(GamutFile.CORE_MAJOR).0.0.dev0") === nothing
        for v in ("2.3.2", "30.0.0", "", "unknown")
            e = try GamutFile.check_major("/elsewhere/libgamut.so", v); nothing catch e; e end
            @test e isa GamutError && occursin("is the Gamut $v core", e.message) &&
                  occursin("GAMUT_LIBRARY", e.message)
        end
        @test_logs (:warn, r"older than this package.*GAMUT_LIBRARY"s) GamutFile.warn_older("core", "3.0.0")
        @test_logs GamutFile.warn_older("core", string(pkgversion(GamutFile)))
        @test_logs GamutFile.warn_older("core", "3.99.0")
        @test_throws ErrorException GamutFile.open_core(joinpath(tmp, GamutFile.library_name()))
        text = joinpath(tmp, "not-a-library")
        write(text, "text")
        @test_throws GamutError GamutFile.open_core(text)
        julia = first(filter(p -> startswith(basename(p), "libjulia"), GamutFile.Libdl.dllist()))
        e = try GamutFile.open_core(julia); nothing catch e; e end
        @test e isa GamutError && occursin("it has no gamut_version", e.message)
    end

    @testset "a table, one run at a time" begin
        p = joinpath(tmp, "polar.gamut")
        GamutFile.create(p; writer="tests",
                      parameters=Dict("mach" => (units="1", role="condition"), "alpha" => "degree"),
                      labels=Dict("status" => (role="status", categories=["converged", "failed"])),
                      scalars=Dict("cl" => "1", "cd" => "1"),
                      constants=Dict("s_ref" => (12.5, "m2")), title="Wing A polar") do s
            for i in 0:19
                id = GamutFile.add_run!(s, Dict("mach" => 0.3 + 0.01i, "alpha" => Float64(i % 5),
                                             "status" => i == 7 ? "failed" : "converged",
                                             "cl" => 0.1 * (i % 5), "cd" => 0.01f0))
                @test id == i
            end
        end
        GamutFile.open(p) do f
            @test f.kind == "data" && f.type == "table" && f.row_count == 20
            @test GamutFile.describe(f)["title"] == "Wing A polar"
            @test GamutFile.get_scalar(f, "cl"; rows=1:3) ≈ [0.0, 0.1, 0.2]
            @test GamutFile.get_label(f, "status"; rows=8) == "failed"       # 1-based
            @test GamutFile.get_constant(f, "s_ref") == 12.5
            for (name, call) in ("mach" => "get_parameter", "status" => "get_label", "cl" => "get_scalar")
                e = try GamutFile.get_constant(f, name); nothing catch x; x end
                @test e isa GamutError && e.message == "$name is not a constant; read it with $call"
            end
            @test eltype(GamutFile.get_scalar(f, "cd")) == Float32             # as given
            @test GamutFile.get_row_ids(f) == collect(0:19)
            @test GamutFile.select(f, "status == failed") == [8]
            t = GamutFile.table(f)
            @test t["status"][8] == "failed"
        end
    end

    @testset "a refused threads value leaves the file closed" begin
        p = joinpath(tmp, "threads.gamut")
        GamutFile.create(p; writer="tests", parameters=Dict("x" => "1")) do s
            GamutFile.add_run!(s, Dict("x" => 1.0))
        end
        @test_throws GamutError GamutFile.open(p; threads=0)
        GamutFile.open(p; mode="a") do s                 # no handle was left open
            GamutFile.add_run!(s, Dict("x" => 2.0))
        end
        @test GamutFile.open(f -> f.row_count, p) == 2
    end

    @testset "a field given nodes × runs is refused" begin
        p = joinpath(tmp, "transposed.gamut")
        pts, cells = grid(4, 3)
        prun = permutedims(reshape(collect(0.0:6*12-1), 12, 6))     # runs × nodes
        GamutFile.create(p; writer="tests", mesh="shared", per="fixed", coordinates=(units="m", axes=2),
                      parameters=Dict("mach" => "1"), fields=Dict("p" => (units="Pa", at="node"))) do s
            GamutFile.set_mesh!(s; points=pts, cells=cells)
            mach = Dict("mach" => collect(0.1:0.1:0.6))
            e = try GamutFile.add_runs!(s, mach; fields=Dict("p" => permutedims(prun))); nothing catch x; x end
            @test e isa GamutError && occursin("first axis has 12 entries but the batch has 6 runs", e.message)
            GamutFile.add_runs!(s, mach; fields=Dict("p" => prun))
        end
        GamutFile.open(p) do f
            @test GamutFile.get_field(f, "p") == prun
        end
    end

    @testset "a sweep on one mesh, region reads" begin
        p = joinpath(tmp, "sweep.gamut")
        pts, cells = grid(4, 3)
        prun = reshape(Float32.(0:6*12-1), 12, 6)'          # runs × nodes
        GamutFile.create(p; writer="tests", mesh="shared", per="fixed",
                      coordinates=(units="m", axes=2),
                      parameters=Dict("mach" => "1"),
                      mesh_labels=Dict("zone" => (at="cell", categories=["inlet", "wall"])),
                      fields=Dict("p" => (units="Pa", at="node"),
                                  "u" => (units="m s-1", at="cell", vector="velocity", axis="x"))) do s
            GamutFile.set_mesh!(s; points=pts, cells=cells, labels=Dict("zone" => [0, 0, 0, 1, 1, 1]))
            GamutFile.add_runs!(s, Dict("mach" => collect(0.1:0.1:0.6));
                             fields=Dict("p" => prun, "u" => zeros(6, 6)))
        end
        GamutFile.open(p) do f
            @test f.type == "shared" && f.row_count == 6
            @test GamutFile.get_field(f, "p") == prun
            @test GamutFile.get_field(f, "p"; rows=2:3, nodes=[1, 5, 12]) == prun[2:3, [1, 5, 12]]
            @test GamutFile.get_field(f, "p"; rows=4) == prun[4, :]
            e = try GamutFile.get_field(f, "p"; cells=[1]); nothing catch x; x end
            @test e isa GamutError && occursin("p is a node field: choose its sites with nodes, not cells", e.message)
            e = try GamutFile.get_field(f, "u"; nodes=[1]); nothing catch x; x end
            @test e isa GamutError && occursin("u is a cell field: choose its sites with cells, not nodes", e.message)
            @test GamutFile.get_field(f, "u"; rows=1, cells=[2]) == [0.0]
            e = try GamutFile.get_field(f, "mach"; nodes=:); nothing catch x; x end
            @test e === nothing || !occursin("choose its sites", e.message)   # left to the core
            e = try GamutFile.get_field(f, "p"; nodes=[1], cells=[1]); nothing catch x; x end
            @test e isa GamutError && occursin("nodes or cells, not both", e.message)
            @test GamutFile.get_points(f) == pts
            types, offsets, conn = GamutFile.get_cells(f)
            @test types == cells[1] && offsets == cells[2] && conn == cells[3]   # 0-based nodes
            @test GamutFile.get_mesh_label(f, "zone") == [0, 0, 0, 1, 1, 1]
            @test GamutFile.get_label_codes(f, "zone") == GamutFile.get_mesh_label(f, "zone")
            @test GamutFile.get_mesh_label(f, "zone"; row=1) == GamutFile.get_mesh_label(f, "zone")
            for name in ("p", "mach")                              # a value is never cut to a code
                e = try GamutFile.get_mesh_label(f, name); nothing catch x; x end
                @test e isa GamutError && e.message == "no mesh label $(repr(name))"
                @test_throws GamutError GamutFile.get_label_codes(f, name)
            end
            @test GamutFile.categories(f, "zone") == ["inlet", "wall"]
            @test_throws GamutError GamutFile.categories(f, "mach")
            @test GamutFile.related(f, "u")["vector"] == ["u"]
        end
        # Threads give the same answer.
        a = GamutFile.open(f -> GamutFile.get_field(f, "p"; rows=2:5, nodes=3:9), p)
        b = GamutFile.open(f -> GamutFile.get_field(f, "p"; rows=2:5, nodes=3:9), p; threads=4)
        @test a == b
    end

    @testset "a family: geometry per member" begin
        p = joinpath(tmp, "family.gamut")
        pts, cells = grid(3, 3)
        geometry = Dict(m => Float32.(pts .* (1 + k)) for (k, m) in enumerate(["c", "a", "b"]))
        GamutFile.create(p; writer="TopoLink", mesh="shared", per="group:member",
                      coordinates=(units="m", axes=2),
                      labels=Dict("member" => (role="group", categories=["a", "b", "c"])),
                      parameters=Dict("mach" => "1"), fields=Dict("p" => (units="Pa", at="node"))) do s
            GamutFile.set_mesh!(s; cells=cells, n_nodes=9)
            members = ["c", "c", "a", "a"]
            GamutFile.add_runs!(s, Dict("member" => members, "mach" => [5.0, 8.0, 5.0, 8.0]);
                             fields=Dict("p" => ones(4, 9)), points=[geometry[m] for m in members])
            @test_throws GamutError GamutFile.add_runs!(s, Dict("member" => ["b", "b"], "mach" => [1.0, 2.0]);
                                                      points=[geometry["b"], geometry["a"]])
            # A list of another length pairs geometries with the wrong runs.
            for given in (["a", "b", "b"], ["a"])
                e = try
                    GamutFile.add_runs!(s, Dict("member" => ["a", "b"], "mach" => [1.0, 2.0]);
                                     points=[geometry[m] for m in given])
                    nothing
                catch x
                    x
                end
                @test e isa GamutError && e.rule == "E5" && occursin("one per run", e.message)
            end
            e = try
                GamutFile.add_runs!(s, Dict("member" => ["a", "b"], "mach" => [1.0, 2.0]);
                                 points=[nothing, geometry["b"]], mesh_labels=fill(nothing, 3))
                nothing
            catch x
                x
            end
            @test e isa GamutError && e.rule == "E5"
            # A known member may come without its geometry, but not with cells alone.
            e = try
                GamutFile.add_runs!(s, Dict("member" => ["b"], "mach" => [1.0]); points=[nothing],
                                 cells=[(UInt8[5], [0, 3], [0, 1, 2])])
                nothing
            catch x
                x
            end
            @test e isa GamutError && occursin("points", e.message)
        end
        GamutFile.open(p; mode="a") do s
            GamutFile.add_run!(s, Dict("member" => "b", "mach" => 5.0); fields=Dict("p" => zeros(9)),
                            points=geometry["b"])
        end
        GamutFile.open(p) do f
            @test f.row_count == 5
            @test GamutFile.get_points(f; row=1) == geometry["c"]
            @test GamutFile.get_points(f; row=5) == geometry["b"]
        end
        @test isempty(GamutFile.validate(p))
    end

    @testset "a changing mesh, one row at a time" begin
        p = joinpath(tmp, "remeshed.gamut")
        big, bigcells = grid(4, 4)
        small, smallcells = grid(2, 2)
        GamutFile.create(p; writer="tests", mesh="changing", per="run",
                      coordinates=(units="m", axes=2), parameters=Dict("r" => "m"),
                      fields=Dict("p" => (units="Pa", at="node"))) do s
            GamutFile.add_run!(s, Dict("r" => 1.0); fields=Dict("p" => collect(0.0:15.0)),
                            points=big, cells=bigcells)
            GamutFile.add_run!(s, Dict("r" => 2.0); fields=Dict("p" => collect(100.0:103.0)),
                            points=small, cells=smallcells)
        end
        GamutFile.open(p) do f
            @test f.type == "changing"
            @test GamutFile.get_field(f, "p"; rows=2) == collect(100.0:103.0)
            @test size(GamutFile.get_points(f; row=1)) == (16, 2)
            types, offsets, conn = GamutFile.get_cells(f; row=2)
            @test types == [9] && conn == [0, 1, 3, 2]
            @test_throws GamutError GamutFile.get_field(f, "p")
            @test_throws GamutError GamutFile.get_cells(f)
        end
    end

    @testset "a derivative along each axis is its own entry" begin
        pts, cells = grid(2, 2)
        p = joinpath(tmp, "derivatives.gamut")
        GamutFile.create(p; writer="t", mesh="shared", per="fixed", coordinates=(units="m", axes=2),
                      scalars=Dict("cl" => "1"),
                      fields=Dict(k => (units="m-1", at="node", of="cl", with_respect_to="coordinates", axis=a)
                                  for (k, a) in ("dcl_dx" => "x", "dcl_dy" => "y"))) do s
            GamutFile.set_mesh!(s; points=pts, cells=cells)
            GamutFile.add_run!(s, Dict("cl" => 1.0); fields=Dict("dcl_dx" => zeros(4), "dcl_dy" => zeros(4)))
        end
        GamutFile.open(p) do f
            @test GamutFile.related(f, "cl")["derivatives"] ==
                  Dict("coordinates:x" => "dcl_dx", "coordinates:y" => "dcl_dy")
        end
    end

    @testset "of two results that describe one alike, both are named" begin
        p = joinpath(tmp, "two_stds.gamut")
        q(name, value) = name => (units="1", of="cl", statistic="quantile", q=value)
        d(name) = name => (units="1", of="cl", with_respect_to="x")
        scalars = Dict("cl" => "1", "cl_model" => (units="1", of="cl", statistic="std"),
                       "cl_noise" => (units="1", of="cl", statistic="std"),
                       q("p05", 0.05), q("p05_mc", 0.05), q("p95", 0.95), d("adjoint"), d("differences"))
        GamutFile.create(p; writer="t", parameters=Dict("x" => "1"), scalars=scalars) do s
            GamutFile.add_run!(s, Dict{String,Any}("x" => 1.0, (k => 1.0 for k in keys(scalars))...))
        end
        GamutFile.open(p) do f
            r = @test_logs((:warn, r"std, cl_model and cl_noise"), (:warn, r"quantile 0.05, p05 and p05_mc"),
                           (:warn, r"derivative by x, adjoint and differences"), match_mode=:any, GamutFile.related(f, "cl"))
            @test r["std"] == "cl_noise" && r["quantiles"] == Dict(0.05 => "p05_mc", 0.95 => "p95") &&
                  r["derivatives"] == Dict("x" => "differences")
            @test_logs GamutFile.related(f, "p95")
        end
    end

    @testset "an integer is read as a float only when it is exact" begin
        p = joinpath(tmp, "wide_integers.gamut")
        GamutFile.create(p; writer="t", parameters=Dict("n" => (units="1", dtype="int64"))) do s
            GamutFile.add_runs!(s, Dict("n" => [2^60, 2^53 + 1, typemax(Int64)]))
        end
        GamutFile.open(p) do f
            @test GamutFile.get_scalar(f, "n"; rows=1) === 2.0^60
            for rows in (nothing, 2, 3)
                e = try GamutFile.get_scalar(f, "n"; rows); nothing catch x; x end
                @test e isa GamutError && e.rule == "E4"
            end
        end
    end

    @testset "a Bool note is an integer note" begin
        p = joinpath(tmp, "notes.gamut")
        GamutFile.create(p; writer="t") do s
            GamutFile.set_note!(s, "flag", true)
            GamutFile.set_note!(s, "n", 3)
            GamutFile.set_note!(s, "x", 1.5)
        end
        kinds = GamutFile.open(p) do f
            k, t, v = (Ref{Ptr{Cvoid}}(C_NULL) for _ in 1:3)
            ccall(GamutFile.sym(:gamut_notes), Cint, (Ptr{Cvoid}, Ref{Ptr{Cvoid}}, Ref{Ptr{Cvoid}},
                  Ref{Ptr{Cvoid}}, Ptr{Cvoid}), f.handle, k, t, v, C_NULL)
            names, kinds, _ = GamutFile.take_strings(k[]), GamutFile.take_strings(t[]), GamutFile.take_strings(v[])
            Dict(zip(names, kinds))
        end
        @test kinds == Dict("flag" => "int", "n" => "int", "x" => "float")
    end

    @testset "refusals carry rules and add nothing" begin
        p = joinpath(tmp, "bad.gamut")
        e = try GamutFile.create(p; writer="t", parameters=Dict("x" => "m//s")); nothing catch x; x end
        @test e isa GamutError && e.rule == "E7" && !isfile(p)
        e = try
            GamutFile.create(p; writer="t", mesh="shared", per="fixed", coordinates=(units="m", axes=2),
                          fields=Dict("p" => (units="Pa", at="node")), scalars=Dict("p" => "Pa"))
            nothing
        catch x
            x
        end
        @test e isa GamutError && e.rule == "E8" && !isfile(p)
        @test_throws GamutError GamutFile.create(p; writer="t", parameter=Dict("x" => "m"))
        for bits in (2^32 + 10, -2^32 + 3, 4.5, true, [2, 3])
            @test_throws GamutError GamutFile.create(p; writer="t", scalars=(p="Pa",), round_bits=(p=bits,))
            @test !isfile(p)
        end
        e = try GamutFile.create(p; writer="t", mesh="shared"); nothing catch x; x end
        @test e isa GamutError && e.rule == "E6" && !isfile(p)
        for bound in ((lower=0.0,), (upper=1.0,))
            e = try GamutFile.create(p; writer="t", parameters=Dict("x" => (units="1", bound...))); nothing catch x; x end
            @test e isa GamutError && e.rule == "E16" && !isfile(p)
        end
        GamutFile.create(joinpath(tmp, "wide.gamut"); writer="t", mesh="shared", per="fixed",
                      coordinates=(units="m", axes=2)) do s
            e = try GamutFile.set_mesh!(s; points=[2^53+1 0; 0 1]); nothing catch x; x end
            @test e isa GamutError && e.rule == "E4"
            GamutFile.set_mesh!(s; points=[2 0; 0 1])            # integers that fit are taken exactly
        end
        @test GamutFile.open(f -> GamutFile.get_points(f), joinpath(tmp, "wide.gamut")) == [2.0 0.0; 0.0 1.0]
        GamutFile.create(joinpath(tmp, "counts.gamut"); writer="t", parameters=Dict("x" => "1"),
                      scalars=Dict("y" => "1")) do s
            e = try GamutFile.add_runs!(s, Dict("x" => [1.0, 2.0], "y" => [1.0])); nothing catch x; x end
            @test e isa GamutError && e.rule == "E5" && occursin("given x 2, y 1", e.message)
        end
        pts, cells = grid(2, 2)
        GamutFile.create(joinpath(tmp, "cells.gamut"); writer="t", mesh="shared", per="fixed",
                      coordinates=(units="m", axes=2)) do s
            for offsets in (Int64[0], Int64[0, 4, 9])
                e = try GamutFile.set_mesh!(s; points=pts, cells=(cells[1], offsets, cells[3])); nothing catch x; x end
                @test e isa GamutError && e.rule == "E5"
            end
            GamutFile.set_mesh!(s; points=pts, cells=cells)
        end
        e = try
            GamutFile.create(p; writer="t", mesh="changing", per="run",
                          coordinates=(units="m", axes="two"))
            nothing
        catch x
            x
        end
        @test e isa GamutError && e.rule == "E24" && !isfile(p)
        @test_throws GamutError GamutFile.create(p; writer="t", parameters=Dict("x\0y" => "m"))
        GamutFile.create(p; writer="t", parameters=Dict("x" => "m")) do s
            e = try GamutFile.add_run!(s, Dict("y" => 1.0)); nothing catch x; x end
            @test e.rule == "E2"
            GamutFile.add_run!(s, Dict("x" => 1.0))
        end
        GamutFile.open(p) do f
            @test f.row_count == 1
            @test_throws GamutError GamutFile.get_parameter(f, "x"; rows=[1.5])
            @test_throws GamutError GamutFile.get_parameter(f, "x"; rows=true)
        end
    end

    @testset "copies between files" begin
        a, b, e, w = (joinpath(tmp, n) for n in ("ja.gamut", "jb.gamut", "je.gamut", "jw.gamut"))
        for (p, xs, cases) in ((a, [1.0, 2.0], ["p", "q"]), (b, [3.0, 4.0], ["r", "p"]))
            GamutFile.create(p; writer="t", parameters=Dict("x" => "m"),
                          labels=Dict("case" => "categorical")) do s
                GamutFile.add_runs!(s, Dict("x" => xs, "case" => cases))
            end
        end
        @test GamutFile.append!(a, b) == 2
        GamutFile.extract(a, e, [2, 4])
        GamutFile.open(e) do f
            @test GamutFile.get_row_ids(f) == [1, 3] && GamutFile.get_label(f, "case") == ["q", "p"]
        end
        GamutFile.write_copy(a, w)
        ida = GamutFile.open(f -> GamutFile.describe(f)["file_id"], a)
        idw = GamutFile.open(f -> GamutFile.describe(f)["file_id"], w)
        @test ida == idw
        # The portion marking (spec section 8) is kept by extract and write_copy.
        m, me, mw = (joinpath(tmp, n) for n in ("jm.gamut", "jme.gamut", "jmw.gamut"))
        GamutFile.create(m; writer="t", parameters=Dict("x" => "m"), portion_marking="Example marking") do s
            GamutFile.add_runs!(s, Dict("x" => [1.0, 2.0]))
        end
        GamutFile.extract(m, me, [2])
        GamutFile.write_copy(m, mw)
        for p in (m, me, mw)
            @test GamutFile.open(f -> GamutFile.describe(f)["portion_marking"], p) == "Example marking"
        end
        @test !haskey(GamutFile.open(GamutFile.describe, a), "portion_marking")
        @test_throws GamutError GamutFile.append!(a, a)
        @test isempty(GamutFile.validate(e)) && isempty(GamutFile.validate(w))
        # Several files at once: all of their rows, or none, and an error names its file.
        @test GamutFile.append!(e, [w, b]) == 6
        err = try GamutFile.append!(e, [b, b]); nothing catch x; x end
        @test err isa GamutError && occursin("source 2 of 2", sprint(showerror, err))
        @test GamutFile.open(f -> f.row_count, e) == 8
    end

    @testset "a marked append and the notice on opening" begin
        a, u = joinpath(tmp, "ma.gamut"), joinpath(tmp, "mu.gamut")
        for (p, m) in ((a, "PLACEHOLDER-A"), (u, nothing))
            GamutFile.create(p; writer="t", parameters=Dict("x" => "m"), portion_marking=m) do s
                GamutFile.add_run!(s, Dict("x" => 1.0))
            end
        end
        got = Tuple{String,String}[]
        GamutFile.set_marking_notice((path, text) -> push!(got, (path, text)))
        before = read(u)
        err = try GamutFile.append!(u, a); nothing catch e; e end
        @test err isa GamutError && err.rule == "E27" && read(u) == before
        @test length(got) == 1 && got[1][1] == a && occursin("\nPLACEHOLDER-A\n", got[1][2])
        @test GamutFile.append!(u, a; marking="PLACEHOLDER-B") == 1
        @test GamutFile.open(f -> GamutFile.describe(f)["portion_marking"], u) == "PLACEHOLDER-B"
        GamutFile.open(identity, a)
        @test length(got) == 2                     # u, now marked; a was shown
        GamutFile.set_marking_notice(true)
        @test_logs (:info, r"carries a portion marking") GamutFile.open(identity, a)
        @test_logs GamutFile.open(identity, a)         # once per file
        GamutFile.set_marking_notice((path, text) -> error("a broken sink"))
        @test_logs (:error, "the marking notice failed") GamutFile.open(identity, a)
        # A logger that throws: the notice and its report of the failure both
        # go through it, and nothing reaches the core or the open.
        GamutFile.set_marking_notice(true)
        @test Base.CoreLogging.with_logger(() -> GamutFile.open(f -> f.row_count, a), Throwing()) == 1
        GamutFile.set_marking_notice(false)
        @test_logs GamutFile.open(identity, a)
        @test_throws GamutError GamutFile.set_marking_notice("stderr")
        GamutFile.set_marking_notice(true)
    end

    @testset "how far each row lies outside its parameter's bounds" begin
        p = joinpath(tmp, "bounds.gamut")
        GamutFile.create(p; writer="tests",
                      parameters=Dict("x" => (units="m", lower=0.0, upper=1.0), "mach" => "1"),
                      scalars=Dict("cl" => "1")) do s
            GamutFile.add_runs!(s, Dict("x" => [-0.5, 0.0, 0.25, 1.0, 1.5], "mach" => fill(0.5, 5),
                                     "cl" => zeros(5)))
        end
        GamutFile.open(p) do f
            @test GamutFile.outside(f, "x") == [-0.5, 0.0, 0.0, 0.0, 0.5]
            @test GamutFile.outside(f, "x"; rows=[1, 5]) == [-0.5, 0.5]          # 1-based
            @test GamutFile.outside(f, "x"; rows=2:4) == [0.0, 0.0, 0.0]
            @test GamutFile.outside(f, "x"; rows=5) == 0.5
            e = try GamutFile.outside(f, "mach"); nothing catch x; x end
            @test e isa GamutError && occursin("mach declares no bounds", e.message)
            e = try GamutFile.outside(f, "cl"); nothing catch x; x end
            @test e isa GamutError && occursin("no parameter", e.message)
            e = try GamutFile.outside(f, "x"; rows=[6]); nothing catch x; x end
            @test e isa GamutError && occursin("outside the 5 positions", e.message)
            @test_throws GamutError GamutFile.outside(f, "x"; rows=[1.5])
        end
    end

    @testset "a model evaluates only with software the program registers" begin
        @test isempty(GamutFile.LOADERS)                 # no model type is built in
        mp = joinpath(tmp, "affine.gamut")
        GamutFile.create_model(mp; writer="tests", portion_marking="Example marking",
                            parameters=Dict("alpha" => (units="degree", lower=0.0, upper=10.0)),
                            scalars=Dict("cl" => (units="1", model="fit", output="cl"))) do s
            GamutFile.add_model!(s, "fit", Affine(["alpha"], [0.5], 1.0), ["alpha"])
        end
        @test isempty(GamutFile.validate(mp))
        # Unregistered, the file opens and is read; evaluating it is refused,
        # naming the type, and leaves no answer behind.
        GamutFile.open(mp) do f
            @test f.kind == "model"
            @test GamutFile.names(f, "models") == ["fit"]
            @test GamutFile.describe(f, "models/fit")["type"] == "test.affine"
            @test GamutFile.describe(f)["portion_marking"] == "Example marking"
            numbers = GamutFile.model_numbers(f, "fit")
            @test numbers["columns"] == ["alpha"] && numbers["weights"] == [0.5] && numbers["offset"] === 1.0
        end
        dst = joinpath(tmp, "unregistered_answer.gamut")
        e = try GamutFile.evaluate(mp, Dict("alpha" => [1.0]); path=dst); nothing catch x; x end
        @test e isa GamutError && occursin("\"test.affine\"", e.message) && occursin("not registered", e.message)
        @test !isfile(dst)
        @test_throws GamutError GamutFile.register_model_type("", load_affine)
        @test_throws GamutError GamutFile.register_model_type(:affine, load_affine)
        @test_throws GamutError GamutFile.register_model_type("test.affine", () -> nothing)
        @test_throws GamutError GamutFile.register_model_type("test\0affine", load_affine)
        @test isempty(GamutFile.LOADERS)
        registered("test.affine", load_affine) do
            e = try GamutFile.evaluate(mp, Dict("alpha" => [2^53 + 1])); nothing catch x; x end
            @test e isa GamutError && e.rule == "E4"       # Float64 would round it
            e = try GamutFile.evaluate(mp, Dict("alpha" => [1.0], "typo" => ["steel"])); nothing catch x; x end
            @test e isa GamutError && e.rule == "E2"       # the name is refused before its values
            out = GamutFile.evaluate(mp, Dict("alpha" => 4.0))       # a number alone is one row
            @test GamutFile.get_scalar(out, "cl") == [3.0]
            close(out)
            out = GamutFile.evaluate(mp, Dict("alpha" => [1.0, 4.0, 9.0]))
            @test GamutFile.get_scalar(out, "cl") == [1.5, 3.0, 5.5]
            @test GamutFile.get_parameter(out, "alpha") == [1.0, 4.0, 9.0]
            @test GamutFile.describe(out)["portion_marking"] == "Example marking"   # copied into the answer
            path = out.path
            close(out)
            @test !isfile(path)
            # The answer keeps the model's bounds and marks each row against them.
            out = @test_logs (:warn, r"W4") GamutFile.evaluate(mp, Dict("alpha" => [-2.0, 5.0, 12.0]))
            @test GamutFile.outside(out, "alpha") == [-2.0, 0.0, 2.0]
            close(out)
            # An answer never closed is removed when the GC finalizes it, as close removes it.
            left = (() -> GamutFile.evaluate(mp, Dict("alpha" => [1.0])).path)()
            GC.gc(); GC.gc()
            @test !isfile(left)
            # An answer given a path is kept, and is a valid data file.
            kept = joinpath(tmp, "affine_answer.gamut")
            close(GamutFile.evaluate(mp, Dict("alpha" => [2.0]); path=kept))
            @test isfile(kept) && isempty(GamutFile.validate(kept))
            @test GamutFile.open(f -> GamutFile.get_scalar(f, "cl"), kept) == [2.0]
        end
        @test isempty(GamutFile.LOADERS)
    end

    @testset "an int64 input reaches the model as given" begin
        mp = joinpath(tmp, "int64_model.gamut")
        GamutFile.create_model(mp; writer="tests",
                            parameters=Dict("n" => (units="1", dtype="int64", lower=0, upper=10)),
                            scalars=Dict("y" => (units="1", model="fit", output="y"))) do s
            GamutFile.add_model!(s, "fit", Affine(["n"], [1.0], 0.5), ["n"])
        end
        registered("test.affine", load_affine) do
            out = GamutFile.evaluate(mp, Dict("n" => [2, 8]))
            @test INPUT_TYPES["n"] == Vector{Int64}
            @test GamutFile.get_scalar(out, "y") == [2.5, 8.5]
            @test GamutFile.get_parameter(out, "n") == Int64[2, 8]
            close(out)
            for n in ([2.5, 8.0], ['2', '8'], [2.0^63, 1.0], [2, missing])     # never a code or a rounded value
                e = try GamutFile.evaluate(mp, Dict("n" => n)); nothing catch x; x end
                @test e isa GamutError && e.rule == "E4"
            end
        end
    end

    @testset "model data keeps its keys and its shape, or is refused" begin
        bad = joinpath(tmp, "keys.gamut")
        # A "/" would make a path of the key, and "dense" replace what it held.
        for (numbers, rule) in (Dict("dense/kernel" => [1.0]) => "E8",
                                Dict("a" => Dict{String,Any}("b/c" => 1.0)) => "E8",
                                Dict("names" => ["a" "b"; "c" "d"]) => "E18")
            e = try
                GamutFile.create_model(bad; writer="tests", parameters=Dict("x" => (units="1", lower=0.0, upper=1.0)),
                                    scalars=Dict("y" => (units="1", model="fit", output="y"))) do s
                    GamutFile.add_model!(s, "fit", Stored("test.stored", numbers), ["x"])
                end
                nothing
            catch x
                x
            end
            @test e isa GamutError && e.rule == rule && !isfile(bad)
        end
    end

    @testset "tasks that share a study take turns" begin
        p = joinpath(tmp, "tasks.gamut")
        names = ["a", "b", "c", "d"]
        GamutFile.create(p; writer="tests", parameters=Dict("a" => "1"),
                         scalars=Dict(x => "1" for x in names[2:end])) do s
            @sync for k in 0:7
                Threads.@spawn for i in k:8:399
                    GamutFile.add_run!(s, Dict(x => Float64(i) for x in names))
                end
            end
        end
        GamutFile.open(p) do f
            a = GamutFile.get_parameter(f, "a")
            @test sort(a) == 0.0:399.0
            @test all(GamutFile.get_scalar(f, x) == a for x in names[2:end])
            read = [Threads.@spawn(GamutFile.describe(f, names[1 + i % 4])["units"]) for i in 1:200]
            @test all(fetch(t) == "1" for t in read)
        end
    end

    @testset "closing waits for the runs other tasks add" begin
        for rep in 1:20
            p = joinpath(tmp, "closing$rep.gamut")
            s = GamutFile.create(p; writer="tests", parameters=Dict("a" => "1"), scalars=Dict("b" => "1"))
            done = Threads.Atomic{Int}(0)
            tasks = [Threads.@spawn(try
                for i in 1:100
                    GamutFile.add_run!(s, Dict("a" => Float64(i), "b" => Float64(i)))
                    Threads.atomic_add!(done, 1)
                end
            catch x
                x isa GamutError && occursin("closed", x.message) || rethrow()
            end) for _ in 1:4]
            close(s)
            foreach(wait, tasks)
            GamutFile.open(p) do f
                @test f.row_count == done[]
                @test GamutFile.get_parameter(f, "a") == GamutFile.get_scalar(f, "b")
            end
        end
    end

    @testset "closing waits for the reads other tasks are in" begin
        p = joinpath(tmp, "reading.gamut")
        GamutFile.create(p; writer="tests", parameters=Dict("a" => "1"), labels=Dict("l" => "group"),
                         scalars=Dict("y" => "1")) do s
            GamutFile.add_runs!(s, Dict("a" => 1.0:2000.0, "y" => 1.0:2000.0, "l" => ["g$(i % 5)" for i in 1:2000]))
        end
        # In a process of its own with several threads: without the wait it crashes.
        script = """
            using GamutFile
            const p = $(repr(p))
            const calls = [f -> GamutFile.get_scalar(f, "y")[2000] == 2000, f -> length(GamutFile.get_label(f, "l")) == 2000,
                           f -> GamutFile.select(f, "y > 1999") == [2000], f -> f.row_count == 2000 && "y" in GamutFile.names(f, "scalars")]
            function reads(f, call)
                try
                    while true
                        call(f) || error("read wrongly")
                    end
                catch e
                    e isa GamutError && e.message == "\$p is closed" || rethrow()
                end
            end
            for round in 1:150
                tasks = Task[]
                try
                    GamutFile.open(p) do f
                        append!(tasks, [Threads.@spawn(reads(f, c)) for c in calls])
                        sleep(0.002)
                        error("the block ends early")
                    end
                catch e
                    e isa ErrorException || rethrow()
                end
                foreach(wait, tasks)
            end
            """
        out = IOBuffer()
        command = `$(Base.julia_cmd()) --startup-file=no --threads=4 --project=$(Base.active_project()) -e $script`
        done = success(pipeline(ignorestatus(command); stdout=out, stderr=out))
        done || println(first(String(take!(out)), 3000))
        @test done
    end

    # In a process of its own, for an interrupt goes to the whole process.
    Sys.iswindows() || @testset "an interrupted read does not keep close waiting" begin
        p = joinpath(tmp, "interrupted.gamut")
        GamutFile.create(p; writer="tests", parameters=Dict("a" => "1"), scalars=Dict("y" => "1")) do s
            GamutFile.add_runs!(s, Dict("a" => 1.0:200000.0, "y" => 1.0:200000.0))
        end
        script = """
            using GamutFile
            Base.exit_on_sigint(false)
            const p = $(repr(p))
            for round in 1:10
                f = GamutFile.open(p)
                run(`bash -c "sleep 0.05; kill -INT \$(getpid())"`; wait=false)
                try
                    stop = time() + 0.5
                    while time() < stop
                        GamutFile.get_scalar(f, "y")
                    end
                catch e
                    e isa InterruptException || rethrow()
                end
                closing = Threads.@spawn close(f)
                timedwait(() -> istaskdone(closing), 10.0) === :ok || (println("close waits"); ccall(:_exit, Cvoid, (Cint,), 3))
                fetch(closing)
            end
            """
        out = IOBuffer()
        command = `$(Base.julia_cmd()) --startup-file=no --threads=2 --project=$(Base.active_project()) -e $script`
        done = success(pipeline(ignorestatus(command); stdout=out, stderr=out))
        done || println(first(String(take!(out)), 3000))
        @test done
    end

    @testset "an open study is not copied" begin
        p = joinpath(tmp, "copied.gamut")
        GamutFile.create(p; writer="tests", parameters=Dict("a" => "1")) do s
            GamutFile.add_run!(s, Dict("a" => 1.0))
        end
        f = GamutFile.open(p)
        for held in (f, Dict("case" => (1, f)))
            e = try deepcopy(held); nothing catch x; x end
            @test e isa GamutError && occursin("open study cannot be copied", e.message) && occursin(p, e.message)
        end
        @test_throws MethodError copy(f)
        @test GamutFile.get_parameter(f, "a") == [1.0]
        close(f)
        @test !isopen(deepcopy(Dict("case" => f))["case"])        # a closed one holds nothing to share
    end

    @testset "an append that cannot be finished is told, once" begin
        table(p, a) = GamutFile.create(p; writer="tests", parameters=Dict("a" => "1")) do s
            GamutFile.add_run!(s, Dict("a" => a))
        end
        # The file as another program replaced it during the append.
        function replaced(p)
            s = GamutFile.open(p; mode="a")
            GamutFile.add_run!(s, Dict("a" => 2.0))
            table(p * ".new", 3.0)
            mv(p * ".new", p; force=true)
            return s
        end
        said = joinpath(tmp, "said.txt")
        printed(f) = (Base.open(io -> redirect_stderr(f, io), said, "w"); Base.read(said, String))
        p = joinpath(tmp, "forgotten.gamut")
        table(p, 1.0)
        text = printed(() -> finalize(replaced(p)))
        copies = filter(n -> startswith(n, "forgotten.gamut.appended-"), readdir(tmp))
        @test length(copies) == 1 && startswith(text, "Warning: ") && occursin(copies[1], text)
        @test GamutFile.open(f -> GamutFile.get_parameter(f, "a"), p) == [3.0]

        p = joinpath(tmp, "told.gamut")
        table(p, 1.0)
        s = replaced(p)
        @test_throws GamutError close(s)
        @test printed(() -> finalize(s)) == ""

        p = joinpath(tmp, "block.gamut")
        table(p, 1.0)
        @test_logs (:warn, r"replaced or changed") @test_throws ErrorException GamutFile.with_study(replaced(p)) do _
            error("the block's own error")
        end
        # A file that can be finished says nothing.
        p = joinpath(tmp, "finished.gamut")
        table(p, 1.0)
        s = GamutFile.open(p; mode="a")
        GamutFile.add_run!(s, Dict("a" => 2.0))
        @test printed(() -> finalize(s)) == ""
        @test GamutFile.open(f -> GamutFile.get_parameter(f, "a"), p) == [1.0, 2.0]
    end

    @testset "each run's values are one row" begin
        refusal(f) = try f(); nothing catch x; x end
        p = joinpath(tmp, "grid_values.gamut")
        points = [k == 1 ? x : y for (x, y) in vec([(x, y) for x in 0.0:1.0, y in 0.0:2.0]), k in 1:2]
        grid_values = [100run + x + 10y for run in 1:2, x in 0:1, y in 0:2]     # runs × nx × ny
        GamutFile.create(p; writer="tests", mesh="shared", per="fixed", coordinates=(units="m", axes=2),
                         parameters=Dict("a" => "1"), arrays=Dict("w" => (units="1", length=6)),
                         fields=Dict("p" => "1")) do s
            GamutFile.set_mesh!(s; points, cells=([1], [0, 1], [0]))
            rows = reshape(grid_values, 2, :)
            for (w, f) in ((rows, grid_values), (grid_values, rows))
                e = refusal(() -> GamutFile.add_runs!(s, Dict("a" => [1.0, 2.0], "w" => w); fields=Dict("p" => f)))
                @test e isa GamutError && e.rule == "E5" && occursin("2 × 2 × 3", e.message) && occursin("reshape", e.message)
                # Its second way is for points of which the last axis varies fastest.
                @test occursin("reshape(permutedims(values, (1, 3, 2)), size(values, 1), :)", e.message)
                turned = [100run + x + 10y for run in 1:2 for x in 0:1 for y in 0:2]
                @test vec(permutedims(reshape(permutedims(grid_values, (1, 3, 2)), 2, :))) == turned
            end
            GamutFile.add_runs!(s, Dict("a" => [1.0, 2.0], "w" => rows); fields=Dict("p" => rows))
            # One run's grid keeps its order, and an axis of one changes none.
            GamutFile.add_run!(s, Dict("a" => 3.0, "w" => rows[1, :]); fields=Dict("p" => grid_values[1, :, :]))
            GamutFile.add_runs!(s, Dict("a" => [4.0, 5.0], "w" => reshape(rows, 2, 6, 1)); fields=Dict("p" => reshape(rows, 2, 1, 6)))
        end
        GamutFile.open(p) do f
            want = points[:, 1] .+ 10points[:, 2]
            @test GamutFile.get_field(f, "p") == [100r + v for r in (1, 2, 1, 1, 2), v in want]
            @test GamutFile.get_array(f, "w") == GamutFile.get_field(f, "p")
        end
        mp = joinpath(tmp, "grid_model.gamut")
        GamutFile.create_model(mp; writer="tests", arrays=Dict("w" => (units="1", length=6, lower=0.0, upper=900.0)),
                               scalars=Dict("y" => (units="1", model="fit", output="y"))) do s
            GamutFile.add_model!(s, "fit", Affine(["w"], zeros(6), 0.0), "w")       # one input, its name whole
        end
        registered("test.affine", load_affine) do
            e = refusal(() -> GamutFile.evaluate(mp, Dict("w" => grid_values)))
            @test e isa GamutError && e.rule == "E5" && occursin("reshape", e.message)
            out = GamutFile.evaluate(mp, Dict("w" => reshape(grid_values, 2, :)))
            @test GamutFile.get_array(out, "w") == reshape(grid_values, 2, :)
            close(out)
        end
    end

    @testset "text is what was given, and nothing is not given" begin
        refusal(f) = try f(); nothing catch x; x end
        n = 0
        # The study these declarations make, with one run, open to read.
        function made(f=identity; labels=nothing, kw...)
            p = joinpath(tmp, "text$(n += 1).gamut")
            GamutFile.create(p; merge((writer="tests", parameters=Dict("x" => "1"), scalars=Dict("y" => "1")), (; labels, kw...))...) do s
                f(s)
                GamutFile.add_run!(s, merge(Dict{String,Any}("x" => 1.0, "y" => 2.0), labels === nothing ? Dict() : Dict("l" => "open")))
            end
            return p
        end
        about(p, name) = GamutFile.open(f -> GamutFile.describe(f, name), p)
        p = made(; labels=Dict("l" => (role="status", categories="open")))
        @test GamutFile.open(f -> GamutFile.categories(f, "l"), p) == ["open"]
        p = made(; labels=Dict("l" => (role=nothing, categories=nothing)))
        @test about(p, "l")["role"] == "categorical"
        for bad in ((scalars=Dict("y" => (units=nothing,)),), (constants=Dict("c" => (1.0, nothing)),),
                    (mesh="shared", per="fixed", coordinates=(units=nothing,)))
            e = refusal(() -> made(; bad...))
            @test e isa GamutError && e.rule == "E7"
        end
        for bad in ((title=missing,), (scalars=Dict("y" => (units="1", method=missing)),),
                    (constants=Dict("c" => [1.0, 2.0]),), (references=["doi:1", missing],))
            @test refusal(() -> made(; bad...)) isa GamutError
        end
        p = made(; title=nothing, references=("doi:1", "doi:2"), source=2026,
                 parameters=Dict("x" => (units=1, lower=nothing, upper=nothing, role=nothing)),
                 scalars=Dict("y" => (units="1", of=nothing, method=nothing)))
        @test !haskey(about(p, nothing), "title")
        @test about(p, nothing)["references"] == "doi:1 doi:2" && about(p, nothing)["source"] == "2026"
        @test about(p, "x")["units"] == "1" && about(p, "x")["role"] == "design" && !haskey(about(p, "x"), "lower")
        @test !haskey(about(p, "y"), "method") && !haskey(about(p, "y"), "of")
        made() do s
            for bad in (nothing, missing)
                @test refusal(() -> GamutFile.set_note!(s, "a", bad)) isa GamutError
            end
            for value in (3, 2.5, 1 // 2, "text", [64, 64])
                @test (GamutFile.set_note!(s, "a", value); true)
            end
        end
        @test GamutFile.open(f -> GamutFile.table(f; names="y"), made()) == Dict("y" => [2.0])
    end

    @testset "columns and points of the wider array types" begin
        p = joinpath(tmp, "types.gamut")
        points = [2.0 0.0; 0.0 3.0]
        GamutFile.create(p; writer="tests", mesh="shared", per="run", coordinates=(units="m", axes=2),
                         parameters=Dict("a" => "1"), labels=Dict("ok" => Bool), fields=Dict("p" => "1")) do s
            GamutFile.set_mesh!(s; n_nodes=2, cells=([1], [0, 1], [0]))
            GamutFile.add_runs!(s, Dict("a" => Union{Int,Float64}[1, 2.5, 3], "ok" => Union{Missing,Bool}[true, false, true]);
                                fields=Dict("p" => ones(3, 2)), points=[Permuted(points), Float16.(points), big.(points)])
            e = try GamutFile.add_runs!(s, Dict("a" => [1.0, 2.0], "ok" => [true, missing]); fields=Dict("p" => ones(2, 2)),
                                        points=[points, points]); nothing catch x; x end
            @test e isa GamutError && e.rule == "E5"
        end
        GamutFile.open(p) do f
            @test GamutFile.get_parameter(f, "a") == [1.0, 2.5, 3.0]
            @test GamutFile.get_label(f, "ok") == ["true", "false", "true"]
            @test all(GamutFile.get_points(f; row=i) == points for i in 1:3)
        end
    end

    @testset "numbers keep their type in a column that admits missing" begin
        p = joinpath(tmp, "admits.gamut")
        GamutFile.create(p; writer="tests", parameters=Dict("a" => "1"), scalars=Dict("y" => "1")) do s
            GamutFile.add_runs!(s, Dict("a" => [1.0], "y" => Union{Missing,Float32}[0.1f0]))
            GamutFile.add_runs!(s, Dict("a" => [2.0], "y" => Float32[0.2f0]))
        end
        @test GamutFile.open(f -> GamutFile.describe(f, "y")["dtype"], p) == "float32"
    end

    @testset "what is given in another shape is refused by name" begin
        p = joinpath(tmp, "shapes.gamut")
        refusal(f) = try f(); nothing catch x; x end
        says(e, what) = e isa GamutError && occursin(what, e.message)
        GamutFile.create(p; writer="tests", parameters=Dict("a" => "1"), scalars=Dict("y" => "1"),
                         labels=Dict("g" => "categorical")) do s
            @test says(refusal(() -> GamutFile.add_runs!(s, [Dict("a" => 1.0), Dict("a" => 2.0)])), "one Dict of columns")
            e = refusal(() -> GamutFile.add_runs!(s, Dict("a" => [1.0, 2.0], "g" => ["u", "v"], "y" => [1, missing])))
            @test says(e, "y: a value is missing; give NaN") && e.rule == "E5"
            @test says(refusal(() -> GamutFile.add_runs!(s, Dict("a" => 1.0, "g" => "u", "y" => missing))),
                       "y: a value is missing; give NaN")
            @test says(refusal(() -> GamutFile.add_runs!(s, Dict("a" => [1.0], "g" => ["u"], "y" => ['c']))), "y: values are numbers")
            GamutFile.add_runs!(s, Dict("a" => 1.0, "g" => "steel", "y" => 2))      # one run, its name whole
        end
        GamutFile.open(p) do s
            @test GamutFile.get_label(s, "g") == ["steel"]
            @test says(refusal(() -> GamutFile.get_scalar(s, "y"; rows="a > 0")), "select(study, \"a > 0\")")
        end
        @test says(refusal(() -> GamutFile.extract(p, p * ".part", "a > 0")), "select(study, \"a > 0\")")
        @test says(refusal(() -> GamutFile.create(p * ".k"; writer="tests", constants=Dict("k" => 12.5))),
                   "k: a constant is its value and its units")
        GamutFile.create(joinpath(tmp, "one_cells.gamut"); writer="tests", mesh="shared", per="fixed",
                         coordinates=(units="m", axes=2)) do s
            points = [0.0 0.0; 1.0 0.0; 0.0 1.0]
            @test says(refusal(() -> GamutFile.set_mesh!(s; points, cells=[0 1 2])), "types, offsets, connectivity")
            GamutFile.set_mesh!(s; points, cells=([5], [0, 3], [0, 1, 2]))
        end
    end

    @testset "cells and mesh labels come with points" begin
        p = joinpath(tmp, "without_points.gamut")
        GamutFile.create(p; writer="tests", parameters=Dict("a" => "1"), mesh="shared", per="fixed",
                         coordinates=(units="m", axes=2), mesh_labels=Dict("z" => (at="node",))) do s
            GamutFile.set_mesh!(s; points=[0.0 0.0; 1.0 0.0; 0.0 1.0], cells=([5], [0, 3], [0, 1, 2]),
                                labels=Dict("z" => [0, 0, 1]))
            for extra in ((cells=([5], [0, 3], [0, 2, 1]),), (mesh_labels=Dict("z" => [1, 1, 1]),))
                e = try GamutFile.add_run!(s, Dict("a" => 1.0); extra...); nothing catch x; x end
                @test e isa GamutError && occursin("points", e.message)
            end
            GamutFile.add_run!(s, Dict("a" => 1.0))
        end
    end

    @testset "a label is a name, never missing" begin
        p = joinpath(tmp, "labels.gamut")
        GamutFile.create(p; writer="tests", parameters=Dict("x" => "1"), labels=Dict("g" => "categorical")) do s
            # As CSV and data frames give a column of text.
            GamutFile.add_runs!(s, Dict("x" => [1.0, 2.0], "g" => Union{Missing,String}["u", "v"]))
            for g in (["u", missing], Union{Missing,String}[missing, missing])
                e = try GamutFile.add_runs!(s, Dict("x" => [1.0, 2.0], "g" => g)); nothing catch x; x end
                @test e isa GamutError && e.rule == "E5"
            end
        end
        @test GamutFile.open(f -> GamutFile.get_label(f, "g"), p) == ["u", "v"]
        mp = joinpath(tmp, "label_model.gamut")
        GamutFile.create_model(mp; writer="tests", parameters=Dict("x" => (units="1", lower=0.0, upper=9.0)),
                            labels=Dict("g" => (role="categorical", categories=["u", "missing", "nothing"])),
                            scalars=Dict("y" => (units="1", model="fit", output="y"))) do s
            GamutFile.add_model!(s, "fit", Affine(["x"], [1.0], 0.5), ["x", "g"])
        end
        registered("test.affine", load_affine) do
            for g in (["u", missing], ["u", nothing])        # never the names "missing" and "nothing"
                e = try GamutFile.evaluate(mp, Dict("x" => [1.0, 2.0], "g" => g)); nothing catch x; x end
                @test e isa GamutError && e.rule == "E5" && occursin("never missing", e.message)
            end
            out = GamutFile.evaluate(mp, Dict("x" => 1.0, "g" => "missing"))
            @test GamutFile.get_label(out, "g") == ["missing"]
            close(out)
            out = GamutFile.evaluate(mp, Dict("x" => [1.0, 2.0], "g" => ["u", "missing"]))
            @test GamutFile.get_label(out, "g") == ["u", "missing"]
            close(out)
        end
    end

    @testset "a nearest table is stored and checked as data, never computed" begin
        mp = joinpath(tmp, "nearest.gamut")
        table = Dict{String,Any}("columns" => ["alpha"], "lower" => [0.0], "upper" => [10.0],
                                 "x" => [0.0; 5.0; 10.0;;], "outputs" => Dict{String,Any}("cl" => [0.1, 0.5, 1.0]))
        declarations = (parameters=Dict("alpha" => (units="degree", lower=0.0, upper=10.0)),
                        scalars=Dict("cl" => (units="1", model="fit", output="cl")))
        GamutFile.create_model(mp; writer="tests", declarations...) do s
            GamutFile.add_model!(s, "fit", Stored("nearest", table), ["alpha"])
        end
        @test isempty(GamutFile.validate(mp))
        numbers = GamutFile.open(f -> GamutFile.model_numbers(f, "fit"), mp)
        @test numbers["x"] == [0.0; 5.0; 10.0;;] && numbers["lower"] == [0.0] && numbers["columns"] == ["alpha"]
        # Its layout is the format's to check: x given columns × points is refused.
        bad = joinpath(tmp, "nearest_bad.gamut")
        e = try
            GamutFile.create_model(bad; writer="tests", declarations...) do s
                GamutFile.add_model!(s, "fit", Stored("nearest", merge(table, Dict{String,Any}("x" => [0.0 5.0 10.0]))),
                                     ["alpha"])
            end
            nothing
        catch x
            x
        end
        @test e isa GamutError && e.rule == "E17" && occursin("x is points x columns", e.message)
        @test !isfile(bad)
        dst = joinpath(tmp, "nearest_answer.gamut")
        e = try GamutFile.evaluate(mp, Dict("alpha" => [1.0]); path=dst); nothing catch x; x end
        @test e isa GamutError && occursin("\"nearest\"", e.message) && occursin("not registered", e.message)
        @test !isfile(dst)
    end
    @testset "arrays: a fixed number of values per run" begin
        p = joinpath(tmp, "arrays.gamut")
        GamutFile.create(p; writer="tests", parameters=Dict("mach" => "1"),
                         arrays=Dict("wall" => (units="K", length=3, role="condition", lower=200.0, upper=400.0),
                                     "plies" => (units="1", length=2, dtype="int64")),
                         scalars=Dict("q" => "W m-2")) do s
            @test GamutFile.add_run!(s, Dict("mach" => 0.5, "wall" => [300.0, 310.0, 320.0], "plies" => [4, 5],
                                             "q" => 1.0)) == 0
            # Runs × length as a Julia matrix: rows are runs, whatever the memory order.
            @test GamutFile.add_runs!(s, Dict("mach" => [0.6, 0.7], "wall" => [330.0 340.0 350.0; 150.0 300.0 450.0],
                                              "plies" => [6 7; 8 9], "q" => [2.0, 3.0])) == [1, 2]
            e = try GamutFile.add_runs!(s, Dict("mach" => [0.6, 0.7], "wall" => [1.0 2.0; 3.0 4.0; 5.0 6.0],
                                                "plies" => [6 7; 8 9], "q" => [2.0, 3.0])); nothing catch x; x end
            @test e isa GamutError && e.rule == "E5"
        end
        f = GamutFile.open(p)
        @test GamutFile.names(f, "arrays") == ["plies", "wall"]
        @test GamutFile.describe(f, "wall")["length"] == "3"
        @test GamutFile.get_array(f, "wall") == [300.0 310.0 320.0; 330.0 340.0 350.0; 150.0 300.0 450.0]
        @test GamutFile.get_array(f, "wall"; rows=3) == [150.0, 300.0, 450.0]
        @test GamutFile.get_array(f, "wall"; values=[1, 3]) == [300.0 320.0; 330.0 350.0; 150.0 450.0]
        @test GamutFile.get_array(f, "plies") == Int64[4 5; 6 7; 8 9]
        @test GamutFile.outside(f, "wall") == [0.0 0.0 0.0; 0.0 0.0 0.0; -50.0 0.0 50.0]
        @test GamutFile.outside(f, "wall"; rows=3) == [-50.0, 0.0, 50.0]
        close(f)
        @test [x.rule for x in GamutFile.validate(p)] == ["W4"]

        mp = joinpath(tmp, "array_model.gamut")
        GamutFile.create_model(mp; writer="tests",
                               parameters=Dict("mach" => (units="1", lower=0.0, upper=1.0)),
                               arrays=Dict("wall" => (units="K", length=3, lower=200.0, upper=400.0)),
                               scalars=Dict("q" => (units="1", model="fit", output="q"))) do s
            GamutFile.add_model!(s, "fit", Affine(["mach", "wall"], [10.0, 1.0, 0.0, -1.0], 0.0), ["mach", "wall"])
        end
        @test isempty(GamutFile.validate(mp))
        wall = [310.0 310.0 310.0; 390.0 390.0 500.0; 350.0 360.0 370.0]
        registered("test.affine", load_affine) do
            out = @test_logs (:warn, r"W4: wall") GamutFile.evaluate(mp, Dict("mach" => [0.5, 0.5, 0.5], "wall" => wall))
            @test INPUT_TYPES["wall"] == Matrix{Float64}         # rows × length, as given
            @test GamutFile.get_scalar(out, "q") == [5.0, -105.0, -15.0]   # 10 mach + first - last, per row
            @test GamutFile.get_array(out, "wall") == wall
            close(out)
            e = try GamutFile.evaluate(mp, Dict("mach" => [0.5, 0.5], "wall" => fill(300.0, 3, 2))); nothing catch x; x end
            @test e isa GamutError && e.rule == "E5"      # rows × length, never length × rows
            # One row: still one row of three values.
            for name in ("wall", "wall_t", "profile", "a", "z")    # whatever order a Dict keeps them in
                one = joinpath(tmp, "one_row_$name.gamut")
                GamutFile.create_model(one; writer="tests",
                                    parameters=Dict("mach" => (units="1", lower=0.0, upper=1.0)),
                                    arrays=Dict(name => (units="K", length=3, lower=200.0, upper=400.0)),
                                    scalars=Dict("y" => (units="1", model="fit", output="y"))) do s
                    GamutFile.add_model!(s, "fit", Affine(["mach", name], [0.0, 1.0, 0.0, 0.0], 0.0), ["mach", name])
                end
                for given in (Dict("mach" => 0.5, name => [300.0, 320.0, 330.0]),
                              Dict("mach" => [0.5], name => [300.0 320.0 330.0]))
                    out = GamutFile.evaluate(one, given)
                    @test GamutFile.get_scalar(out, "y") == [300.0]
                    close(out)
                end
            end
            out = GamutFile.evaluate(mp, Dict("mach" => [0.5], "wall" => [300.0 320.0 330.0]))
            @test GamutFile.get_scalar(out, "q") == [-25.0]
            close(out)
        end
    end

    @testset "a field answer is rows × sites" begin
        pts, cells = grid(4, 2)                              # three cells
        wall = [310.0 320.0 330.0; 340.0 350.0 360.0]        # two rows × three sites
        model(path, layout) = GamutFile.create_model(path; writer="tests", mesh="shared", per="fixed",
                                   coordinates=(units="m", axes=2),
                                   arrays=Dict("wall" => (units="K", length=3, lower=200.0, upper=400.0)),
                                   fields=Dict("t" => (units="K", at="cell", model="fit", output="t"))) do s
            GamutFile.set_mesh!(s; points=pts, cells=cells)
            GamutFile.add_model!(s, "fit", Passthrough("wall", layout), ["wall"])
        end
        rows_first, sites_first = joinpath(tmp, "rows_first.gamut"), joinpath(tmp, "sites_first.gamut")
        model(rows_first, "rows first")
        model(sites_first, "sites first")
        @test isempty(GamutFile.validate(rows_first))
        registered("test.passthrough", load_passthrough) do
            out = GamutFile.evaluate(rows_first, Dict("wall" => wall))
            @test GamutFile.get_field(out, "t") == wall      # given 2 × 3 × 1
            close(out)
            dst = joinpath(tmp, "sites_first_answer.gamut")
            e = try GamutFile.evaluate(sites_first, Dict("wall" => wall); path=dst); nothing catch x; x end
            @test e isa GamutError && e.rule == "E5"
            @test !isfile(dst)
        end
    end

    @testset "given coordinates are rows × nodes × axes" begin
        mp = joinpath(tmp, "coordinates_model.gamut")
        GamutFile.create_model(mp; writer="tests", mesh="shared", per="fixed", coordinates=(units="m", axes=2),
                               parameters=Dict("alpha" => (units="degree", lower=0.0, upper=10.0)),
                               scalars=Dict("cl" => (units="1", model="fit", output="cl"))) do s
            GamutFile.set_mesh!(s; points=[1.0 0.0; 0.0 1.0], cells=(UInt8[3], Int64[0, 2], Int64[0, 1]))
            GamutFile.add_model!(s, "fit", Affine(["alpha"], [0.5], 1.0), ["alpha"])
        end
        given = permutedims(reshape(collect(0.0:11.0), 2, 2, 3), (3, 2, 1))   # 3 × 2 × 2, every value differs
        registered("test.affine", load_affine) do
            out = GamutFile.evaluate(mp, Dict("alpha" => [1.0, 2.0, 3.0]); coordinates=given)
            @test GamutFile.get_points(out; row=2) == given[2, :, :]
            close(out)
            # The same values nodes × rows × axes are refused, not read rows first.
            dst = joinpath(tmp, "coordinates_answer.gamut")
            e = try
                GamutFile.evaluate(mp, Dict("alpha" => [1.0, 2.0, 3.0]); path=dst,
                                   coordinates=permutedims(given, (2, 1, 3)))
                nothing
            catch x
                x
            end
            @test e isa GamutError && e.rule == "E5" && occursin("given as 2 x 3 x 2", e.message)
            @test !isfile(dst)
        end
    end

    @testset "no test type is left registered" begin
        @test isempty(GamutFile.LOADERS)
    end
end

include("exchange.jl")
include("shared.jl")
include("frames.jl")
