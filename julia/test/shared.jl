# The calls that studies of both formats share: GamutFile.open, create, Mesh and what
# reads and writes with them. What is written is read back as given, and what cannot
# be stored or answered is refused. runtests.jl includes it.
using Base64
using Test
using GamutFile
using GamutFile: GamutError

const G = GamutFile

# Whether a call is refused with a message that has these words.
function refused(f, words)
    e = try
        f()
        nothing
    catch e
        e
    end
    e isa GamutError && occursin(words, e.message) && return true
    println(stderr, "expected: ", words, "; got: ", e)
    return false
end

# Two triangles, their third coordinate moved.
wing(moved=0.0, pressure=0.0) = G.Mesh([0.0 0 moved; 1 0 moved; 0 1 moved; 1 1 moved], ([5, 5], [1, 4, 7], [1, 2, 3, 2, 4, 3]);
                                       cell_data=Dict("pressure" => [pressure, pressure + 1]),
                                       point_data=(velocity=[1.0 2; 3 4; 5 6; 7 8],))
bare(moved=0.0) = G.Mesh(wing(moved).points, ([5, 5], [1, 4, 7], [1, 2, 3, 2, 4, 3]))

# An array that counts from another number than 1.
struct Moved{T,N} <: AbstractArray{T,N}
    values::Array{T,N}
end
Base.size(a::Moved) = size(a.values)
Base.axes(a::Moved) = map(n -> Base.IdentityUnitRange(5:n+4), size(a))
Base.getindex(a::Moved{T,N}, i::Vararg{Int,N}) where {T,N} = a.values[(i .- 4)...]

