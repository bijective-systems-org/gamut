# The calls that studies of both formats share: GamutFile.open, create, Mesh and what
# reads and writes with them. What is written is read back as given, and what cannot
# be stored or answered is refused. runtests.jl includes it.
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

mktempdir() do folder
    for format in ("gamut/1", "gamut/2")
        one = format == "gamut/1"
        name, path = one ? "mesh" : "wing", joinpath(folder, one ? "1.gamut" : "2.gamut")
        own = one ? (; writer="tests") : (;)
        @testset "runs in $format" begin
            study = G.create(path; format, title="Wing", own...,
                             inputs=Dict("angle" => (units="degree", role="condition", lower=0, upper=9), "count" => (units="1", dtype=Int64)),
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
            @test values(study, "count"; rows=[3, 1]) == [2^53 + 3, 2^53 + 1] && values(study, "area") === 2.5 && values(study, "blades") === 3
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
            @test_throws ErrorException G.create(p; format, own..., inputs=(a="1",)) do study
                G.add_run!(study, (a=1.0,))
                error("stop")
            end
            @test isfile(p) == one
            rm(p; force=true)
        end
    end

    @testset "what a format has no place for" begin
        p = joinpath(folder, "x.gamut")
        @test refused(() -> G.create(p; writer="t", results=(y="1",), meshes=(wing="m",)), "wing")
        @test refused(() -> G.create(p; format="gamut/2", writer="t", results=(y="1",)), "source") && refused(() -> G.create(p; scalars=(y="1",)), "writer")
        @test refused(() -> G.create(p; format="gamut/3", results=(y="1",)), "gamut/3")
        @test refused(() -> G.create(p; writer="t", n_rows=3), "gamut/2")
        # An unknown word is refused in the older form too, as is the type of nothing.
        for (words, given) in (("\"unit\"", (scalars=(y=(units="1", unit="1"),),)), ("precision", (scalars=(y=(units="1", dtype="float32"),),)),
                               ("\"category\"", (labels=(s=(role="group", category=["a"]),),)), ("\"on\"", (fields=(q=(units="1", on="cell"),),)),
                               ("not declared", (precision=(z="float32",),)), ("\"len\"", (arrays=(w=(units="1", length=2, len=2),),)))
            @test refused(() -> G.create(p; writer="t", parameters=(a="1",), given...), words) && !isfile(p)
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
            for (words, call) in (("Give reasons", () -> G.add_quantity!(study, "x", "1", [1, NaN, 3])), ("rows", () -> G.add_quantity!(study, "x", "1", [1.0, 2])),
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
end