mktempdir() do folder
    @testset "take the source marking" begin
        dst, src = joinpath(folder, "first.nc"), joinpath(folder, "second.nc")
        for (k, path, mark, name) in ((1, dst, "First", "lift"), (2, src, "Second", "drag"))
            G.create(path; results=Dict(name => "N"), portion_marking=mark) do s
                G.add_run!(s, Dict(name => Float64(k)); row_id=k)
            end
        end
        @test refused(() -> G.append!(dst, src; marking=""), "nonblank")
        @test refused(() -> G.append!(dst, src; marking_from=false), "text")
        lines = ["stale"]
        @test refused(() -> G.append!(dst, [src]; remarks=Any[]), "Vector{String}")
        @test_throws G.GamutError G.append!(dst, [src]; remarks=lines)
        @test isempty(lines)
        @test G.append!(dst, [src]; marking_from="source", fill_missing_results=true, strict=true, remarks=lines) == 1
        @test length(lines) == 2
        @test occursin("drag", lines[1]) && occursin("lift", lines[2])
        G.open(dst) do s
            @test G.describe(s)["portion_marking"] == "Second"
            @test isequal(values(s, "lift"), [1., NaN]) && isequal(values(s, "drag"), [NaN, 2.])
        end
    end
    for format in ("gamut/1", "gamut/2")
        one = format == "gamut/1"
        name, path = one ? "mesh" : "wing", joinpath(folder, one ? "1.gamut" : "2.gamut")
        own = one ? (; writer="tests") : (;)
        @testset "runs in $format" begin
            study = G.create(path; format, title="Wing", own...,
                             inputs=Dict("angle" => (units="degree", role="condition", lower=0, upper=9), "count" => (units="1", role="design", dtype=Int64)),
                             results=(cl="1", cl_std=(units="1", of="cl", statistic="std"), pressure=(units="Pa", at="cell"),
                                      velocity=(units="m s-1", at="node", vector=("x", "y"))),
                             labels=(ok=Bool, status=(role="status", categories=["converged"])), constants=(area=(2.5, "m2"), blades=(3, 1)),
                             meshes=Dict(name => (units="m", varies="points")), notes=Dict("solver" => "a", "n" => 3))
            run(k; more...) = (; angle=float(k), count=2^53 + k, cl=k == 2 ? (one ? NaN : "failed") : 0.5, cl_std=0.1, ok=k == 1, status="converged", more...)
            @test [G.add_run!(study, run(k); mesh=wing(0.5k, 10.0k)) for k in 1:3] == [0, 1, 2]
            @test refused(() -> G.add_run!(study, run(4)), "run 4: ")
            @test refused(() -> G.add_run!(study, run(4; mach=0.3); mesh=wing()), "mach")
            @test refused(() -> G.add_run!(study, run(4; pressure=[1.0, 2.0]); mesh=wing()), "given twice")
            @test refused(() -> G.add_run!(study, run(4; angle=NaN); mesh=wing()), "angle")
            @test refused(() -> G.add_run!(study, run(4; cl="broken"); mesh=wing()), "broken")
            @test refused(() -> G.add_run!(study, run(4; cl_std=-0.1); mesh=wing()), "negative")
            @test refused(() -> G.add_run!(study, run(4); mesh=G.Mesh(zeros(4, 3), ([5], [1, 4], [1, 2, 5]))), "point 5")
            extra = wing()
            extra.cell_data["Normals"] = zeros(2, 3)
            @test_logs (:warn, r"not declared, so not stored: Normals") G.add_run!(study, run(4); mesh=extra)
            @test_logs G.add_run!(study, run(5); mesh=extra)
            close(study)
            close(study)
            @test refused(() -> G.add_run!(study, run(6)), "closed")
            @test all(f -> f.severity == "warning", G.validate(path))

            study = G.open(path)
            @test (study.format, study.n_rows, study.row_ids) == (format, 5, 0:4)
            @test sort(G.names(study, "inputs")) == ["angle", "count"] && G.names(study, "meshes") == [name]
            @test values(study, "angle") == 1:5 && values(study, "angle"; rows=2) === 2.0
            @test values(study, "count"; rows=[3, 1]) == [2^53 + 3, 2^53 + 1] && values(study, "area") === 2.5 && values(study, "blades") === 3.0
            @test values(study, "ok") == ["true", "false", "false", "false", "false"] && values(study, "status"; rows=1) == "converged"
            @test isnan(values(study, "cl")[2]) && G.reasons(study, "cl"; rows=1:2) == ["", one ? "unspecified" : "failed"]
            @test values(study, "pressure") == [10 11; 20 21; 30 31; 0 1; 0 1]
            @test values(study, "pressure"; rows=[3, 2], cells=[2, 1]) == [31 30; 21 20] && values(study, "pressure"; rows=3, cells=2) === 31.0
            @test values(study, "pressure"; rows=[false, true, true, false, false], cells=2) == [21, 31]
            @test values(study, "velocity"; rows=1) == [1 2; 3 4; 5 6; 7 8] && size(values(study, "velocity")) == (5, 4, 2)
            @test values(study, "velocity"; rows=2:3, nodes=4) == [7 8; 7 8] && size(values(study, "pressure"; rows=Int[])) == (0, 2)
            m, want = G.mesh(study; row=2), wing(1.0, 20.0)
            @test m.points == want.points && m.celltypes == want.celltypes && m.cell_offsets == want.cell_offsets
            @test m.cell_connectivity == want.cell_connectivity && m.cell_data == want.cell_data && m.point_data == want.point_data
            @test (m.name, m.units, m.n_points, m.n_cells, m.shape_id) == (name, "m", 4, 2, one ? nothing : 1)
            @test isempty(G.mesh(study, name; row=2, data=false).cell_data)
            angle, spread, held = G.describe(study, "angle"), G.describe(study, "cl_std"), G.describe(study, name)
            @test angle.role == "condition" && angle.bounds == (0.0, 9.0) && angle["units"] == angle.units == "degree" && angle.mesh === nothing
            @test spread.relation.of == "cl" && spread.relation.statistic == "std" && spread.relation.q === nothing && spread.role == "result"
            @test (held.varies, held.n_points, held.n_cells, held.dimensions) == ("points", 4, 2, 3)
            @test G.describe(study, "velocity").components == ["velocity_x", "velocity_y"] && G.describe(study, "velocity_x").component == "x"
            @test G.describe(study)["title"] == "Wing" && study.notes == Dict("solver" => "a", "n" => 3)
            text = sprint(print, study)
            @test startswith(text, "Study '$path' ($format)\n  rows ") && occursin("4 points, 2 cells", text)
            for (what, call) in (("nope", () -> values(study, "nope")), ("6", () -> values(study, "cl"; rows=6)), ("0", () -> values(study, "cl"; rows=0)),
                                 ("cell", () -> values(study, "pressure"; nodes=1)), ("not both", () -> values(study, "cl"; rows=1, row_ids=0)),
                                 ("5", () -> values(study, "cl"; rows=[true])), ("row", () -> G.mesh(study)), ("one row", () -> G.mesh(study; row=1:2)),
                                 ("has no foo", () -> G.describe(study, "cl").foo), ("inputs", () -> G.names(study, one ? "input" : "input")))
                @test refused(call, what)
            end
            tasks = [Threads.@spawn(sum(sum(values(study, "pressure")) for _ in 1:20)) for _ in 1:4]
            @test allequal(fetch.(tasks))
            close(study)
            @test refused(() -> values(study, "cl"), "closed")
            @test G.open(s -> values(s, "cl"; rows=1), path) == 0.5
        end
        @testset "declarations and errors in $format" begin
            p = joinpath(folder, "x.gamut")
            for (words, given) in (("\"unit\" is none of", (results=(cl=(units="1", unit="1"),),)), ("units is missing", (results=(cl=(at="node",),),)),
                                   ("varies", (results=(cl="1",), meshes=Dict(name => (units="m", varies="point")))), ("grup", (labels=(case="grup",),)),
                                   ("its value and its units", (constants=(k=3.0,),)), ("belongs to the earlier form", (results=(cl="1",), scalars=(cl="1",))),
                                   ("unknown keyword sizes", (results=(cl="1",), sizes=3)), ("cd", (results=(cl_std=(units="1", of="cd", statistic="std"),),)),
                                   ("0 to 9", (results=(cl="1",), compression=12)))
                @test refused(() -> G.create(p; format, own..., given...), words) && !isfile(p)
            end
            @test_throws ErrorException G.create(p; format, own..., inputs=(a=(units="1", role="design"),)) do study
                G.add_run!(study, (a=1.0,))
                error("stop")
            end
            @test G.open(s -> values(s, "a"), p) == [1.0]
            rm(p; force=true)
        end
    end

    @testset "the default for a new declaration" begin
        path = joinpath(folder, "default.gamut")
        G.create(path; results=(cl="1",)) do study
            G.add_run!(study, (cl=0.25,))
        end
        G.open(path) do study
            @test study.format == "gamut/2"
            @test G.values(study, "cl") == [0.25]
        end
    end

    @testset "what a format has no place for" begin
        p = joinpath(folder, "x.gamut")
        @test refused(() -> G.create(p; format="gamut/1", writer="t", results=(y="1",), meshes=(wing="m",)), "wing")
        @test refused(() -> G.create(p; format="gamut/2", writer="t", results=(y="1",)), "source") && refused(() -> G.create(p; scalars=(y="1",)), "writer")
        @test refused(() -> G.create(p; format="gamut/3", results=(y="1",)), "gamut/3")
        @test refused(() -> G.create(p; format="gamut/1", writer="t", n_rows=3), "gamut/2")
        # In the older form an unknown word goes on having no effect, and that is said.
        for (words, given) in ((r"a scalar has no \"unit\", so it has no effect; it has units", (scalars=(y=(units="1", unit="1"),),)),
                               (r"\"dtype\", so it has no effect; its type is its \"precision\"", (scalars=(y=(units="1", dtype="float32"),),)),
                               (r"\"category\"", (labels=(s=(role="group", category=["a"]),),)), (r"\"len\"", (arrays=(w=(units="1", length=2, len=2),),)),
                               (r"precision names \"z\", which is not declared", (precision=(z="float32",),)))
            @test_logs (:warn, words) close(G.create(p; writer="t", parameters=(a="1",), given...))
            rm(p)
        end
    end

    @testset "row IDs, shapes and several meshes" begin
        path = joinpath(folder, "ids.gamut")
        G.create(path; format="gamut/2", results=(q=(units="Pa", at="cell", mesh="wing"), p=(units="Pa", mesh="duct")),
                 meshes=(wing=(units="m", varies="points"), duct=(units="mm", varies="mesh", long_name="Duct")),
                 mesh_labels=(zone=(mesh="duct", at="node", categories=["in", "out"]),)) do study
            for (k, moved, shape) in ((1, 0.0, 7), (2, 1.0, 9), (3, 0.0, 7))
                w = bare(moved)
                w.cell_data["q"] = [k, k + 0.5]
                duct = G.Mesh(rand(k + 1, 2); point_data=(p=float.(1:k+1), zone=[fill("in", k); "out"]))
                @test G.add_run!(study, nothing; meshes=(wing=w, duct=duct), row_id=30 - k, shape_id=(wing=shape, duct=k)) == 30 - k
            end
            @test refused(() -> G.add_run!(study; meshes=(wing=bare(5.0), duct=G.Mesh(rand(1, 2); point_data=(zone=["in"],))), row_id=1, shape_id=(wing=7, duct=9)), "differs from the shape 7")
            @test refused(() -> G.add_run!(study; meshes=(wing=bare(),), shape_id=(tail=7,)), "tail")
        end
        G.open(path) do study
            @test study.row_ids == [29, 28, 27] && values(study, "q"; row_ids=27) == [3, 3.5] && values(study, "q"; row_ids=[27, 29], cells=1) == [3, 1]
            @test G.describe(study, "wing").n_shapes == 2 && G.mesh(study, "wing"; row_id=28).shape_id == 9
            @test G.mesh(study, "wing"; shape_id=9).points[1, 3] == 1 && G.describe(study, "duct").long_name == "Duct"
            @test values(study, "p"; rows=2) == 1:3 && G.mesh(study, "duct"; row=3).point_data["zone"] == ["in", "in", "in", "out"]
            @test values(study, "zone"; rows=1, nodes=2) == "out" && G.describe(study, "duct").n_points === nothing
            @test refused(() -> values(study, "p"), "one row at a time") && refused(() -> G.mesh(study; row=1), "wing and duct")
        end
    end

    @testset "columns" begin
        path = joinpath(folder, "columns.gamut")
        spectrum = reshape(collect(1.0:12.0), 3, 2, 2)
        position = cat((bare(k).points for k in 1.0:3.0)...; dims=3)
        position = permutedims(position, (3, 1, 2))
        G.create(path; format="gamut/2", row_ids=[7, 3, 5], labels=(case="group",),
                 axes=(frequency=([10, 20], "Hz"), part=["re", "im"], mode=2), constants=(area=(1.5f0, "m2"),)) do study
            G.add_mesh!(study, "wing", bare(); units="m")
            G.add_quantity!(study, "angle", "degree", [1, 2.0, 3]; role="condition", lower=0, upper=5)
            G.add_quantity!(study, "p", "Pa", (Float32[k, 0.5] for k in 1:3); mesh="wing", at="cell", role="result")
            G.add_quantity!(study, "spectrum", "Pa", spectrum; axes=("frequency", "part"), role="result")
            G.add_quantity!(study, "cl", "1", [1, NaN, 3]; role="result", reasons=["", "failed", ""])
            G.add_quantity!(study, "cl_std", "1", [0.1, 0.2, 0.3]; of="cl", statistic="std", role="result")
            G.add_mesh!(study, "jet", [bare(), bare(1.0)]; units="m", varies="mesh", shape_ids=[40, 30], shape_of_row=[2, 1, 2])
            G.add_mesh!(study, "late", bare(); units="m", positions="at")
            G.add_quantity!(study, "at", "m", position; mesh="late", vector=("x", "y", "z"), role="result")
            G.add_label!(study, "case", ["a", "a", "b"])
            G.add_label!(study, "patch", [4, 5]; mesh="wing", at="cell")
            for (words, call) in (("infinity in row 2", () -> G.add_quantity!(study, "x", "1", [1, Inf, 3])), ("rows", () -> G.add_quantity!(study, "x", "1", [1.0, 2])),
                                  ("the reason \"lost\"", () -> G.add_quantity!(study, "x", "1", [1.0, NaN, 3]; reasons=["", "lost", ""])),
                                  ("add it first", () -> G.add_quantity!(study, "x", "1", [1.0, 2, 3]; of="cd", statistic="std")),
                                  ("2 shapes for 3 rows", () -> G.add_mesh!(study, "x", [bare(), bare(1.0)]; units="m", varies="points", shape_ids=[1, 2])),
                                  ("add_quantity!", () -> G.add_run!(study, nothing)))
                @test refused(call, words)
            end
            G.add_quantity!(study, "x", "1", [1.0, 2, 3])
        end
        G.open(path) do study
            @test values(study, "angle"; row_ids=3) == 2 && values(study, "p") == Float32[1 0.5; 2 0.5; 3 0.5] && eltype(values(study, "p")) == Float32
            @test values(study, "spectrum") == spectrum && values(study, "spectrum"; rows=2) == spectrum[2, :, :]
            @test G.reasons(study, "cl") == ["", "failed", ""] && values(study, "area") === 1.5f0 && values(study, "part") == ["re", "im"]
            @test G.mesh(study, "jet"; row=1).shape_id == 30 && G.mesh(study, "jet"; row=2).points == bare().points
            @test G.mesh(study, "late"; row=3).points == bare(3.0).points && G.mesh(study, "late"; reference=true).points == bare().points
            @test values(study, "patch") == [4, 5] && values(study, "case") == ["a", "a", "b"] && G.names(study, "other") == ["x"]
        end
        @test refused(() -> G.create(joinpath(folder, "y.gamut"); format="gamut/2", results=(y="1",)) do s; G.add_quantity!(s, "a", "1", [1.0]); end, "n_rows")
    end

    @testset "a mesh that is not one" begin
        for (words, given) in (("points", (zeros(3),)), ("points", (zeros(3, 4),)), ("cells are", (zeros(3, 2), ([5], [1, 4]))),
                               ("cell type", (zeros(3, 2), ([300], [1, 4], [1, 2, 3]))), ("whole numbers", (zeros(3, 2), ([5], [1, 4], [1.5, 2, 3]))))
            @test refused(() -> G.Mesh(given...), words)
        end
        @test refused(() -> G.Mesh(zeros(3, 2); point_ids=[1]), "point_ids")
        @test sprint(print, wing()) == "Mesh\n  points      4, 3 coordinates each\n  cells       2\n  point data  velocity\n  cell data   pressure"
    end

    # --- a refused call leaves the study as it was, and what is accepted can be saved ---

    quad(shift=0.0; more...) = G.Mesh([0.0 0; 1 0; 0 1; 1 1] .+ [shift 0], ([5, 5], [1, 4, 7], [1, 2, 3, 2, 4, 3]); more...)

    @testset "a refused run leaves nothing, in $format where $varies varies" for format in ("gamut/1", "gamut/2"), varies in (nothing, "points", "mesh")
        path = joinpath(folder, "refused.gamut")
        own(k) = quad(varies === nothing ? 0.0 : k; point_data=(p=k * ones(4),), cell_data=(z=["wall", "inlet"],))
        bad = [((cl=1.0, s="a", q=2.0), own(7.0)), ((s="a",), own(7.0)), ((cl=[1.0, 2], s="a"), own(7.0)), ((cl="good", s="a"), own(7.0)),
               ((cl=Ref(1), s="a"), own(7.0)), ((cl=missing, s="a"), own(7.0)), ((cl=big"0.1", s="a"), own(7.0)), ((cl=1.0, s=nothing), own(7.0)),
               ((cl=1.0, s="a", z=["wall"]), own(7.0)), ((cl=1.0, s="a", p=ones(4)), own(7.0)), ((cl=1.0, s="a"), "a mesh"),
               ((cl=1.0, s="a"), quad(; point_data=(p=ones(4),), cell_data=(z=["wall", "sky"],))),
               ((cl=1.0, s="a"), quad(; point_data=(p=[1, missing, 1, 1],), cell_data=(z=["wall", "inlet"],))),
               ((cl=1.0, s="a"), quad(; cell_data=(p=ones(2), z=["wall", "wall"]))), (Dict(:cl => 1.0, "cl" => 2.0, "s" => "a"), own(7.0))]
        G.create(path; format, results=(cl="1", p=(units="Pa", at="node")), labels=(s="status",), meshes=(mesh=(units="m", varies=varies),),
                 mesh_labels=(z=(at="cell", categories=["wall", "inlet"]),)) do study
            for k in 0:2
                for (values, mesh) in bad
                    @test_throws GamutError G.add_run!(study, values; mesh)
                end
                @test G.add_run!(study, (cl=k, s=k == 1 ? "b" : "a"); mesh=own(k)) == k
            end
        end
        G.open(path) do study
            @test values(study, "cl") == 0:2 && values(study, "s") == ["a", "b", "a"] && G.describe(study, "s").categories == ["a", "b"]
            for k in 0:2
                m = G.mesh(study; row=k + 1)
                @test m.points[1, 1] == (varies === nothing ? 0 : k) && all(==(k), m.point_data["p"]) && m.cell_data["z"] == ["wall", "inlet"]
            end
        end
        rm(path)
    end

    @testset "a refused column leaves nothing" begin
        path = joinpath(folder, "refused.gamut")
        gap = [1.0 1 1; 1 NaN 1]
        line = G.Mesh([0.0; 1; 2;;])
        G.create(path; format="gamut/2", n_rows=2, axes=(f=2,)) do study
            G.add_mesh!(study, "wing", line; units="m")
            G.add_quantity!(study, "p", "Pa", ones(2, 3); mesh="wing", role="result")
            G.add_label!(study, "run", ["a", "b"]; role="group")
            stops = Channel{Matrix{Float64}}(c -> (put!(c, ones(1, 3)); error("the solver stopped")))
            for (name, values, words) in (("p", ones(2, 3), (mesh="wing",)), ("t", ones(2), (role="time", run_group="p")),
                                          ("p_std", -ones(2, 3), (mesh="wing", of="p", statistic="std")), ("u", ones(2, 3, 2), (mesh="wing", vector=("x", "y"))),
                                          ("v", gap, (mesh="wing", role="design")), ("w", ones(2, 3), (mesh="wing", long_name="a\nb")), ("x", (ones(1, 3), ones(2, 3)), (mesh="wing",)),
                                          ("y", (ones(1, 3), ["a"]), (mesh="wing",)), ("z", [1//3, 1], (;)), ("z", [true, false], (;)), ("z", ones(2), (reasons=["", nothing],)))
                @test_throws GamutError G.add_quantity!(study, name, "Pa", values; words...)
            end
            @test_throws Exception G.add_quantity!(study, "p_std", "Pa", stops; mesh="wing", of="p", statistic="std")
            @test_throws GamutError G.add_mesh!(study, "tail", [line, quad()]; units="m", varies="points")
            @test_throws GamutError G.add_mesh!(study, "tail", (m for m in (line, 3)); units="m", varies="points")
            @test refused(() -> G.add_mesh!(study, "tail", [line]; units="m"), "say what varies")
            @test refused(() -> G.add_mesh!(study, "tail", [line]; units="m", varies="mesh", counts=([3], [0])), "three parts")
            for (values, words) in ((["a"], (;)), (["a", 2], (;)), (["a", missing], (;)), ("ab", (;)), (["a", "b"], (role="what",)))
                @test_throws GamutError G.add_label!(study, "zone", values; words...)
            end
            for (key, value) in (("a/b", 1), ("ok", NaN), ("why", nothing), ("third", 1//3), ("big", big(2)^70))
                @test_throws GamutError G.set_note!(study, key, value)
            end
            G.add_quantity!(study, "u", "Pa", 2ones(2, 3, 1); mesh="wing", vector="x")           # the names are free
            G.add_quantity!(study, "p_std", "Pa", (ones(1, 3), ones(1, 3)); mesh="wing", of="p", statistic="std")
        end
        G.open(path; check="all") do study
            @test [G.names(study, k) for k in ("inputs", "results", "other", "labels", "meshes", "vectors")] == [[], ["p"], ["u_x", "p_std"], ["run"], ["wing"], ["u"]]
            @test isempty(study.notes) && all(==(2), values(study, "u"))
        end
        rm(path)
    end

    @testset "the units of a mesh are those declared" begin
        path = joinpath(folder, "mm.gamut")
        G.create(s -> G.add_run!(s, (cl=1.0,); mesh=quad()), path; format="gamut/2", results=(cl="1",), meshes=(w="mm",))
        wing = G.open(s -> G.mesh(s, "w"), path)
        metres = copy(wing)
        metres.points, metres.units = wing.points / 1000, "m"
        for format in ("gamut/1", "gamut/2")
            G.create(joinpath(folder, "m$(format[end]).gamut"); format, results=(cl="1",), meshes=(mesh="m",)) do study
                @test refused(() -> G.add_run!(study, (cl=1.0,); mesh=wing), "its points are in mm, and it is declared in m")
                G.add_run!(study, (cl=1.0,); mesh=metres)
            end
        end
        G.create(joinpath(folder, "m.gamut"); format="gamut/2", n_rows=1) do study
            @test refused(() -> G.add_mesh!(study, "w", wing; units="m"), "in mm")
            @test refused(() -> G.add_mesh!(study, "w", [wing]; units="m", varies="mesh"), "in mm")
            G.add_mesh!(study, "w", metres; units="m")
        end
        @test wing.points[2, 1] == 1 && metres.points[2, 1] == 0.001 && wing.units == "mm"
    end

    @testset "a vector in parts, and on a mesh of each row" begin
        meshes = [quad(), G.Mesh([0.0 0; 1 0; 0 1], ([5], [1, 4], [1, 2, 3]))]
        speeds = [reshape(collect(0.0:7), 4, 2), reshape(collect(10.0:15), 3, 2)]
        why = fill("", 3, 2)
        speeds[2][3, 2], why[3, 2] = NaN, "failed"
        path = joinpath(folder, "vectors.gamut")
        G.create(path; format="gamut/2", n_rows=2) do study
            G.add_mesh!(study, "w", meshes; units="m", varies="mesh")
            G.add_mesh!(study, "f", quad(); units="m")
            @test refused(() -> G.add_quantity!(study, "u", "m s-1", reverse(speeds); mesh="w", vector=("x", "y")), "4 x 2")
            G.add_quantity!(study, "u", "m s-1", (speeds[1], (speeds[2], why)); mesh="w", vector=("x", "y"), role="result")
            G.add_quantity!(study, "v", "m s-1", (speeds[1] .+ k for k in 0:1); mesh="f", vector=("x", "y"))
        end
        G.open(path; check="all") do study
            @test G.names(study, "vectors") == ["u", "v"]
            for k in 1:2
                @test isequal(values(study, "u"; rows=k), speeds[k]) && values(study, "v"; rows=k) == speeds[1] .+ (k - 1)
            end
            @test G.reasons(study, "u"; rows=2) == why
        end
    end

    @testset "runs are added to a file with the same call where $varies varies" for varies in (nothing, "points", "mesh")
        moved(k) = varies === nothing ? 0.0 : Float64(k)
        run(k) = ((a=float(k), n=k, cl=k == 3 ? NaN : k, s="s$k"), quad(moved(k); point_data=(p=fill(Float32(k), 4), u=fill(float(k), 4, 2)), cell_data=(z=["wall", "inlet"],)))
        declared = (inputs=(a=(units="1", role="design"), n=(units="1", role="condition", dtype=Int64)), results=(cl="1", p=(units="Pa", at="node"), u=(units="m s-1", at="node", vector=("x", "y"))),
                    labels=(s="status",), meshes=(mesh=(units="m", varies=varies),), mesh_labels=(z=(at="cell", categories=["wall", "inlet"]),))
        path, whole = joinpath(folder, "added.gamut"), joinpath(folder, "whole.gamut")
        G.create(path; format="gamut/1", declared...) do study
            foreach(k -> G.add_run!(study, run(k)[1]; mesh=run(k)[2]), 0:1)
        end
        G.open(path; mode="a") do study
            given, m = run(2)
            m.cell_data["Normals"] = zeros(2, 3)
            @test_logs (:warn, r"not declared, so not stored: Normals") @test G.add_run!(study, given; mesh=m) == 2
            @test refused(() -> G.add_run!(study, (a=1.0, n=1, s="x"); mesh=m), "run 4: cl is missing")
            @test refused(() -> G.add_run!(study, given; mesh=quad(moved(2); point_data=(p=fill(2^24 + 1, 4), u=ones(4, 2)), cell_data=(z=["wall", "inlet"],))), "16777217 is none that float32 holds")
            @test refused(() -> G.add_run!(study, given; mesh=m, fields=(p=ones(4),)), "not both")
            given, m = run(3)
            if varies === nothing
                @test refused(() -> G.add_run!(study, given; mesh=quad(1.0; m.point_data, m.cell_data)), "moved")
                @test G.add_run!(study, (; given..., p=m.point_data["p"], u=m.point_data["u"])) == 3            # the mesh is there
            else
                @test G.add_run!(study, given; mesh=m) == 3
            end
        end
        G.create(whole; format="gamut/1", declared...) do study
            foreach(k -> G.add_run!(study, run(k)[1]; mesh=run(k)[2]), 0:3)
        end
        G.open(path) do a
            G.open(whole) do b
                @test replace(sprint(print, a), "added.gamut" => "whole.gamut") == sprint(print, b)
                @test all(name -> isequal(values(a, name), values(b, name)), ["a", "n", "cl", "s"])
                for k in 1:4
                    x, y = G.mesh(a; row=k), G.mesh(b; row=k)
                    @test x.points == y.points && x.point_data == y.point_data && x.cell_data == y.cell_data
                end
            end
        end
        @test isempty(filter(f -> f.severity == "error", G.validate(path)))
        foreach(rm, (path, whole))
    end

    @testset "the earlier and the present call add runs to one file" begin
        path = joinpath(folder, "both.gamut")
        G.create(path; writer="t", scalars=(cl="1",), labels=(s="status",), fields=(p="Pa",), mesh="shared", per="fixed", coordinates=(units="m", axes=2)) do study
            @test refused(() -> G.add_run!(study, (cl=1.0, s="a"); mesh=quad()), "declared by its parts")
            G.set_mesh!(study; points=quad().points, cells=([5, 5], [0, 3, 6], [0, 1, 2, 1, 3, 2]))
            G.add_run!(study, (cl=1.0, s="a"); fields=(p=ones(4),))
        end
        study = G.open(path; mode="a")
        @test G.add_run!(study, (cl=2.0, s="b"); mesh=quad(; point_data=(p=2ones(4),))) == 1
        @test G.add_run!(study, (cl=3.0, s="c"); fields=(p=3ones(4),)) == 2
        @test G.add_run!(study, (cl="unspecified", s="b", p=4ones(4))) == 3
        close(study)
        @test refused(() -> G.add_run!(study, (cl=2.0, s="b"); mesh=quad()), "closed")
        G.open(path) do s
            @test values(s, "s") == ["a", "b", "c", "b"] && values(s, "p"; nodes=1) == 1:4 && G.reasons(s, "cl") == ["", "", "", "unspecified"]
        end
        G.open(path; mode="a") do s                               # left open, the finalizer frees both handles
            G.add_run!(s, (cl=5.0, s="b", p=ones(4)))
        end
    end

    @testset "runs stay when the program is killed in $format" for format in ("gamut/1", "gamut/2")
        path = joinpath(folder, "killed-$(last(format)).gamut")
        program = """
            using GamutFile
            s = GamutFile.create($(repr(path)); format=$(repr(format)), results=(cl="1", p=(units="Pa", at="node")), meshes=(mesh="m",))
            for k in 0.0:2
                GamutFile.add_run!(s, (cl=k,); mesh=GamutFile.Mesh([0.0 0; 1 0]; point_data=(p=[k, k],)))
            end
            ccall(:_exit, Cvoid, (Cint,), 9)"""
        @test run(ignorestatus(`$(Base.julia_cmd()) --startup-file=no --project=$(Base.active_project()) -e $program`)).exitcode == 9
        if format == "gamut/1"
            G.open(path) do s
                @test s.row_ids == 0:2
                @test values(s, "cl") == 0:2 && values(s, "p") == [0 0; 1 1; 2 2]
            end
        else
            @test refused(() -> G.open(path), "unfinished")
        end
        G.open(path; mode="a") do s
            format == "gamut/2" && @test s.row_ids == 0:2
            @test G.add_run!(s, (cl=3.0, p=ones(2))) == 3
        end
        G.open(path) do s
            @test values(s, "cl") == 0:3 && values(s, "p") == [0 0; 1 1; 2 2; 1 1]
        end
    end

    @testset "the type of the points of a gamut/1 mesh" begin
        narrow = quad()
        narrow.points = Float32.(narrow.points)
        for (dtype, first, ok) in ((nothing, narrow, false), (nothing, quad(), true), (Float64, narrow, true), ("float32", narrow, true))
            path = joinpath(folder, "points.gamut")
            other = quad(0.1)
            G.create(path; format="gamut/1", results=(cl="1",), meshes=(mesh=(units="m", varies="points", dtype=dtype),)) do study
                G.add_run!(study, (cl=1.0,); mesh=first)
                ok || @test refused(() -> G.add_run!(study, (cl=1.0,); mesh=other), "Declare the dtype of the mesh")
                ok && G.add_run!(study, (cl=1.0,); mesh=other)
            end
            ok && @test G.open(s -> G.mesh(s; row=2).points, path) == (dtype == "float32" ? Float32.(other.points) : other.points)
            rm(path)
        end
        @test refused(() -> G.create(joinpath(folder, "x.gamut"); format="gamut/2", meshes=(w=(units="m", dtype="float32"),)), "float64")
    end

    # --- Julia's own numbers, arrays and names ---

    @testset "a number is stored as given or refused, in $format" for format in ("gamut/1", "gamut/2")
        path = joinpath(folder, "numbers.gamut")
        kinds = (half=1//2, big=big"0.25", int8=Int8(-3), wide=UInt64(2)^53, half16=Float16(0.1), narrow=0.1f0, mixed=Any[1, 2.5], from=1:2)
        G.create(path; format, results=NamedTuple(k => "1" for k in (:half, :big, :int8, :wide, :half16, :narrow)), inputs=(n=(units="1", role="design", dtype=Int),),
                 constants=(area=(1//4, "m2"), step=(Float16(0.1), :m), blades=(0x03, 1))) do study
            row = (; n=big(7), (k => kinds[k] for k in (:half, :big, :int8, :wide, :half16, :narrow))...)
            G.add_run!(study, row)
            for (name, value, words) in ((:half, 1//3, "1//3 is not exact as a float64"), (:half, big"0.1", "not exact"), (:half, pi, "π is not exact"),
                                         (:half, 2^53 + 1, "float64"), (:n, big(2)^64, "outside int64"), (:n, UInt64(2)^63, "outside int64"), (:n, 0.5, "n"),
                                         (:half, 1.0im, "takes numbers"), (:half, 'a', "takes numbers"), (:half, (1.0, 2.0), "takes numbers"),
                                         (:half, [[1.0], [2.0]], "array of arrays"), (:half, [true], "true or false"), (:half, nothing, "takes numbers"))
                @test refused(() -> G.add_run!(study, (; row..., name => value)), words)
            end
        end
        G.open(path) do study
            @test only(values(study, "half")) === 0.5 && only(values(study, "big")) === 0.25 && only(values(study, "int8")) == -3 && only(values(study, "wide")) == 2.0^53
            @test only(values(study, "half16")) === Float32(Float16(0.1)) && only(values(study, "narrow")) === 0.1f0 && only(values(study, "n")) === 7
            @test values(study, "area") === 0.25 && values(study, "step") === Float32(Float16(0.1)) && values(study, "blades") === 3.0
        end
        rm(path)
        for (words, given) in ("not exact" => (; constants=(k=(1//3, "1"),)), "not exact" => (; inputs=(a=(units="1", role="design", lower=0, upper=big"0.1"),)),
                               "not missing" => (; inputs=(a=(units="1", role="design", lower=missing),)), "whole numbers" => (; compression=2.5), "not exact" => (; notes=(k=1//3,)),
                               "categories are texts, not 2" => (; labels=(s=(categories=[2, 1],),)), "the role of the label" => (; labels=(s=["ok", "bad"],)),
                               "named tuple or Dict" => (; mesh_labels=(z="cell",)), "ends in a comma" => (; results="1"),
                               "cl is given twice" => (; results=Dict(:cl => "1", "cl" => "1")), "units is given twice" => (; results=(cl=Dict(:units => "1", "units" => "m"),)),
                               "a is given twice" => (; notes=Dict(:a => 1, "a" => 2)), "give its units" => (; results=(cl=1,)),
                               "cl: at is text" => (; results=(cl=(units="1", at=Dict()),)), "its value and its units" => (; constants=(k=3.0,)))
            @test refused(() -> G.create(path; format, results=(y="1",), given...), words) && !isfile(path)
        end
    end

    @testset "an axis is its values and units, its labels, or a length" begin
        path = joinpath(folder, "axes.gamut")
        create(; axes) = G.create(path; format="gamut/2", n_rows=1, axes)
        for (words, x) in ("has units" => [10.0, 20.0], "has units" => 1:3, "has units" => (1.0, 2.0), "has units" => ("Hz", [1.0, 2.0]), "a length, not \"re\"" => "re",
                           "a length, not 2.5" => 2.5, "one list" => ([1.0 2.0], "Hz"), "not exact" => ([1//3], "Hz"), "takes numbers" => (["a"], "Hz"),
                           "coordinates is one list" => (coordinates="abc", units="Hz"), "labels are texts" => (labels=[1, 2],))
            @test refused(() -> create(; axes=(f=x,)), words) && !isfile(path)
        end
        study = create(; axes=(f=(1:2, :Hz), g=(Float32[0.5, 1], "Hz"), h=(coordinates=[1//2, 1], units="m", long_name="H"), part=(:re, :im), two=[:a, "b"], n=0x02))
        G.add_quantity!(study, :q, "1", reshape(1.0:8, 1, 2, 2, 2); axes=(:f, "part", :n))
        G.add_quantity!(study, "r", :Pa, [1.0 2]; axes=:two)
        close(study)
        G.open(path) do s
            @test G.names(s, "axes") == ["f", "g", "h", "part", "two", "n"] && values(s, "f") == [1, 2] && values(s, "g") == [0.5, 1] && values(s, "h") == [0.5, 1]
            @test values(s, "part") == ["re", "im"] && G.describe(s, "h").long_name == "H" && G.describe(s, "n").length == 2
            @test values(s, :q) == reshape(1.0:8, 1, 2, 2, 2) && G.describe(s, "q").axes == ["f", "part", "n"] && G.describe(s, "r").axes == ["two"]
        end
    end

    @testset "arrays of every kind arrive in the order they are indexed" begin
        path = joinpath(folder, "arrays.gamut")
        a = reshape(collect(1.0:24), 2, 4, 3)
        layouts = [a, view(cat(a, a; dims=1), 1:2, :, :), PermutedDimsArray(permutedims(a, (3, 1, 2)), (2, 3, 1)), Moved(a), reshape(1.0:24, 2, 4, 3), Any[a[i, j, k] for i in 1:2, j in 1:4, k in 1:3],
                   convert(Array{Union{Missing,Float64}}, a), Int8.(a), Float32.(a)]
        G.create(path; format="gamut/2", n_rows=2) do study
            G.add_mesh!(study, "w", bare(); units="m")
            for (k, x) in enumerate(layouts)
                G.add_quantity!(study, "u$k", "1", x; mesh="w", vector=("x", "y", "z"))
            end
            G.add_quantity!(study, "t", "1", transpose([1.0 2; 3 4; 5 6; 7 8]); mesh="w", reasons=fill("", 2, 4))
            G.add_quantity!(study, "c", "1", Moved([5.0, 6.0]))
            G.add_quantity!(study, "one", "1", (1.5 for _ in 1:2))
            G.add_label!(study, "s", view(["a", "b", "c"], 2:3))
            G.add_label!(study, "ok", BitVector([true, false]))
            G.add_label!(study, "z", Any[4, 5, 6, 7]; mesh="w", at=:node)
        end
        G.open(path) do s
            @test all(k -> values(s, "u$k") == a, eachindex(layouts)) && eltype(values(s, "u9")) == Float32
            @test values(s, "t") == [1 3 5 7; 2 4 6 8] && values(s, "c") == [5, 6] && values(s, "one") == [1.5, 1.5]
            @test values(s, "s") == ["b", "c"] && values(s, "ok") == ["true", "false"] && values(s, "z") == 4:7
            # What is read is indexed as it was given, whatever part is asked for.
            for (rows, nodes) in ((1, 2), (2:2, 2), (1, [4, 1]), (2:-1:1, 1:3), ([true, false], :), (Moved([2, 1]), Moved([false, true, true, false])), (0x02, Any[3]), (Int[], 2))
                pick(x) = x isa Moved ? collect(x) : x === 0x02 ? 2 : x == Any[3] ? [3] : x
                @test values(s, "u1"; rows, nodes) == a[pick(rows), pick(nodes), :] && size(G.reasons(s, "u1"; rows, nodes)) == size(a[pick(rows), pick(nodes), :])
            end
            for (rows, words) in (3 => "3", 0 => "0", (1:10^15) => "1000000000000000", (0:1) => "0", 1.0 => "a position", [1.0] => "a position", true => "true", Bool[] => "0 true or false",
                                  "1" => "a position", [1 2] => "a position", big(2)^70 => "outside int64", [missing] => "a position")
                @test refused(() -> values(s, "c"; rows), words)
            end
            @test refused(() -> values(s, "c"; row_ids=[true]), "whole numbers") && refused(() -> values(s, "c"; row_ids="0"), "one list")
        end
    end

    @testset "what is set on a mesh is checked, and a copy is its own" begin
        m = quad(; point_data=(p=1:4,), point_ids=[9, 4, 7, 1])
        other = copy(m)
        other.points = view([1 2; 3 4; 5 6], :, 1:2)
        other.point_ids = nothing
        other.point_data["p"] = zeros(3)
        other.celltypes, other.cell_offsets, other.cell_connectivity = [5], 1:3:4, (1, 2, 3)
        @test other.point_ids == 0:2 && other.points isa Matrix{Float64} && other.n_cells == 1 && other.cell_offsets == [1, 4]
        @test m.point_ids == [9, 4, 7, 1] && m.n_points == 4 && m.point_data["p"] == 1:4 && m.n_cells == 2 && m.points[2, 1] == 1
        for (words, name, value) in (("points are a matrix", :points, zeros(4)), ("takes numbers", :points, [missing 1.0]), ("not exact", :points, [1//3 1]), ("one list", :cell_offsets, 4),
                                     ("0 to 255", :celltypes, [256]), ("whole numbers", :cell_connectivity, [0.5]), ("2 given for 4", :point_ids, [1, 2]),
                                     ("each by its name", :point_data, [1.0]), ("has no cell to set", :cell, 1))
            @test refused(() -> setproperty!(m, name, value), words)
        end
        for cells in (5, ([5], [1, 4]), Dict(1 => 2), (celltypes=[5], offsets=[1, 4], points=[1, 2, 3]), "abc")
            @test refused(() -> G.Mesh(zeros(3, 2), cells), "cells are (celltypes")
        end
        # Changed after it was made, so that its parts no longer agree.
        path = joinpath(folder, "changed.gamut")
        G.create(path; format="gamut/2", results=(y="1",), meshes=(w="m",)) do study
            m.points = zeros(3, 2)
            @test refused(() -> G.add_run!(study, (y=1.0,); mesh=m), "4 point_ids for 3")
            m.point_ids, m.cell_offsets = nothing, [1]
            @test refused(() -> G.add_run!(study, (y=1.0,); mesh=m), "2 celltypes and 1 cell_offsets")
            @test refused(() -> G.add_run!(study, (y=1.0,); mesh=G.Mesh(zeros(3, 2), ([5], [0, 3], [0, 1, 2]))), "run 1")   # counted from 0
            G.add_run!(study, (y=1.0,); mesh=other)
        end
    end

    @testset "names in the order given, from symbols and strings" begin
        for format in ("gamut/1", "gamut/2")
            path = joinpath(folder, "names.gamut")
            G.create(path; format, title=:Polar, source=SubString("my solver 2", 1:9), results=(z="1", a=:Pa, m="1"), inputs=Dict(name => (units="1", role="design") for name in ("b", :a1, "c")),
                     labels=(run=:group, s=(role=:status, categories=(:ok, "bad")))) do study
                G.add_run!(study, Dict("z" => 1, :a => 2, "m" => 3, :b => 4, "a1" => 5, "c" => 6, :run => :first, "s" => SubString("bad ", 1:3)))
                format == "gamut/2" && G.add_run!(study, (z=:failed, a=2, m=3, b=4, a1=5, c=6, run="first", s=:ok))
            end
            G.open(path) do s
                @test G.names(s, :results) == (format == "gamut/1" ? ["a", "m", "z"] : ["z", "a", "m"]) && G.names(s, "inputs") == ["a1", "b", "c"]
                @test values(s, :run)[1] == "first" && values(s, "s")[1] == "bad" && G.describe(s, :s).categories == ["ok", "bad"] && G.describe(s).title == "Polar"
                @test format == "gamut/1" || G.reasons(s, :z) == ["", "failed"]
            end
            rm(path)
        end
    end

    @testset "a mistake is told in plain words" begin
        two(; more...) = G.create(joinpath(folder, "told.gamut"); format="gamut/2", more...)
        one = (inputs=(a=(units="1", role="design"),),)
        @test refused(() -> G.add_run!(two(; one...), [1.0, 2.0]), "values gives each by its name")
        @test refused(() -> G.add_run!(two(; one..., meshes=(w="m",)), (a=1.0,); meshes=quad()), "give one as mesh")
        @test refused(() -> G.add_run!(two(; one..., meshes=(w="m",)), (a=1.0,); meshes=Dict(:w => quad(), "w" => quad())), "w is given twice")
        @test refused(() -> G.add_run!(two(; one..., meshes=(w=(units="m", varies="points"),)), (a=1.0,); mesh=quad(), shape_id=Dict(:w => 1, "w" => 2)), "w is given twice")
        @test refused(() -> G.add_run!(two(; one...), (a=1.0,); row_id=true), "row_id takes whole numbers") && refused(() -> G.add_run!(two(; one...), (a=1.0,); row_id=0.5), "row_id")
        @test refused(() -> G.add_run!(two(; labels=(s="status",)), (s=nothing,)), "category as text")
        @test refused(() -> G.add_run!(two(; meshes=(w="m",), mesh_labels=(z=(at="cell",),)), (z=["in"],); mesh=quad()), "with the arrays on that mesh")
        @test refused(() -> G.add_run!(two(; results=(p=(units="Pa", at="node"),), meshes=(w="m",)); mesh=quad(; point_data=(p=1.0,))), "a value per point or cell")
        @test refused(() -> two(; one..., revision=1.5), "whole numbers") && refused(() -> two(; row_ids=[1, 2], n_rows=3), "n_rows is 3 and row_ids has 2")
        @test refused(() -> two(; row_ids=[true, false]), "whole numbers") && refused(() -> two(; n_rows=2, inputs=(a=(units="1", role="design"),)), "added one at a time")
        @test refused(() -> G.create(joinpath(folder, "wing", "support", "s.gamut"); format="gamut/2", one...), joinpath("wing", "support"))
        @test refused(() -> G.open(joinpath(folder, "added.gamut"); mode="w"), "mode is")
        study = two(; n_rows=2)
        @test refused(() -> G.add_quantity!(study, "x", "1", "failed"), "array of numbers") && refused(() -> G.add_quantity!(study, "x", "1", (a=1,)), "x")
        @test refused(() -> G.add_quantity!(study, "x", "1", [1.0, NaN]; reasons=["", 9]), "0 to 5") && refused(() -> G.add_quantity!(study, "x", "1", [1.0, NaN]; reasons=["failed"]), "size")
        @test refused(() -> G.add_quantity!(study, "x", "1", [(1.0, 2.0), (3.0, 4.0)]), "as a matrix")
        for lost in 1:15                                # none of these was closed, and none has a run
            GC.gc(false)
        end
        @test !isfile(joinpath(folder, "told.gamut"))
    end

    # --- opening ---

    @testset "a file that cannot be opened says why" begin
        G.create(s -> G.add_run!(s, (a=1.0,)), joinpath(folder, "good.gamut"); format="gamut/2", inputs=(a=(units="1", role="design"),), file_id="cone")
        good = joinpath(folder, "good.gamut")
        bytes = read(good)
        write(joinpath(folder, "cut.gamut"), bytes[1:end÷2])
        write(joinpath(folder, "text.gamut"), "not a study")
        at = first(findfirst(codeunits("gamut/2"), bytes))
        write(joinpath(folder, "root.gamut"), [bytes[1:at-1]; zeros(UInt8, 7); bytes[at+7:end]])
        # A gamut/2 file with a root alone, whose attribute asks for Gamut 9.9.
        write(joinpath(folder, "later.gamut"), base64decode("iUhERg0KGgoDCAgAAAAAAAAAAAD//////////9MAAAAAAAAAMAAAAAAAAADbI7rQT0hEUgIAmAISAAAAAP////////////" *
            "////////8KAgABAAAVEgAEAAD/////////////////////DDsAAAMAGQAIAAQAAE5FRURTX0dBTVVUXzkuOV9PUl9MQVRFUgATAQAADQAAAAIAAAB0ZWxlcG9ydGF0aW9uDCMAAAMABwAIAAQAAGZv" *
            "cm1hdAATAQAABwAAAAIAAABnYW11dC8y/mRktQ=="))
        for (name, words) in ("cut" => "cut.gamut\" as an HDF5 file", "text" => "text.gamut\" as an HDF5 file", "root" => "its root group cannot be read",
                              "later" => "the file needs Gamut 9.9 or later", "nothing here" => "there is no file")
            @test refused(() -> G.open(joinpath(folder, name * ".gamut")), words)
        end
        @test refused(() -> G.open(good; mode="a", memory=5), "for reading") && refused(() -> G.open(good; threads=2), "one thread") && refused(() -> G.open(good; check="some"), "check")
        @test G.open(s -> values(s, "a"), good; check="all", memory=10^8) == [1.0]
        one = joinpath(folder, "one.gamut")
        G.create(s -> G.add_run!(s, (a=1.0,)), one; format="gamut/1", inputs=(a=(units="1", role="design"),))
        @test refused(() -> G.open(one; check="all"), "check and memory are for gamut/2") && refused(() -> G.open(one; mode="a", memory=5), "check and memory are for gamut/2")
        @test refused(() -> G.extract(good, joinpath(folder, "no.gamut"), [1]), "is gamut/2, and this call is for gamut/1")
        X = G.Exchange
        X.new_study() do layout
            X.add_typed_quantity!(layout, "a", "1", Float64[])
            X.declare_input!(layout, "a", "condition"; bounds=(0.0, 1.0))
            X.add_typed_quantity!(layout, "b", "1", Float64[])
            X.create_contract(layout, "m", 1, [X.Operation("m", "example/1", ["a"], ["b" => "y"])], joinpath(folder, "model.gamut"))
        end
        @test refused(() -> G.open(joinpath(folder, "model.gamut")), "open_contract")
        # Printed, a later revision says which it is.
        G.create(s -> G.add_run!(s, (a=2.0,); row_id=1), joinpath(folder, "more.gamut"); format="gamut/2", inputs=(a=(units="1", role="design"),))
        G.open(good) do base
            @test occursin("identity  cone revision 1", sprint(print, base))
            G.open(more -> X.create_revision(base, more, 2, joinpath(folder, "two.gamut")), joinpath(folder, "more.gamut"))
        end
        @test occursin("identity  cone revision 2, parent revision 1, grew from 1 earlier version", G.open(s -> sprint(print, s), joinpath(folder, "two.gamut")))
    end

    @testset "the kinds of names in $format" for format in ("gamut/1", "gamut/2")
        path = joinpath(folder, "kinds.gamut")
        G.create(path; format, inputs=(a=(units="1", role="design"),), results=(y="1", u=(units="1", at="node", vector=("x", "y"))), labels=(s="status",), constants=(k=(1, "1"),),
                 meshes=(mesh="m",), mesh_labels=(z=(at="cell",),)) do study
            G.add_run!(study, (a=1, y=2, u=ones(4, 2), s="ok"); mesh=quad(; cell_data=(z=[7, 8],)))
        end
        G.open(path) do s
            want = Dict("inputs" => ["a"], "results" => ["y", "u_x", "u_y"], "other" => [], "labels" => ["s"], "constants" => ["k"], "meshes" => ["mesh"], "mesh_labels" => ["z"],
                        "axes" => [], "vectors" => ["u"], "correspondences" => [])
            @test all(((kind, names),) -> G.names(s, kind) == names, want) && refused(() -> G.names(s, "result"), "results") && refused(() -> G.names(s, nothing), "text")
        end
        rm(path)
    end

    # --- handles, tasks and the end of a program ---

    @testset "a closed or released study refuses, and none is freed twice" begin
        X = G.Exchange
        path = joinpath(folder, "handles.gamut")
        study = G.create(path; format="gamut/2", n_rows=3)
        for call in (copy, deepcopy, s -> deepcopy([s]))
            @test refused(() -> call(study), "cannot be copied")
        end
        # Its own iterator closes it: the part that follows is refused, and nothing is written twice.
        parts = (k == 2 ? (close(study); [2.0]) : [1.0] for k in 1:3)
        @test_throws GamutError G.add_quantity!(study, "a", "1", parts)
        isopen(study) && (G.add_quantity!(study, "a", "1", ones(3)); close(study))
        for call in (() -> G.add_quantity!(study, "b", "1", ones(3)), () -> G.add_mesh!(study, "w", quad(); units="m"), () -> G.add_label!(study, "s", ["a", "b", "c"]), () -> G.set_note!(study, "a", 1))
            @test refused(call, "is closed")
        end
        reader = G.open(path)
        @test refused(() -> copy(reader), "cannot be copied") && refused(() -> deepcopy((reader,)), "cannot be copied")
        coupled = X.open_study(path)
        view = G.OpenStudy(coupled)
        X.release(coupled)
        @test refused(() -> values(view, "a"), "released") && refused(() -> values(coupled, "a"), "released") && close(view) === nothing
        close(reader); close(reader)
        # A study of Exchange that is released while a column is added to it.
        built = X.new_study()
        X.set_rows!(built, Int64[1, 2])
        @test refused(() -> G.add_quantity!(built, "a", "1", (k == 1 ? [1.0] : (X.release(built); [2.0]) for k in 1:2)), "released")
        @test refused(() -> G.add_quantity!(built, "a", "1", ones(2)), "released")
        built = X.new_study()
        X.set_rows!(built, Int64[1, 2])
        @test refused(() -> G.add_quantity!(built, "a", "1", (G.add_label!(built, "s", ["a", "b"]) === nothing ? [1.0] : [2.0] for _ in 1:2)), "being added")
        G.add_quantity!(built, "a", "1", ones(2))
        @test G.describe(built, "a").units == "1" && G.names(built, "other") == ["a"]
        X.release(built)
    end

    # --- what a run does not have, and why --------------------------------------------------

    # n triangles in a row, which have n + 2 points.
    strip(n; more...) = G.Mesh([Float64(c == 1 ? k ÷ 2 : c == 2 ? k % 2 : 0) for k in 0:n+1, c in 1:2],
                               (fill(5, n), 1:3:3n+1, [k + c for k in 1:n for c in 0:2]); more...)

    @testset "an input says its role in $format" for format in ("gamut/1", "gamut/2")
        path = joinpath(folder, "roles.gamut")
        for (words, given) in (("a: say its role: \"design\" for what is built", "1"), ("a: say its role", (units="1", lower=0, upper=1)),
                               ("the role of an input is", (units="1", role="result")))
            @test refused(() -> G.create(path; format, inputs=(a=given,), results=(y="1",)), words) && !isfile(path)
        end
    end

    @testset "shapes that runs share in $format where $varies varies" for format in ("gamut/1", "gamut/2"), varies in ("points", "mesh")
        path = joinpath(folder, "members.gamut")
        # Three members, which have the same cells where the points alone vary.
        rise(member) = Float64(member[1] - 'a')
        shape(member) = varies == "points" ? wing_like(rise(member)) : strip(2 + Int(rise(member)))
        wing_like(z) = (m = strip(2); m.points = m.points .+ [0 z]; m)
        function add(study, member, alpha; more...)
            m = shape(member)
            G.add_run!(study, (alpha=alpha, case=member, p=alpha .+ (1:m.n_points)); mesh=m, more...)
        end
        label = format == "gamut/1" ? "group" : (role="group", categories=["c", "b", "a"])
        study = G.create(path; format, inputs=(alpha=(units="degree", role="condition"),), results=(p=(units="Pa", at="node"),), labels=(case=label,),
                         meshes=(mesh=(units="m", varies, group="case"),))
        for alpha in (1.0, 2.0), member in ("b", "a")
            add(study, member, alpha)
        end
        other = shape("a")
        other.points[1, 1] += 1e-9
        for (words, given) in ((format == "gamut/1" ? "one geometry" : "one shape", (mesh=other,)), ("give the mesh of its case with every run", (;)),
                               ("the label case says which shape each run has", (mesh=shape("a"), shape_id=0)))
            @test refused(() -> G.add_run!(study, (alpha=3.0, case="a", p=ones(shape("a").n_points)); given...), words)
        end
        close(study)
        members = ["b", "a", "b", "a"]
        if format == "gamut/1"                       # a new member brings its shape
            G.open(path; mode="a") do study
                @test add(study, "a", 3.0) == 4 && add(study, "c", 3.0) == 5
                @test refused(() -> G.add_run!(study, (alpha=3.0, case="a", p=ones(other.n_points)); mesh=other), "already has other geometry")
            end
            append!(members, ["a", "c"])
        end
        G.open(path) do study
            @test values(study, "case") == members && G.describe(study, "mesh").group == "case"
            @test G.describe(study, "mesh").n_shapes == length(unique(members))
            if format == "gamut/2"
                @test G.describe(study, "case").without_rows == ["c"]
            end
            for (row, member) in enumerate(members)
                m = G.mesh(study; row)
                @test m.points == shape(member).points && m.cell_connectivity == shape(member).cell_connectivity
                @test m.point_data["p"] == values(study, "alpha"; rows=row) .+ (1:m.n_points)
            end
        end
        @test isempty(filter(f -> f.severity != "warning", G.validate(path)))
        rm(path)
    end

    @testset "a run that misses some values" begin
        path = joinpath(folder, "taps.gamut")
        full = (cl=0.5, cp=[0.0, 1, 2, 3], u=reshape(1.0:8, 4, 2), peaks=[1.0, 2, 3])
        cp, u = [0.0, NaN, 2, NaN], collect(full.u)
        u[3, 2] = NaN
        declared = (results=(cl="1", cp=(units="1", at="node"), u=(units="m s-1", at="node", vector=("x", "y")), peaks=(units="Hz", axes=["mode"])),
                    axes=(mode=3,), meshes=(wing="m",))
        study = G.create(path; format="gamut/2", declared...)
        run(; more...) = (; full..., more...)
        G.add_run!(study, run(; cp, u, peaks=[1.0, NaN, NaN]); mesh=quad(), reasons=(cp=["", "failed", "", "withheld"], u=["" ""; "" ""; "" "not observed"; "" ""], peaks=[0, 5, 5]))
        G.add_run!(study, run(; cl=NaN, cp=Float32.(cp), u); reasons=Dict(:cp => "failed", "u" => :withheld, "cl" => "not applicable"))
        G.add_run!(study, (cl=0.5, u=full.u, peaks=full.peaks); mesh=quad(; point_data=(cp=cp,)), reasons=(cp=["", "failed", "", "withheld"],))
        for (words, more, reasons) in (("holds NaN at node 2, and its reasons have none there", (;), (cp=["", "", "failed", ""],)),
                                       ("and a reason why it is missing. A missing value is NaN", (;), (cp=["failed", "failed", "", "withheld"],)),
                                       ("an array of 3 numbers and its values an array of 4 numbers", (;), (cp=["", "failed", ""],)),
                                       ("an array of 2 x 4 and its values an array of 4 x 2", (;), (u=fill("", 2, 4),)),
                                       ("lost", (;), (cp="lost",)), ("lost", (;), (cp=["", "lost", "", ""],)), ("0 to 5", (;), (cp=[0, 6, 0, 1],)),
                                       ("cq has reasons and is no declared result", (;), (cq="failed",)), ("give NaN there, and its reason in reasons", (; cp=[1, missing, 2, 3]), nothing),
                                       ("has reasons too", (; cl="failed"), (cl="withheld",)), ("reasons gives each by its name", (;), "failed"))
            @test refused(() -> G.add_run!(study, run(; cp, more...); reasons), words)
        end
        @test_logs close(study)                                # each has its reason, so there is nothing to say
        G.open(path; check="all") do study
            @test G.reasons(study, "cp") == ["" "failed" "" "withheld"; "" "failed" "" "failed"; "" "failed" "" "withheld"] && isequal(values(study, "cp"; rows=1), cp)
            @test G.reasons(study, "u"; rows=1) == ["" ""; "" ""; "" "not observed"; "" ""] && G.reasons(study, "u"; rows=2)[3, 2] == "withheld"
            @test isequal(values(study, "u"; rows=1), u) && G.reasons(study, "peaks"; rows=1) == ["", "not applicable", "not applicable"]
            @test G.reasons(study, "cl") == ["", "not applicable", ""]
        end
        rm(path)
        # NaN alone is taken too, and counted once when the study is closed.
        study = G.create(path; format="gamut/2", declared...)
        G.add_run!(study, run(; cl=NaN, cp); mesh=quad())
        @test_logs G.add_run!(study, run(; cp=NaN))
        @test_logs (:info, r"gamut: 7 values of cl and cp are NaN without a reason, first in run 1, and stored as \"unspecified\"") close(study)
        x = "unspecified"
        G.open(s -> (@test G.reasons(s, "cp") == ["" x "" x; x x x x] && G.reasons(s, "cl") == [x, ""]), path)
        rm(path)
        G.create(path; format="gamut/1", results=(cl="1",)) do study
            @test refused(() -> G.add_run!(study, (cl=NaN,); reasons=(cl="failed",)), "gamut/1 has no place for why a value is missing")
            @test refused(() -> G.add_run!(study, (cl=missing,)), "give NaN there")
            G.add_run!(study, (cl=NaN,))
        end
        rm(path)
    end

    @testset "a column that misses some values" begin
        path = joinpath(folder, "gaps.gamut")
        a = [0.0 NaN; 1 2; NaN NaN]
        G.create(path; format="gamut/2", n_rows=3, axes=(k=2,)) do study
            words = (axes=["k"], role="result")
            @test_logs G.add_quantity!(study, "a", "1", a; words...)          # close says it of all
            @test_logs G.add_quantity!(study, "b", "1", a; words..., reasons="failed")
            @test_logs G.add_quantity!(study, "c", "1", (a[k, :] for k in 1:3); words..., reasons="failed")
            @test_logs G.add_quantity!(study, "d", "1", ((a[1:2, :], "withheld"), (a[3:3, :], ["failed" "not observed"])); words...)
            for (words, given) in (("e holds NaN in row 1", (role="design",)), ("its reasons have none there", (role="result", reasons=["", "", ""])),
                                   ("lost", (reasons="lost",)))
                @test refused(() -> G.add_quantity!(study, "e", "1", [NaN, 1, 2]; given...), words)
            end
            @test refused(() -> G.add_quantity!(study, "e", "1", [([1.0], "lost"), [1.0, 2]]), "lost")
            G.add_quantity!(study, "e", "1", [NaN, 1, 2]; reasons="not applicable")
        end
        G.open(path; check="all") do study
            f, x = "failed", "unspecified"
            @test G.reasons(study, "a") == ["" x; "" ""; x x] && G.reasons(study, "b") == G.reasons(study, "c") == ["" f; "" ""; f f]
            @test G.reasons(study, "d") == ["" "withheld"; "" ""; f "not observed"] && G.reasons(study, "e") == ["not applicable", "", ""]
        end
        rm(path)
    end

    @testset "a run without a mesh" begin
        path = joinpath(folder, "failed.gamut")
        solved(n) = strip(n; point_data=(p=n .+ (0.0:n+1), patch=[fill("wall", n + 1); "hole"]), cell_data=(q=0.5 .* (1:n),))
        G.create(path; format="gamut/2", results=(mass="kg", p=(units="Pa", at="node"), q=(units="1", at="cell"), flap=(units="degree",)),
                 meshes=(part=(units="m", varies="mesh"),), mesh_labels=(patch=(at="node", categories=["wall", "hole"]),)) do study
            run = (mass=1.0, flap="not applicable")
            # The first run is one of them: nothing is known of the mesh yet.
            G.add_run!(study, (mass="failed", flap=5.0); mesh="failed")
            G.add_run!(study, run; mesh=solved(3))
            G.add_run!(study, run; meshes=(part=:withheld,))
            for (words, given) in (("not \"meshing failed\"", (mesh="meshing failed",)), ("part is missing", (;)), ("or the reason why there is none, not Int64", (mesh=3,)))
                @test refused(() -> G.add_run!(study, run; given...), words)
            end
            @test refused(() -> G.add_run!(study, (; run..., p=ones(4)); mesh="failed"), "p is given, and the run has no part")
            G.add_run!(study, run; mesh=solved(1))
        end
        G.open(path; check="all") do study
            @test G.reasons(study, "part") == ["failed", "", "withheld", ""] && G.reasons(study, "part"; rows=3) == "withheld"
            @test isempty(values(study, "p"; rows=1)) && isempty(G.reasons(study, "q"; rows=3)) && values(study, "p"; rows=4) == [1, 2, 3]
            @test values(study, "patch"; rows=4) == ["wall", "wall", "hole"] && G.mesh(study; row=2).n_cells == 3
            @test G.reasons(study, "flap") == ["", "not applicable", "not applicable", "not applicable"] && isnan(values(study, "flap"; rows=2))
            @test refused(() -> G.mesh(study; row=1), "row 1 (ID 0) has no part, for the reason \"failed\"")
        end
        # Several runs can share a shape that is missing.
        shared = (results=(y="1",), meshes=(part=(units="m", varies="mesh"),))
        G.create(path * "2"; format="gamut/2", shared...) do study
            foreach(k -> G.add_run!(study, (y=k,); mesh=k < 3 ? "failed" : strip(2), shape_id=k ÷ 3), 1:4)
            @test refused(() -> G.add_run!(study, (y=5,); mesh=strip(2), shape_id=0), "the shape 0 has points in this run")
        end
        G.open(s -> (@test G.reasons(s, "part") == ["failed", "failed", "", ""] && G.describe(s, "part").n_shapes == 2), path * "2")
        # Where each run has the same mesh, or the file no place for the reason, the core says so.
        for (format, varies, words) in (("gamut/2", nothing, "the same in every run"), ("gamut/2", "points", "Declare varies as \"mesh\""),
                                        ("gamut/1", "mesh", "gamut/1 has no place for a run without a mesh"))
            one = joinpath(folder, "unmeshed.gamut")
            declared = (results=(y="1",), meshes=(mesh=(units="m", varies),))
            G.create(one; format, declared...) do study
                @test refused(() -> G.add_run!(study, (y=1,); mesh="failed"), words)
                G.add_run!(study, (y=1,); mesh=strip(2))
            end
            format == "gamut/1" && G.open(s -> (@test refused(() -> G.add_run!(s, (y=1,); mesh="failed"), words)), one; mode="a")
            rm(one)
        end
    end

    @testset "a mesh by column that some rows lack" begin
        path = joinpath(folder, "shapes.gamut")
        meshes = ["failed", strip(3), :withheld, strip(1)]
        for given in ((mesh=meshes,), (mesh=(m for m in meshes), counts=([0, 5, 0, 3], [0, 3, 0, 1], 12)))
            G.create(path; format="gamut/2", n_rows=4) do study
                G.add_mesh!(study, "part", given.mesh; units="m", varies="mesh", counts=get(given, :counts, nothing))
                G.add_quantity!(study, "p", "Pa", [zeros(1, 0), ones(1, 5), zeros(1, 0), ones(1, 3)]; mesh="part", role="result")
            end
            G.open(path; check="all") do study
                @test G.reasons(study, "part") == ["failed", "", "withheld", ""] && G.mesh(study; row=4).n_cells == 1
                @test G.describe(study, "part").dimensions == 2
            end
            rm(path)
        end
        G.create(path; format="gamut/2", n_rows=2) do study
            @test refused(() -> G.add_mesh!(study, "part", "failed"; units="m"), "one mesh for every row")
            @test refused(() -> G.add_mesh!(study, "part", "failed"; units="m", varies="mesh"), "a mesh for each row")
            @test refused(() -> G.add_mesh!(study, "part", ["failed", strip(1)]; units="m", varies="points"), "have the same points")
            @test refused(() -> G.add_mesh!(study, "part", ["lost", strip(1)]; units="m", varies="mesh"), "lost")
            G.add_mesh!(study, "part", ["failed", "failed"]; units="m", varies="mesh")
        end
        G.open(s -> (@test G.reasons(s, "part") == ["failed", "failed"] && G.describe(s, "part").dimensions == 3), path)
        rm(path)
    end

    @testset "notes of a study that grows" begin
        X, at = G.Exchange, name -> joinpath(folder, "note_$name.gamut")
        function night(name, first, notes=nothing)
            G.create(at(name); format="gamut/2", inputs=(a=(units="1", role="design"),), results=(y="1",), notes) do study
                foreach(k -> G.add_run!(study, (a=k, y=2k); row_id=k), first:first+1)
            end
            return G.open(at(name))
        end
        base = night("a", 0, (solver="v1", setup="coarse", tolerance=0.5))
        @test_logs((:info, r"the note \"setup\" was \"coarse\" and is now \"fine from run 2\""),
                   X.create_revision(base, night("b", 2), 2, at("two"); notes=(setup="fine from run 2", checked_by="L", n=3)))
        G.open(s -> (@test s.notes == Dict("solver" => "v1", "setup" => "fine from run 2", "tolerance" => 0.5, "checked_by" => "L", "n" => 3)), at("two"))
        # The same notes contradict nothing, and what the added file alone says is asked for.
        X.create_revision(base, night("c", 4, (solver="v1", tolerance=0.5)), 2, at("three"))
        G.open(s -> (@test s.notes == base.notes), at("three"))
        other = night("d", 6, (solver="v2",))
        @test refused(() -> X.create_revision(base, other, 2, at("four")), "of the file that is added says \"v2\", and that of the study \"v1\"")
        @test refused(() -> X.create_revision(base, other, 2, at("four"); notes="later runs"), "notes gives each by its name")
        @test refused(() -> X.create_revision(base, other, 2, at("four"); notes=(solver=nothing,)), "note solver") && !isfile(at("four"))
        X.create_revision(base, other, 2, at("four"); notes=Dict("solver" => "v1, and v2 from run 6"))
        G.open(s -> (@test s.notes["solver"] == "v1, and v2 from run 6"), at("four"))
        # Late results in the same way.
        G.create(at("late"); format="gamut/2", row_ids=[0, 1], computed_from_version_id=G.describe(base).version_id, notes=(loads="solver C",)) do study
            G.add_quantity!(study, "a", "1", [0.0, 1]; role="design")
            G.add_quantity!(study, "load", "N", [3.0, 4]; role="result")
        end
        late = G.open(at("late"))
        remarks = ["stale"]
        @test_throws InexactError X.add_results(base, late, 2, at("five"); status=Dict(1.5 => "failed"), remarks)
        @test isempty(remarks) && !isfile(at("five"))
        @test refused(() -> X.add_results(base, late, 2, at("five")), "says \"solver C\", and the study has none")
        X.add_results(base, late, 2, at("five"); notes=(loads="solver C",))
        G.open(s -> (@test s.notes == merge(base.notes, Dict("loads" => "solver C"))), at("five"))
        foreach(close, (base, other, late))
        for join in (X.create_revision, X.add_results)
            remarks = ["stale"]
            @test_throws G.GamutError join(base, late, 3, at("closed"); remarks)
            @test isempty(remarks) && !isfile(at("closed"))
        end
    end

    @testset "tasks share a study, and one may close it" begin
        path = joinpath(folder, "tasks.gamut")
        G.create(path; format="gamut/2", results=(y="1", p=(units="Pa", at="node")), meshes=(w="m",)) do study
            @sync for k in 1:40
                Threads.@spawn G.add_run!(study, (y=k,); mesh=quad(; point_data=(p=fill(float(k), 4),)))
            end
        end
        G.open(s -> (@test sort(values(s, "y")) == 1:40 && values(s, "p"; nodes=2) == values(s, "y")), path)
        X = G.Exchange
        told(e) = e isa GamutError && (occursin("closed", e.message) || occursin("released", e.message))
        for _ in 1:15, (open, close_it) in ((G.open, close), (X.open_study, X.release))
            study = open(path)
            readers = [Threads.@spawn(try
                while true
                    G.mesh(study; row_id=2)
                    values(study, "p")
                    yield()
                end
            catch e
                e
            end) for _ in 1:3]
            sleep(0.002)
            close_it(study)
            @test all(told, fetch.(readers))
        end
    end

    @testset "finished runs survive an error and columns need close" begin
        path = joinpath(folder, "lost.gamut")
        begun(body) = """
            using GamutFile
            s = GamutFile.create($(repr(path)); format="gamut/2", $body
            """
        said(program) = (err = IOBuffer(); run(pipeline(`$(Base.julia_cmd()) --startup-file=no --project=$(Base.active_project()) -e $program`; stderr=err)); String(take!(err)))
        words = said(begun("results=(y=\"1\",)); GamutFile.add_run!(s, (y=1.0,))"))
        @test !occursin("was not written", words) && G.open(s -> values(s, "y"), path) == [1.0]
        G.open(path; mode="a") do s
            @test s.row_ids == [0]
            @test G.add_run!(s, (y=2.0,); row_id=9007199254740993) == 9007199254740993
            @test s.row_ids == [0, 9007199254740993]
        end
        @test G.open(s -> values(s, "y"; row_ids=9007199254740993), path) == 2.0
        path = joinpath(folder, "unclosed.gamut")
        words = said(begun("n_rows=1); GamutFile.add_quantity!(s, \"y\", \"1\", [1.0])"))
        @test occursin("unclosed.gamut was not written, and the columns added so far are lost.", words) && !isfile(path)
        @test isempty(said(begun("results=(y=\"1\",))")))
        @test_throws ErrorException G.create(path; format="gamut/2", results=(y="1",)) do study
            G.add_run!(study, (y=1.0,))
            G.add_run!(study, (y=1.0,))
            error("stop")
        end
        @test G.open(s -> values(s, "y"), path) == [1.0, 1.0]
        # The path was taken meanwhile: the study can go to another.
        path = joinpath(folder, "taken.gamut")
        study = G.create(path; format="gamut/2", results=(y="1",))
        G.add_run!(study, (y=1.0,))
        write(path, "taken")
        @test_throws GamutError close(study)
        close(study, joinpath(folder, "found.gamut"))
        @test read(path, String) == "taken" && G.open(s -> values(s, "y"), joinpath(folder, "found.gamut")) == [1.0]
        # With no other destination, the runs stay beside the original path.
        rm(path)
        study = G.create(path; format="gamut/2", results=(y="1",))
        G.add_run!(study, (y=3.0,); row_id=43)
        write(path, "taken")
        @test_throws GamutError close(study)
        finalize(study)
        @test read(path, String) == "taken"
        rm(path)
        @test G.open(s -> s.row_ids, path; mode="a") == [43]
        @test G.open(s -> values(s, "y"), path) == [3.0]
    end
end
