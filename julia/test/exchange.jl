# The gamut/2 exchange from Julia, on the core gamut/1 uses: each reader
# kept to its own format; a study written and read back in its exact shapes,
# element types and IDs; row and mesh labels in their dictionaries and code
# widths; keyed notes, quantity declarations, group links and
# correspondences kept through a reopen and a revision; moving and changing
# supports, their cells and packed fields read in the caller's row order; a
# model contract inspected without running anything; a request answered by
# the test and published, with and without a categorical input; and the
# refusals, which publish nothing. runtests.jl includes it.
using Test
using GamutFile
using GamutFile: GamutError

const X = GamutFile.Exchange
const BIG = Int64(2)^53 + 1                 # no Float64 holds it
const MARKING = "Example data for the design team"
const WEIGHTS = [1.5 -0.0 2.0; 0.0 2.5 -1.0]
const WALL = Float32[300 301 302; 303 304 305; 306 307 308]     # [row, station]

# The error a call raises, or nothing.
refusal(f) = try f(); nothing catch e; e end
# The rule a call is refused with ("" when it names none), or nothing when it succeeds.
rule(f) = (e = refusal(f); e === nothing ? nothing : (e::GamutError).rule)
published(notice) = isempty(notice) || startswith(notice, "published; ")

mktempdir() do tmp
    @testset "one core reads and writes both formats, each with its own reader" begin
        @test X.format() == "gamut/2"
        table, study = joinpath(tmp, "table.gamut"), joinpath(tmp, "study.nc")
        GamutFile.create(s -> GamutFile.add_run!(s, Dict("x" => 1.0)), table; writer="t",
                         parameters=Dict("x" => "1"))
        @test X.identify(table) == X.V1_DATA
        @test GamutFile.open(f -> f.row_count, table) == 1
        X.new_study() do s
            X.set_text!(s, "file_id", "study")
            X.set_revision!(s, 1)
            X.set_text!(s, "marking", MARKING)
            X.set_rows!(s, Int64[1])
            X.add_typed_quantity!(s, "x", "1", [1.0])
            @test published(X.create(s, study))
        end
        @test X.identify(study) == X.STUDY
        @test refusal(() -> GamutFile.open(study)) isa GamutError       # another major format version
        @test X.open_study(X.rows, study) == Int64[1]
    end

    @testset "a study keeps its shapes, element types and IDs" begin
        path = joinpath(tmp, "bench.nc")
        response = reshape(collect(1.0:24.0), 2, 3, 4)           # [row, probe, frequency]
        response[2, 1, 3] = NaN
        reasons = zeros(UInt8, 2, 3, 4)
        reasons[2, 1, 3] = X.WITHHELD
        drive = Float32[1.5 -0.5; 2.5 0.25]                      # [row, direction]
        X.new_study() do s
            X.set_text!(s, "file_id", "bench")
            X.set_revision!(s, 2; parent=1)
            X.set_text!(s, "marking", MARKING)
            X.set_notes!(s, Dict("probe" => "blue stripe", "serial" => BIG, "gain" => 0.125))
            e = refusal(() -> X.set_rows!(s, [7.0, 8.0]))
            @test e isa GamutError && occursin("Int64", e.message)
            X.set_rows!(s, Int64[BIG, 7])
            X.add_support!(s, "probes", "m", Int64[4, 8, 15], [0.0 0.0; 0.5 0.0; 0.0 1.0])
            X.add_coordinate_axis!(s, "frequency", "Hz", [10.0, 20.0, 40.0, 80.0])
            X.add_label_axis!(s, "direction", ["axial", "lateral"])
            add(values; codes=reasons) = X.add_typed_quantity!(s, "response", "mm", values;
                                                              support="probes", axes=["frequency"], reasons=codes)
            # Refused before the core reads a value.
            for (bad, why) in ((permutedims(response, (3, 2, 1)), "(2, 3, 4) required"),
                               (reshape(response, 2, 12), "(2, 3, 4) required"),
                               (Float16.(response), "Float64, Float32 or Int64"),
                               (Int32.(reshape(1:24, 2, 3, 4)), "Float64, Float32 or Int64"))
                e = refusal(() -> add(bad))
                @test e isa GamutError && isempty(e.rule) && occursin(why, e.message)
            end
            e = refusal(() -> add(response; codes=Int64.(reasons)))
            @test e isa GamutError && occursin("UInt8", e.message)
            e = refusal(() -> add(response; codes=permutedims(reasons, (3, 2, 1))))
            @test e isa GamutError && occursin("(2, 3, 4) required", e.message)
            # A NaN without its code is the core's to refuse.
            @test rule(() -> add(response; codes=nothing)) == "X8"
            @test isempty(X.names(s, X.QUANTITIES))
            add(response)
            X.add_typed_quantity!(s, "drive", "N", drive; axes=["direction"])
            X.add_typed_quantity!(s, "count", "1", Int64[BIG, -5])
            X.add_constant!(s, "area", "m2", 0.25)
            @test sort(X.names(s, X.QUANTITIES)) == ["area", "count", "drive", "response"]
            @test published(X.create(s, path))
            @test rule(() -> X.create(s, path)) !== nothing        # never replaced
        end

        @test X.identify(path) == X.STUDY
        X.open_study(path) do s
            ids = X.rows(s)
            @test ids == Int64[BIG, 7] && eltype(ids) == Int64
            @test X.revision(s) == (2, 1)
            @test X.text(s, "file_id") == "bench" && X.text(s, "marking") == MARKING
            @test X.text(s, "title") === nothing
            @test X.notes(s) == Dict("probe" => "blue stripe", "serial" => BIG, "gain" => 0.125)
            units, sites, points = X.support(s, "probes")
            @test units == "m" && sites == [4, 8, 15] && points == [0.0 0.0; 0.5 0.0; 0.0 1.0]
            @test X.axis(s, "frequency") == ("coordinates", "Hz", [10.0, 20.0, 40.0, 80.0])
            @test X.axis(s, "direction") == ("labels", "", ["axial", "lateral"])
            d = X.describe(s, "response")
            @test d.units == "mm" && d.support == "probes" &&
                  d.dimensions == [("row", "row", 2), ("sites", "probes", 3), ("axis", "frequency", 4)]
            values, codes = X.block(s, "response", ids)
            @test size(values) == (2, 3, 4) && eltype(values) == Float64
            @test isequal(values, response) && codes == reasons
            # The core picks each position in its own C-order layout: the value
            # there is the one given at [row, probe, frequency].
            for (r, p, k) in ((1, 3, 4), (2, 1, 2), (1, 2, 1), (2, 3, 1))
                v, _ = X.block(s, "response", ids[r:r]; spans=Dict("probes" => p:p, "frequency" => k:k))
                @test v == fill(response[r, p, k], 1, 1, 1)
            end
            v, c = X.block(s, "response", Int64[7]; spans=(probes=1:1, frequency=3:3))
            @test isnan(v[1]) && c == fill(X.WITHHELD, 1, 1, 1)
            # Rows in the caller's order; every dimension kept.
            v, _ = X.block(s, "response", Int64[7, BIG]; spans=Dict("frequency" => 2:3))
            @test size(v) == (2, 3, 2) && isequal(v, response[[2, 1], :, 2:3])
            for r in (2:5, 0:1)       # refused in the positions given, which count from 1
                e = refusal(() -> X.block(s, "response", ids; spans=(frequency=r,)))
                @test occursin("positions $r given, 1:4 are stored", e.message)
            end
            v, _ = X.block(s, "drive", Int64[7, BIG])
            @test v == drive[[2, 1], :] && eltype(v) == Float32
            v, _ = X.block(s, "count", ids)
            @test v == Int64[BIG, -5] && eltype(v) == Int64 && X.dtype(s, "count") == Int64
            @test X.constant(s, "area") === 0.25
            @test refusal(() -> X.constant(s, "count")) isa GamutError
            @test refusal(() -> X.set_text!(s, "title", "x")) isa GamutError     # read from a file
        end

        s = X.open_study(path)
        X.release(s)
        X.release(s)
        e = refusal(() -> X.rows(s))
        @test e isa GamutError && occursin("released", e.message)
        X.new_study() do s
            @test refusal(() -> X.set_text!(s, "title", "a\0b")) isa GamutError
            @test refusal(() -> X.declare_input!(s, "x", "design"; bounds=(0, 1))) isa GamutError
        end
    end

    @testset "row and mesh labels keep their dictionaries and code widths" begin
        path = joinpath(tmp, "labels.nc")
        X.new_study() do s
            X.set_text!(s, "file_id", "labels")
            X.set_revision!(s, 1)
            X.set_text!(s, "marking", MARKING)
            X.set_rows!(s, Int64[3, BIG, 9])
            X.add_support!(s, "face", "m", Int64[4, 8, 15, 16], [0.0 0.0; 1.0 0.0; 1.0 1.0; 0.0 1.0])
            X.set_cells!(s, "face", Int64[1, 2], UInt8[5, 5], Int64[0, 3, 6], Int64[4, 8, 15, 4, 15, 16])
            # Refused before the core reads a code.
            for (categories, codes, why) in (("slow/fast", Int32[0, 1, 0], "ordered vector or tuple"),
                                              (Set(["slow", "fast"]), Int32[0, 1, 0], "ordered vector or tuple"),
                                              (Dict("slow" => 0, "fast" => 1), Int32[0, 1, 0], "ordered vector or tuple"),
                                              (["slow", "fast"], Int16[0, 1, 0], "Int32 or Int64"),
                                              (["slow", "fast"], [0.0, 1.0, 0.0], "Int32 or Int64"),
                                              (["slow", "fast"], Int32[0 1 0], "Int32 or Int64"))
                e = refusal(() -> X.add_row_label!(s, "solver", "categorical", categories, codes))
                @test e isa GamutError && isempty(e.rule) && occursin(why, e.message)
            end
            # The dictionary and the codes have their own counts; the codes have one per row.
            @test rule(() -> X.add_row_label!(s, "solver", "categorical", ["slow", "fast", "unused"], Int32[0, 1])) == "X5"
            @test rule(() -> X.add_row_label!(s, "solver", "categorical", ["slow", "fast"], Int32[0, 2, 1])) == "X7"
            @test rule(() -> X.add_row_label!(s, "solver", "kind", ["slow"], Int32[0, 0, 0])) == "X2"
            @test_throws GamutError X.add_row_label!(s, "solver", "categorical", ["slow", missing], Int32[1, 0, 1])
            @test isempty(X.names(s, X.ROW_LABELS))
            X.add_row_label!(s, "solver", "categorical", ["slow", "fast", "missing"], Int32[1, 0, 1])
            X.add_row_label!(s, "fold", "split", ("test", "train"), Int64[0, 1, 1])
            e = refusal(() -> X.add_mesh_label!(s, "region", "face", "nodes", Int64[1, 2, 3, 4]))
            @test e isa GamutError && occursin("\"sites\" or \"cells\"", e.message)
            e = refusal(() -> X.add_mesh_label!(s, "zone", "face", "cells", Int32[0, 1]; categories=String[]))
            @test e isa GamutError && occursin("omit categories", e.message)
            e = refusal(() -> X.add_mesh_label!(s, "zone", "face", "cells", Int32[0, 1]; categories="inlet/wall"))
            @test e isa GamutError && occursin("ordered vector or tuple", e.message)
            @test rule(() -> X.add_mesh_label!(s, "region", "face", "sites", Int64[1, 2, 3])) == "X5"
            X.add_mesh_label!(s, "region", "face", "sites", Int64[-1, 7, 7, BIG])
            @test_throws GamutError X.add_mesh_label!(s, "zone", "face", "cells", Int32[1, 0]; categories=["inlet", missing])
            @test X.names(s, X.MESH_LABELS) == ["region"]
            X.add_mesh_label!(s, "zone", "face", "cells", Int32[1, 0]; categories=["inlet", "wall", "missing"])
            @test published(X.create(s, path))
        end

        X.open_study(path) do s
            @test X.names(s, X.ROW_LABELS) == ["solver", "fold"]
            role, categories, codes = X.row_label(s, "solver")
            @test role == "categorical" && categories == ["slow", "fast", "missing"]
            @test codes == Int32[1, 0, 1] && eltype(codes) == Int32
            fold = X.row_label(s, "fold")
            @test fold.role == "split" && fold.categories == ["test", "train"]
            @test fold.codes == Int64[0, 1, 1] && eltype(fold.codes) == Int64
            @test X.names(s, X.MESH_LABELS) == ["region", "zone"]
            region = X.mesh_label(s, "region")
            @test region.support == "face" && region.dimension == "sites" && region.categories === nothing
            @test region.codes == Int64[-1, 7, 7, BIG] && eltype(region.codes) == Int64
            zone = X.mesh_label(s, "zone")
            @test zone.dimension == "cells" && zone.categories == ["inlet", "wall", "missing"]
            @test zone.codes == Int32[1, 0] && eltype(zone.codes) == Int32
            @test refusal(() -> X.row_label(s, "region")) isa GamutError
        end
    end

    @testset "declarations are kept through publication and a revision" begin
        first_path, second_path = joinpath(tmp, "flow-1.nc"), joinpath(tmp, "flow-2.nc")
        # The base and its batch: the same declarations, the batch without an identity.
        function flow(rows; identity=true, bits=20)
            n = length(rows)
            s = X.new_study()
            if identity
                X.set_text!(s, "file_id", "flow")
                X.set_revision!(s, 1)
                X.set_notes!(s, Dict("operator" => "", "serial" => BIG, "gain" => 0.5))
            end
            X.set_text!(s, "marking", MARKING)
            X.set_rows!(s, rows)
            X.add_row_label!(s, "rig", "group", ["a", "b"], Int32[k % 2 for k in 1:n])
            X.add_support!(s, "inlet", "m", Int64[4, BIG], [0.0 0.0; 1.0 0.0])
            X.add_support!(s, "outlet", "m", Int64[6, BIG + 1], [0.0 1.0; 1.0 1.0])
            X.add_correspondence!(s, "across", "inlet", "outlet", Int64[BIG, 4], Int64[BIG + 1, 6])
            X.add_typed_quantity!(s, "time", "s", collect(1.0:n))
            X.declare_input!(s, "time", "time")
            X.set_run_group!(s, "time", "rig")
            X.add_typed_quantity!(s, "speed", "m/s", collect(2.0:n + 1))
            X.declare_input!(s, "speed", "condition")
            for (name, units) in (("lift", "N"), ("lift_q90", "N"), ("lift_dspeed", "N s m-1"))
                X.add_typed_quantity!(s, name, units, collect(10.0:n + 9))
            end
            X.set_round_bits!(s, "lift", bits)
            X.set_relation!(s, "lift_q90", "lift"; statistic="quantile", q=0.9, method="bootstrap")
            X.set_relation!(s, "lift_dspeed", "lift"; with_respect_to="speed")
            for (name, axis) in (("u_x", "x"), ("u_y", "y"))
                X.add_typed_quantity!(s, name, "m/s", fill(1.5, n, 2); support="inlet")
                X.set_component!(s, name, "velocity", axis)
            end
            X.set_generalisation_group!(s, "rig")
            return s
        end
        quantile = (of="lift", statistic="quantile", q=0.9, method="bootstrap", with_respect_to=nothing)
        function declared(s)
            notes = X.notes(s)
            @test notes == Dict("operator" => "", "serial" => BIG, "gain" => 0.5)
            @test notes["operator"] === "" && notes["serial"] === BIG
            @test X.round_bits(s, "lift") === Int64(20)
            @test X.relation(s, "lift_q90") == quantile
            @test X.describe(s, "lift_dspeed").units == "N s m-1"
            @test X.relation(s, "lift_dspeed") ==
                  (of="lift", statistic=nothing, q=nothing, method=nothing, with_respect_to="speed")
            @test X.component(s, "u_x") == (vector="velocity", axis="x")
            @test X.component(s, "u_y") == (vector="velocity", axis="y")
            @test X.run_group(s, "time") == "rig" && X.generalisation_group(s) == "rig"
            # What a quantity does not declare reads as nothing.
            @test X.round_bits(s, "lift_q90") === nothing && X.relation(s, "lift") === nothing
            @test X.component(s, "speed") === nothing && X.run_group(s, "speed") === nothing
            @test X.names(s, X.CORRESPONDENCES) == ["across"]
            c = X.correspondence(s, "across")
            # The pairs in the order given, neither side sorted, each ID exact.
            @test c == (from_support="inlet", to_support="outlet", from_sites=Int64[BIG, 4], to_sites=Int64[BIG + 1, 6])
            @test eltype(c.from_sites) == Int64 && eltype(c.to_sites) == Int64
        end

        s = flow(Int64[1, BIG])
        declared(s)
        # Each clears to nothing and is declared again.
        X.set_round_bits!(s, "lift", nothing)
        X.set_relation!(s, "lift_q90", nothing)
        X.set_component!(s, "u_y", nothing, nothing)
        X.set_run_group!(s, "time", nothing)
        X.set_generalisation_group!(s, nothing)
        @test X.round_bits(s, "lift") === nothing && X.relation(s, "lift_q90") === nothing
        @test X.component(s, "u_y") === nothing && X.run_group(s, "time") === nothing
        @test X.generalisation_group(s) === nothing
        X.set_round_bits!(s, "lift", 20)
        X.set_relation!(s, "lift_q90", "lift"; statistic="quantile", q=0.9, method="bootstrap")
        X.set_component!(s, "u_y", "velocity", "y")
        X.set_run_group!(s, "time", "rig")
        X.set_generalisation_group!(s, "rig")
        # Refused before the core reads anything.
        for (bad, why) in ((() -> X.set_round_bits!(s, "lift", 20.0), "integer within Int64"),
                           (() -> X.set_relation!(s, "lift_q90", "lift"; statistic="quantile", q=1), "Float64"),
                           (() -> X.set_component!(s, "u_x", :velocity, "x"), "text is required"),
                           (() -> X.set_run_group!(s, "time", "r\0g"), "NUL"),
                           (() -> X.add_correspondence!(s, "back", "outlet", "inlet", Int64[6], Int64[4, BIG]), "each pair"),
                           (() -> X.add_correspondence!(s, "back", "outlet", "inlet", Int32[6], Int32[4]), "Int64"),
                           (() -> X.add_correspondence!(s, "back", "outlet", "inlet", Float64[6], Float64[4]), "Int64"))
            e = refusal(bad)
            @test e isa GamutError && isempty(e.rule) && occursin(why, e.message)
        end
        # An empty part is given, never taken for nothing: the core refuses it.
        @test rule(() -> X.set_relation!(s, "lift_q90", "lift"; statistic="", q=0.9)) == "X2"
        @test rule(() -> X.set_component!(s, "u_x", "", "x")) == "X2"
        @test rule(() -> X.set_run_group!(s, "time", "")) == "X3"
        @test rule(() -> X.set_generalisation_group!(s, "")) == "X3"
        @test rule(() -> X.set_relation!(s, "lift_q90", "lift"; statistic="quantile", q=1.0)) == "X7"
        @test rule(() -> X.set_round_bits!(s, "lift", 52)) == "X2"
        @test rule(() -> X.set_round_bits!(s, "speed", 20)) == "X2"          # an input
        @test X.names(s, X.CORRESPONDENCES) == ["across"]
        declared(s)                                                            # each refusal changed nothing
        @test published(X.create(s, first_path))
        X.release(s)

        X.open_study(first_path) do base
            declared(base)
            batch = flow(Int64[3]; identity=false)
            @test rule(() -> X.create_revision(base, batch, 1, second_path)) == "R1"
            other = flow(Int64[3]; identity=false, bits=21)
            @test rule(() -> X.create_revision(base, other, 2, second_path)) == "R3"
            X.release(other)
            @test rule(() -> X.create_revision(base, batch, 2, first_path)) !== nothing     # occupied
            @test !isfile(second_path)
            appended, notice = X.create_revision(base, batch, 2, second_path)
            @test appended === Int64(1) && published(notice)
            @test rule(() -> X.create_revision(base, batch, 2, second_path)) !== nothing    # never replaced
            X.release(batch)
            e = refusal(() -> X.create_revision(base, batch, 3, joinpath(tmp, "flow-3.nc")))
            @test e isa GamutError && occursin("released", e.message)
        end
        @test X.open_study(X.revision, first_path) == (1, nothing)

        X.open_study(second_path) do r
            @test X.revision(r) == (2, 1) && X.text(r, "file_id") == "flow"
            @test X.rows(r) == Int64[1, BIG, 3]
            @test X.row_label(r, "rig").codes == Int32[1, 0, 1]
            @test X.block(r, "lift", X.rows(r)).values == [10.0, 11.0, 10.0]
            declared(r)
        end
    end

    @testset "moving and changing supports keep their geometry and packed row order" begin
        path = joinpath(tmp, "geometry.nc")
        # Moving: 2 instances, 4 sites, 3 coordinates, so any permutation shows.
        blade = [100.0 * k + 10.0 * j + d for k in 1:2, j in 1:4, d in 1:3]
        lift = Float32[1.0 1.25 1.5 1.75; 2.0 2.25 2.5 2.75; 3.0 3.25 3.5 3.75]     # [row, site]
        heat = [100.0 * r + 10.0 * c + b for r in 1:3, c in 1:2, b in 1:3]            # [row, cell, band]
        # Changing: instance 5 holds 2 sites, instance 12 holds 3; site IDs recur across them.
        # Rows 11 and BIG select instance 12, row 5 instance 5: 8 sampled sites, 5 sampled cells.
        front = [1.0 0.0; 2.0 0.0; 0.0 1.0; 0.0 2.0; 3.0 3.0]
        pressure = [10.0 * k + b for k in 1:8, b in 1:3]                              # [sample, band]
        pressure[7, 2] = NaN
        reasons = zeros(UInt8, 8, 3)
        reasons[7, 2] = X.FAILED
        shear = Int64[BIG -1; 2 3; 4 5; 6 7; 8 9]                                      # [cell sample, component]
        X.new_study() do s
            X.set_text!(s, "file_id", "geometry")
            X.set_revision!(s, 1)
            X.set_text!(s, "marking", MARKING)
            X.set_rows!(s, Int64[11, BIG, 5])
            X.add_row_label!(s, "shape", "group", ["c$k" for k in 0:12], Int32[12, 12, 5])
            X.add_coordinate_axis!(s, "band", "Hz", [1.0, 2.0, 4.0])
            X.add_label_axis!(s, "component", ["normal", "tangent"])
            moving(; points=blade, selectors=Int64[1, 0, 1], group=nothing) =
                X.add_moving_support!(s, "blade", "m", Int64[40, 7], Int64[9, 2, 30, 16], points, selectors; group)
            # Refused before the core reads a point.
            for (bad, why) in ((() -> moving(points=permutedims(blade, (2, 1, 3))), "(2, 4, dimensions) required"),
                               (() -> moving(points=permutedims(blade, (3, 2, 1))), "(2, 4, dimensions) required"),
                               (() -> moving(points=Float32.(blade)), "Float64 array"),
                               (() -> moving(points=blade[:, :, 1]), "Float64 array"),
                               (() -> moving(selectors=Int32[1, 0, 1]), "Int64"),
                               (() -> moving(group=:shape), "text is required"))
                e = refusal(bad)
                @test e isa GamutError && isempty(e.rule) && occursin(why, e.message)
            end
            @test rule(() -> moving(selectors=Int64[2, 0, 1])) ∉ (nothing, "")
            @test isempty(X.names(s, X.SUPPORTS))
            moving()
            X.set_cells!(s, "blade", Int64[3, 1], UInt8[5, 9], Int64[0, 3, 7], Int64[30, 9, 2, 9, 2, 30, 16])

            changing(; geometry=Int64[0, 2, 5], sites=Int64[0, 1, 1, 0, 4], points=front) =
                X.add_changing_support!(s, "front", "m", Int64[5, 12], geometry, sites, points, Int64[1, 1, 0];
                                        group="shape")
            for (bad, why) in ((() -> changing(points=permutedims(front)), "one row per site"),
                               (() -> changing(geometry=Int32[0, 2, 5]), "Int64"))
                e = refusal(bad)
                @test e isa GamutError && isempty(e.rule) && occursin(why, e.message)
            end
            @test rule(() -> changing(geometry=Int64[0, 2, 4])) == "X13"
            @test rule(() -> changing(sites=Int64[0, 1, 1, 0, 1])) == "X7"
            @test X.names(s, X.SUPPORTS) == ["blade"]
            changing()
            cells(; bounds=Int64[0, 1, 3], types=UInt8[3, 5, 3]) =
                X.set_changing_cells!(s, "front", bounds, Int64[7, 7, 2], types, Int64[0, 2, 5, 7],
                                      Int64[0, 1, 1, 0, 4, 4, 1])
            for (bad, why) in ((() -> cells(types=Int64[3, 5, 3]), "UInt8"),
                               (() -> cells(bounds=[0.0, 1.0, 3.0]), "Int64"))
                e = refusal(bad)
                @test e isa GamutError && isempty(e.rule) && occursin(why, e.message)
            end
            cells()

            X.add_typed_quantity!(s, "lift", "N", lift; support="blade")
            X.add_cell_quantity!(s, "heat", "K", heat, "blade"; axes=["band"])
            for (bad, why) in ((permutedims(pressure), "(8, 3) required"),
                               (reshape(pressure, 3, 8), "(8, 3) required"),
                               (pressure[1:5, :], "(8, 3) required"))
                e = refusal(() -> X.add_typed_quantity!(s, "pressure", "Pa", bad; support="front", axes=["band"],
                                                        reasons=nothing))
                @test e isa GamutError && isempty(e.rule) && occursin(why, e.message)
            end
            X.add_typed_quantity!(s, "pressure", "Pa", pressure; support="front", axes=["band"], reasons)
            e = refusal(() -> X.add_cell_quantity!(s, "shear", "Pa", permutedims(shear), "front"; axes=["component"]))
            @test e isa GamutError && isempty(e.rule) && occursin("(5, 2) required", e.message)
            X.add_cell_quantity!(s, "shear", "Pa", shear, "front"; axes=["component"])
            @test published(X.create(s, path))
        end

        X.open_study(path) do s
            @test X.support_info(s, "blade") ==
                  (kind="moving", units="m", instances=2, sites=4, samples=0, dimensions=3)
            @test X.support_info(s, "front") ==
                  (kind="changing", units="m", instances=2, sites=5, samples=8, dimensions=2)
            m = X.moving_support(s, "blade")
            @test m.units == "m" && m.instance_ids == [40, 7] && m.site_ids == [9, 2, 30, 16]
            @test size(m.points) == (2, 4, 3) && m.points == blade
            @test m.selectors == [1, 0, 1] && eltype(m.selectors) == Int64 && m.group === nothing
            @test X.cells(s, "blade") == (ids=Int64[3, 1], types=UInt8[5, 9], offsets=Int64[0, 3, 7],
                                          node_ids=Int64[30, 9, 2, 9, 2, 30, 16])
            @test refusal(() -> X.moving_support(s, "front")) isa GamutError
            @test refusal(() -> X.support(s, "front")) isa GamutError
            c = X.catalog(s, "front")
            @test c.units == "m" && c.instance_ids == [5, 12] && c.geometry == [0, 2, 5]
            @test c.site_ids == [0, 1, 1, 0, 4] && c.points == front
            @test X.support_group(s, "front") == "shape" && X.support_group(s, "blade") === nothing
            @test X.changing_cells(s, "front") == (instance_offsets=Int64[0, 1, 3], ids=Int64[7, 7, 2],
                                                   types=UInt8[3, 5, 3], offsets=Int64[0, 2, 5, 7],
                                                   node_ids=Int64[0, 1, 1, 0, 4, 4, 1])
            @test X.selection(s, "front", Int64[5, 11, BIG]) == (instance_ids=Int64[5, 12, 12],
                                                                 row_offsets=Int64[0, 2, 5, 8])

            # Moving fields read as fixed ones do, one value set per row.
            @test X.describe(s, "lift").dimensions == [("row", "row", 3), ("sites", "blade", 4)]
            v, _ = X.block(s, "lift", Int64[5, 11])
            @test v == lift[[3, 1], :] && eltype(v) == Float32
            v, _ = X.cell_block(s, "heat", "blade", Int64[BIG, 5]; spans=Dict("band" => 2:3))
            @test size(v) == (2, 2, 2) && v == heat[[2, 3], :, 2:3]

            # Packed node samples: whole rows in the caller's order, with the offsets of that read.
            d = X.describe(s, "pressure")
            @test d.support == "front" && d.dimensions == [("samples", "front", 8), ("axis", "band", 3)]
            b = X.changing_block(s, "pressure", "front", Int64[5, BIG])
            @test b.instance_ids == [5, 12] && b.row_offsets == [0, 2, 5]
            @test size(b.values) == (5, 3) && isequal(b.values, pressure[[7, 8, 4, 5, 6], :])
            @test b.reasons == reasons[[7, 8, 4, 5, 6], :]
            b = X.changing_block(s, "pressure", "front", Int64[BIG, 11])          # one instance, two rows
            @test b.instance_ids == [12, 12] && b.row_offsets == [0, 3, 6]
            @test b.values == pressure[[4, 5, 6, 1, 2, 3], :]
            b = X.changing_block(s, "pressure", "front", Int64[5]; spans=Dict("band" => 2:3))
            @test size(b.values) == (2, 2) && isequal(b.values, pressure[7:8, 2:3]) && b.row_offsets == [0, 2]
            @test b.reasons == reasons[7:8, 2:3]
            b = X.changing_block(s, "pressure", "front", Int64[])
            @test size(b.values) == (0, 3) && size(b.reasons) == (0, 3)
            @test isempty(b.instance_ids) && b.row_offsets == [0]

            # Packed cell samples carry their own offsets, not the sites'.
            @test [(r, e) for (r, _, e) in X.describe(s, "shear").dimensions] == [("cell_samples", 5), ("axis", 2)]
            b = X.changing_cell_block(s, "shear", "front", Int64[5, 11])
            @test b.instance_ids == [5, 12] && b.row_offsets == [0, 1, 3]
            @test X.selection(s, "front", Int64[5, 11]).row_offsets == [0, 2, 5]
            @test b.values == shear[[5, 1, 2], :] && eltype(b.values) == Int64 && all(iszero, b.reasons)
            b = X.changing_cell_block(s, "shear", "front", Int64[BIG]; spans=(component=2:2,))
            @test b.values == shear[3:4, 2:2] && b.row_offsets == [0, 2]

            # Each field is read by its own reader on the support it names.
            ids = X.rows(s)
            for read in (() -> X.block(s, "pressure", ids),
                         () -> X.changing_block(s, "pressure", "blade", ids),
                         () -> X.changing_block(s, "pressure", "front", ids; spans=Dict("front" => 1:2)),
                         () -> X.changing_block(s, "shear", "front", ids),
                         () -> X.cell_block(s, "shear", "front", ids),
                         () -> X.changing_cell_block(s, "pressure", "front", ids))
                @test refusal(read) isa GamutError
            end
            e = refusal(() -> X.changing_block(s, "pressure", "front", Float64.(ids)))
            @test e isa GamutError && occursin("Int64", e.message)
        end
    end

    model_path, query_path, result_path = (joinpath(tmp, n) for n in ("model.nc", "query.nc", "prediction.nc"))

    @testset "a contract is inspected without running anything" begin
        X.new_study() do layout
            X.set_text!(layout, "marking", MARKING)
            X.add_support!(layout, "outlet", "m", Int64[81, 14, 62], [0.0 0.0; 1.0 0.0; 2.0 0.0])
            X.add_index_axis!(layout, "station", 3)
            X.add_coordinate_axis!(layout, "band", "Hz", [10.0, 20.0, 40.0, 80.0])
            X.add_typed_quantity!(layout, "speed", "m/s", Float64[])
            X.declare_input!(layout, "speed", "condition"; bounds=(1.0, 50.0))
            X.add_typed_quantity!(layout, "wall", "K", zeros(Float32, 0, 3); axes=["station"])
            X.declare_input!(layout, "wall", "condition"; bounds=(280.0, 500.0))
            X.add_typed_quantity!(layout, "heat_flux", "W m-2", zeros(0, 3, 4); support="outlet", axes=["band"])
            X.add_typed_quantity!(layout, "cycles", "1", Int64[])
            X.add_constant!(layout, "diameter", "m", 0.05)
            cooling(results; numbers=Dict("calibration" => UInt8[0, 7, 128, 255], "weights" => WEIGHTS)) =
                X.Operation("cooling", "duct.table/1", ["wall", "speed"], results; numbers,
                            repr="a table in station order")
            both = ["heat_flux" => "flux", "cycles" => "n"]
            for inputs in ("xy", Set(["wall", "speed"]))
                @test_throws GamutError X.Operation("cooling", "duct.table/1", inputs, both)
            end
            @test_throws GamutError cooling([("heat_flux", "flux", "unused")])
            @test_throws GamutError cooling(both; numbers=[:scale => [1.0], :scale => [2.0]])
            @test_throws GamutError cooling(both; numbers=Dict(:scale => [1.0], "scale" => [2.0]))
            @test rule(() -> X.create_contract(layout, "duct-model", 2, [cooling(both[1:1])], model_path)) == "M6"
            # A "/" in a key would be read as a path, and one array lost to the other.
            slashed = Dict("dense/kernel" => [1.0], "dense" => [2.0])
            e = refusal(() -> X.create_contract(layout, "duct-model", 2, [cooling(both; numbers=slashed)], model_path))
            @test e isa GamutError && occursin("dense/kernel", e.message) && !ispath(model_path)
            e = refusal(() -> X.create_contract(layout, "duct-model", 2,
                                                [cooling(both; numbers=Dict("weights" => Float32.(WEIGHTS)))], model_path))
            @test e isa GamutError && occursin("nothing is converted", e.message)
            @test !isfile(model_path)
            all_kinds = Dict{String,Any}("none" => nothing, "yes" => true, "n" => -3, "x" => 0.1, "text" => "a\nb",
                                         "words" => ["mean", "std"], "raw" => UInt8[0, 255], "nine" => zeros(ntuple(_ -> 1, 9)),
                                         "deep" => Dict{String,Any}("flag" => [true, false], "void" => Dict{String,Any}()))
            kinds_path = joinpath(dirname(model_path), "kinds.nc")
            X.create_contract(layout, "duct-model", 2, [cooling(both; numbers=all_kinds)], kinds_path)
            c = X.open_contract(kinds_path)
            @test isequal(X.numbers(c, "cooling"), all_kinds)
            twice = Dict("fit" => Dict{Any,Any}(:scale => 1, "scale" => 2))
            e = refusal(() -> X.create_contract(layout, "duct-model", 2, [cooling(both; numbers=twice)], model_path))
            @test e isa GamutError && occursin("fit has the key \"scale\" twice", e.message)
            X.release(c)
            @test published(X.create_contract(layout, "duct-model", 2, [cooling(both)], model_path))
        end

        @test X.identify(model_path) == X.CONTRACT
        @test refusal(() -> X.open_study(model_path)) isa GamutError
        X.open_contract(model_path) do model
            @test X.identity(model) == ("duct-model", 2) && X.parent_revision(model) === nothing
            ops = X.operations(model)
            @test length(ops) == 1
            op = ops[1]
            @test op.name == "cooling" && op.type == "duct.table/1" && op.repr == "a table in station order"
            @test op.inputs == ["wall", "speed"]                      # the operation's order
            @test Set(op.results) == Set(["heat_flux" => "flux", "cycles" => "n"]) && op.numbers === nothing
            numbers = X.numbers(model, "cooling")
            @test numbers["calibration"] == UInt8[0, 7, 128, 255] && eltype(numbers["calibration"]) == UInt8
            @test numbers["weights"] == WEIGHTS && signbit(numbers["weights"][1, 2])
            @test refusal(() -> X.numbers(model, "heating")) isa GamutError
            layout = X.layout(model)
            @test X.row_count(layout) == 0 && X.text(layout, "marking") == MARKING
            @test X.dtype(layout, "wall") == Float32 && [d[3] for d in X.describe(layout, "wall").dimensions] == [0, 3]
            @test X.input(layout, "wall") == ("condition", (280.0, 500.0))
            @test X.input(layout, "heat_flux") === nothing
            @test X.support(layout, "outlet").site_ids == [81, 14, 62]
            @test X.constant(layout, "diameter") === 0.05
            copied = joinpath(tmp, "model-copy.nc")
            @test published(X.copy(model, copied))
            @test X.open_contract(X.identity, copied) == ("duct-model", 2)
            @test rule(() -> X.copy(model, copied)) !== nothing
        end
        # A view keeps its contract alive, and is refused once it is released.
        layout = X.layout(X.open_contract(model_path))
        GC.gc(); GC.gc()
        @test X.text(layout, "marking") == MARKING
        model = X.open_contract(model_path)
        layout = X.layout(model)
        X.release(model)
        e = refusal(() -> X.text(layout, "marking"))
        @test e isa GamutError && occursin("contract has been released", e.message)
    end

    @testset "a request is answered by the application" begin
        X.new_study() do q
            X.set_text!(q, "file_id", "duct-runs")
            X.set_revision!(q, 5)
            X.set_text!(q, "marking", MARKING)
            X.set_rows!(q, Int64[40, 41, BIG])
            X.add_index_axis!(q, "station", 3)
            X.add_typed_quantity!(q, "speed", "m/s", [2.0, NaN, 3.0]; reasons=UInt8[0, X.NOT_OBSERVED, 0])
            X.add_typed_quantity!(q, "wall", "K", WALL; axes=["station"])
            @test published(X.create(q, query_path))
        end
        model, query = X.open_contract(model_path), X.open_study(query_path)
        @test rule(() -> X.prepare_request(model, query, Int64[41], "duct-flux", 1)) == "P8"
        @test rule(() -> X.prepare_request(model, query, Int64[], "duct-flux", 1)) == "P3"
        @test rule(() -> X.prepare_request(model, query, Int64[40, 40], "duct-flux", 1)) == "P3"
        @test rule(() -> X.prepare_request(model, query, Int64[40], "duct-runs", 1)) == "P5"
        request = X.prepare_request(model, query, Int64[BIG, 40], "duct-flux", 1)
        for handle in (model, query, request, X.layout(model), X.inputs(request))
            @test_throws ArgumentError copy(handle)
            @test_throws ArgumentError deepcopy(handle)
        end
        # A snapshot: both sources are released before the reply.
        X.release(model)
        X.release(query)
        @test refusal(() -> X.rows(query)) isa GamutError
        @test X.rows(request) == Int64[BIG, 40]
        @test X.model(request) == ("duct-model", 2) && X.query(request) == ("duct-runs", 5)
        @test X.result(request) == ("duct-flux", 1)
        inputs = X.inputs(request)
        @test X.text(inputs, "file_id") === nothing && X.rows(inputs) == Int64[BIG, 40]
        @test X.block(inputs, "speed", X.rows(inputs)).values == [3.0, 2.0]
        wall = X.block(inputs, "wall", X.rows(inputs)).values
        @test wall == WALL[[3, 1], :] && eltype(wall) == Float32
        @test X.constant(inputs, "diameter") === 0.05
        @test refusal(() -> X.set_text!(inputs, "title", "x")) isa GamutError      # read-only
        expected = Dict(e.result => e for e in X.expected(request))
        flux_expected = expected["heat_flux"]
        @test flux_expected.units == "W m-2" && flux_expected.dtype == Float64
        @test flux_expected.dimensions == [("row", "row", 2), ("sites", "outlet", 3), ("axis", "band", 4)]
        @test size(flux_expected) == (2, 3, 4) && flux_expected.entities == [81, 14, 62]
        @test expected["cycles"].dtype == Int64 && expected["cycles"].entities === nothing &&
              size(expected["cycles"]) == (2,)

        flux = reshape(collect(0.5:0.5:12.0), 2, 3, 4)          # the application's numbers
        cycles = Int64[BIG, 4]
        flux_answer(; units="W m-2", dims=flux_expected.dimensions, entities=Int64[81, 14, 62],
                    values=flux, result="heat_flux") = X.Answer(result, units, dims, entities, values)
        count_answer = X.Answer("cycles", "1", [("row", "row", 2)], nothing, cycles)
        function refused(rows, answers)
            r = rule(() -> X.publish(request, rows, answers, result_path))
            @test !isfile(result_path)
            return r
        end
        order = X.rows(request)
        @test refused(Int64[40, BIG], [flux_answer(), count_answer]) == "P9"
        @test refused(order, [flux_answer()]) == "P9"
        @test refused(order, [flux_answer(units="W/m2"), count_answer]) == "P9"
        @test refused(order, [flux_answer(entities=Int64[62, 14, 81]), count_answer]) == "P9"
        @test refused(order, [flux_answer(values=Float32.(flux)), count_answer]) == "P9"
        bad = flux .+ 0.0
        bad[2, 3, 4] = Inf
        @test refused(order, [flux_answer(values=bad), count_answer]) == "P6"
        # Refused before the core reads a value.
        @test refused(order, [flux_answer(values=permutedims(flux, (3, 2, 1))), count_answer]) == ""
        @test refused(order, [flux_answer(), X.Answer("cycles", "1", [("row", "row", 2)], nothing, Int32[3, 4])]) == ""
        @test refused(order, [flux_answer(dims=[("row", "row", 2), ("site", "outlet", 3), ("axis", "band", 4)]),
                              count_answer]) == ""
        @test refused(order, [flux_answer(result="heat\0flux"), count_answer]) == ""
        @test refused(Float64.(order), [flux_answer(), count_answer]) == ""
        # Corrected, the same request publishes, once.
        X.set_text!(request, "source", "Duct solver 3")
        X.set_notes!(request, Dict("iterations" => 12))
        @test published(X.publish(request, order, [count_answer, flux_answer()], result_path))
        @test rule(() -> X.publish(request, order, [count_answer, flux_answer()], result_path)) !== nothing
        X.release(request)
        @test refusal(() -> X.rows(request)) isa GamutError
        e = refusal(() -> X.rows(inputs))
        @test e isa GamutError && occursin("request has been released", e.message)

        X.open_study(result_path) do p
            @test X.rows(p) == Int64[BIG, 40]
            @test X.text(p, "source") == "Duct solver 3" && X.notes(p) == Dict("iterations" => 12)
            @test X.is_result(p, "heat_flux")
            v, c = X.block(p, "heat_flux", X.rows(p))
            @test v == flux && all(iszero, c)
            v, _ = X.block(p, "heat_flux", Int64[40]; spans=Dict("outlet" => 3:3, "band" => 4:4))
            @test v == fill(flux[2, 3, 4], 1, 1, 1)
            v, _ = X.block(p, "cycles", X.rows(p))
            @test v == cycles && eltype(v) == Int64
            claim = X.attribution(p)
            @test claim.model == ("duct-model", 2) && claim.query == ("duct-runs", 5)
            @test [(o.name, o.type, o.inputs) for o in claim.operations] == [("cooling", "duct.table/1", ["wall", "speed"])]
            @test Set(claim.operations[1].results) == Set(["heat_flux" => "flux", "cycles" => "n"])
        end
        @test X.open_study(X.attribution, query_path) === nothing
    end

    @testset "a categorical input is carried by its contract and request" begin
        coated_model, coated_runs, coated_drag = (joinpath(tmp, n) for n in ("coated-model.nc", "coated-runs.nc",
                                                                             "coated-drag.nc"))
        coatings = ["white", "grey", "black"]
        X.new_study() do layout
            X.set_text!(layout, "marking", MARKING)
            X.add_typed_quantity!(layout, "speed", "m/s", Float64[])
            X.declare_input!(layout, "speed", "condition"; bounds=(1.0, 50.0))
            X.add_row_label!(layout, "coating", "categorical", coatings, Int32[])
            X.add_typed_quantity!(layout, "drag", "N", Float64[])
            fit = X.Operation("fit", "drag.table/1", ["coating", "speed"], ["drag" => "mean"])
            @test published(X.create_contract(layout, "coated-model", 1, [fit], coated_model))
        end
        function runs(categories, codes)
            q = X.new_study()
            X.set_text!(q, "file_id", "coated-runs")
            X.set_revision!(q, 1)
            X.set_text!(q, "marking", MARKING)
            X.set_rows!(q, Int64[5, 6, 7])
            X.add_typed_quantity!(q, "speed", "m/s", [2.0, 3.0, 4.0])
            X.add_row_label!(q, "coating", "categorical", categories, codes)
            return q
        end
        q = runs(coatings, Int32[2, 0, 1])
        @test published(X.create(q, coated_runs))
        X.release(q)

        model = X.open_contract(coated_model)
        @test X.operations(model)[1].inputs == ["coating", "speed"]
        label = X.row_label(X.layout(model), "coating")
        @test label.role == "categorical" && label.categories == coatings
        @test isempty(label.codes) && eltype(label.codes) == Int32
        # The query's dictionary begins as the contract's does, in order and width; nothing is realigned.
        for (categories, codes) in ((reverse(coatings), Int32[0, 2, 1]),
                                    ([coatings; "bare"], Int32[0, 1, 3]),
                                    (coatings, Int64[2, 0, 1]))
            other = runs(categories, codes)
            @test rule(() -> X.prepare_request(model, other, Int64[7, 5], "coated-drag", 1)) == "P2"
            X.release(other)
        end
        request = X.open_study(query -> X.prepare_request(model, query, Int64[7, 5], "coated-drag", 1), coated_runs)
        X.release(model)

        inputs = X.inputs(request)
        @test X.rows(inputs) == Int64[7, 5] && X.names(inputs, X.ROW_LABELS) == ["coating"]
        label = X.row_label(inputs, "coating")
        @test label.role == "categorical" && label.categories == coatings        # the unused entry kept
        @test label.codes == Int32[1, 2] && eltype(label.codes) == Int32          # rows 7 and 5, in that order
        speed = X.block(inputs, "speed", X.rows(inputs)).values
        drag = Float64[10 * c + v for (c, v) in zip(label.codes, speed)]      # the application's numbers
        @test published(X.publish(request, X.rows(request),
                                  [X.Answer("drag", "N", [("row", "row", 2)], nothing, drag)], coated_drag))
        X.release(request)
        e = refusal(() -> X.row_label(inputs, "coating"))
        @test e isa GamutError && occursin("request has been released", e.message)

        X.open_study(coated_drag) do p
            @test X.rows(p) == Int64[7, 5]
            @test X.block(p, "drag", X.rows(p)).values == [14.0, 22.0]
            @test X.attribution(p).operations[1].inputs == ["coating", "speed"]
        end
    end

    @testset "what version 3.1 adds" begin
        file(name) = joinpath(tmp, name)
        path = file("parts.gamut")
        meshes = [(Int64[7, 8, 9], [0.0 0.0; 1.0 0.0; 0.0 1.0], (Int64[4], UInt8[5], Int64[0, 3], Int64[7, 8, 9])),
                  (Int64[7, 1], [5.0 5.0; 6.0 6.0], nothing)]
        s = X.new_study(path; compression=1)
        X.set_text!(s, "file_id", "parts")
        X.set_revision!(s, 1)
        X.set_rows!(s, Int64[5, 9])
        X.add_row_label!(s, "status", "status", ["converged", "gestoppt, k-ω SST"], Int32[0, 1])
        X.add_typed_quantity!(s, "lift_to_drag", "1", [10.0, 12.0])
        X.set_display_name!(s, "lift_to_drag", "L/D")
        @test X.display_name(s, "lift_to_drag") == "L/D" && X.display_name(s, "status") === nothing
        X.set_description!(s, "lift_to_drag", "trimmed\nα positive nose up")
        @test X.description(s, "lift_to_drag") == "trimmed\nα positive nose up" && X.description(s, "status") === nothing
        supply(counts) = X.add_changing_support_in_parts!(s, "mesh", "m", Int64[20, 30], counts, meshes, Int64[1, 0];
                                                          dimensions=2, cell_counts=Int64[1, 0], node_id_count=3)
        @test rule(() -> supply(Int64[3, 3])) == "X13" && isempty(X.names(s, X.SUPPORTS))
        supply(Int64[3, 2])
        X.add_moving_support_in_parts!(s, "wing", "m", Int64[0, 1], Int64[3, 4], ([0.5; 1.5 + k;;] for k in 0:1),
                                       Int64[0, 1]; dimensions=1)
        # Two samples, then three with one missing.
        X.add_quantity_in_parts!(s, "p", "Pa", Float32,
                                 [Float32[0, 1], (Float32[2, NaN, 4], UInt8[0, X.FAILED, 0])]; support="mesh")
        # A matrix the other way round is refused, never read as other runs.
        for wrong in (zeros(2, 3), zeros(1, 2, 2))
            @test rule(() -> X.add_quantity_in_parts!(s, "q", "Pa", Float64, [wrong]; support="wing")) == ""
        end
        @test rule(() -> X.add_quantity_in_parts!(s, "q", "Pa", Float64, [[0.0], [1.0 10.0], [11.0]]; support="wing")) == ""
        whole = [0.0 1.0; 10.0 11.0]
        for parts in ([whole], [whole[1, :], whole[2:2, :]], [vec(permutedims(whole))])
            name = "q$(length(X.names(s, X.QUANTITIES)))"
            X.add_quantity_in_parts!(s, name, "Pa", Float64, parts; support="wing")
            @test X.block(s, name, X.rows(s)).values == whole
        end
        @test published(X.create(s, path))
        X.release(s)

        @test X.open_study(X.checked, path; check="all")
        s = X.open_study(path)
        @test !X.checked(s) && X.text(s, "format_version") == "3.1"
        g = X.geometry(s, "mesh"; row=9)
        @test g.instance == 20 && g.site_ids == [7, 8, 9] && g.points == meshes[1][2]
        @test g.cells.offsets == [0, 3] && g.cells.node_ids == [7, 8, 9]
        @test X.geometry(s, "mesh"; instance=30).points == meshes[2][2]
        @test X.geometry(s, "wing"; instance=1).points == [0.5; 2.5;;] && X.geometry(s, "wing"; row=5).cells === nothing
        @test rule(() -> X.geometry(s, "mesh"; instance=1)) == "X13" && rule(() -> X.geometry(s, "mesh")) == ""
        @test X.changing_block(s, "p", "mesh", Int64[9]).reasons == [0, X.FAILED, 0]
        @test X.row_label(s, "status").categories[2] == "gestoppt, k-ω SST"
        X.validate(s)
        @test X.checked(s)

        late = X.new_study()
        X.set_text!(late, "computed_from_version_id", X.text(s, "version_id"))
        X.set_rows!(late, Int64[9])
        X.add_changing_support!(late, "mesh", "m", Int64[20], Int64[0, 3], Int64[7, 8, 9], meshes[1][2], Int64[0])
        X.set_changing_cells!(late, "mesh", Int64[0, 1], meshes[1][3]...)
        X.add_typed_quantity!(late, "p", "Pa", Float32[2, 33, 4]; support="mesh")
        X.add_typed_quantity!(late, "drag", "N", [0.5])
        second = file("second.gamut")
        @test rule(() -> X.add_results(s, late, 2, second)) == "R5"
        out = X.add_results(s, late, 2, second; missing=X.NOT_OBSERVED, status=Dict(Int64(9) => "converged"))
        @test (out.values, out.repeated, out.compared, out.status) == (2, 2, 0, Dict(9 => "converged"))
        X.release(late)
        X.open_study(second) do two
            @test X.changing_block(two, "p", "mesh", Int64[9]).values == Float32[2, 33, 4]
            @test X.block(two, "drag", Int64[5, 9]).reasons == [X.NOT_OBSERVED, 0]
            @test X.text(two, "ancestor_version_ids") == X.text(s, "version_id")
        end
        X.release(s)

        X.new_study() do p
            X.set_rows!(p, Int64[1])
            X.add_typed_quantity!(p, "p", "Pa", [1.5])
            X.create(p, file("old.gamut"); for_reader="3.0")
            @test rule(() -> X.create(p, file("x.gamut"); compression=10)) == ""
        end
        @test X.open_study(p -> X.text(p, "format_version"), file("old.gamut")) == "3.0"
        @test published(X.repack(file("old.gamut"), file("new.gamut")))
        @test X.open_study(p -> X.block(p, "p", Int64[1]).values, file("new.gamut")) == [1.5]
        @test rule(() -> X.repack(file("old.gamut"), file("y.gamut"); complete=["nothing"])) == ""

        X.new_study() do layout
            X.add_constant!(layout, "area", "m2", 2.0)
            X.add_typed_quantity!(layout, "mach", "1", Float64[])
            X.declare_input!(layout, "mach", "condition"; bounds=(0.0, 1.0))
            X.add_typed_quantity!(layout, "cl", "1", Float64[])
            X.create_contract(layout, "area-model", 1, [X.Operation("m", "example/1", ["mach"], ["cl" => "y"])],
                              file("area.gamut"))
        end
        X.new_study() do query
            X.set_text!(query, "file_id", "query")
            X.set_revision!(query, 1)
            X.set_rows!(query, Int64[1])
            X.add_constant!(query, "area", "m2", 3.0)
            X.add_typed_quantity!(query, "mach", "1", [0.5])
            X.open_contract(file("area.gamut")) do m
                @test rule(() -> X.prepare_request(m, query, Int64[1], "answer", 1)) == "P2"
                X.prepare_request(m, query, Int64[1], "answer", 1; model_values=true) do request
                    @test length(X.remarks(request)) == 1 && occursin("3 m2", X.remarks(request)[1])
                end
            end
        end
    end
end

@testset "a support whose positions are fields" begin
    mktempdir() do folder
        flat = [0.0 0.0; 1.0 0.0; 0.0 1.0]
        y = [0.0 0.5 1.0; 0.0 0.25 1.0]
        path = joinpath(folder, "shapes.gamut")
        X.new_study() do s
            X.set_rows!(s, Int64[5, 9])
            X.add_position_field_support!(s, "wing", "m", Int64[7, 8, 9], "position"; reference=flat)
            X.set_cells!(s, "wing", Int64[4], UInt8[5], Int64[0, 3], Int64[7, 8, 9])
            for (name, axis, values) in (("x_wing", "x", [0.0 1.0 0.0; 0.0 2.0 0.0]), ("y_wing", "y", y))
                X.add_typed_quantity!(s, name, "m", values; support="wing")
                X.set_component!(s, name, "position", axis)
            end
            X.add_typed_quantity!(s, "y_std", "m", y ./ 10; support="wing")
            X.set_relation!(s, "y_std", "y_wing"; statistic="std")
            X.create(s, path)
        end
        X.open_study(path) do s
            @test X.support_info(s, "wing").kind == "position_fields"
            p = X.position_field_support(s, "wing")
            @test (p.units, p.dimensions, p.vector, p.site_ids, p.reference) == ("m", 2, "position", [7, 8, 9], flat)
            g = X.geometry(s, "wing"; row=9)
            @test g.instance === nothing && g.site_ids == [7, 8, 9] && g.points == [0.0 0.0; 2.0 0.25; 0.0 1.0]
            @test g.cells.node_ids == [7, 8, 9]
            @test refusal(() -> X.support(s, "wing")) isa GamutError
            @test refusal(() -> X.geometry(s, "wing")) isa GamutError
            @test refusal(() -> X.geometry(s, "wing"; instance=0)) isa GamutError
        end
        X.new_study() do s
            X.set_rows!(s, Int64[1])
            @test refusal(() -> X.add_position_field_support!(s, "wing", "m", Int64[7], "position")) isa GamutError
            X.add_position_field_support!(s, "wing", "m", Int64[7], "position"; dimensions=3)
            @test X.position_field_support(s, "wing").reference === nothing
            @test rule(() -> X.geometry(s, "wing"; row=1)) == "X3"
            @test rule(() -> X.create(s, joinpath(folder, "no.gamut"))) == "X3"
        end
    end
end

@testset "a short way to a first study" begin
    mktempdir() do folder
        wing = (units="m", points=[0.0 0.0; 1.0 0.0; 0.0 1.0], cells=([5], [0, 3], [0, 1, 2]))
        declared(; inputs=(angle="degree", mach=(units="1", role="condition", lower=0, upper=1)),
                 results=(cl="1", pressure=(units="Pa", support="wing", at="cell"), heat=(units="W m-2", support="wing")),
                 supports=(wing=wing,)) = X.new_runs(; inputs, results, supports)
        runs = declared()
        heat = Float32[1, 2, 3]
        good = (angle=1, mach=0.5, cl=0.11, pressure=[4.0], heat=heat)
        @test X.add_run!(runs, good) == 0
        heat .+= 1   # the run keeps what it was given
        @test X.add_run!(runs, Dict("angle" => 2.0, "mach" => 0.6, "cl" => "failed",
                                    "pressure" => "not observed", "heat" => heat)) == 1
        path = joinpath(folder, "a.gamut")
        X.create(runs, path)
        X.open_study(path) do s
            X.validate(s)
            rows = X.rows(s)
            @test rows == [0, 1] && X.block(s, "angle", rows).values == [1.0, 2.0]
            cl = X.block(s, "cl", rows)
            @test cl.values[1] == 0.11 && cl.reasons == [0, X.FAILED]
            pressure = X.cell_block(s, "pressure", "wing", rows)
            @test pressure.values[1, 1] == 4.0 && pressure.reasons == [0; X.NOT_OBSERVED;;]
            @test X.block(s, "heat", rows).values == Float32[1 2 3; 2 3 4]
            @test eltype(X.block(s, "heat", rows).values) == Float32
            @test X.input(s, "mach") == ("condition", (0.0, 1.0)) && X.input(s, "angle") == ("design", nothing)
            @test X.is_result(s, "cl") && X.is_result(s, "heat") && !X.is_result(s, "mach")
            @test X.geometry(s, "wing").points == wing.points && X.cells(s, "wing").node_ids == [0, 1, 2]
        end
        @test X.study(X.row_count, runs) == 2
        more = X.new_runs(inputs=(angle="degree",), results=(cl="1",), first_row=5)
        @test X.add_run!(more, (angle=1, cl=2)) == 5 && X.study(X.rows, more) == [5]
        typed = X.new_runs(inputs=(angle="degree",), results=(cl=(units="1", dtype=Float32),))
        X.add_run!(typed, (angle=1, cl="failed"))
        @test X.study(s -> X.dtype(s, "cl"), typed) == Float32
        X.add_run!(typed, (angle=2, cl=0.1))
        @test X.study(s -> X.block(s, "cl", [1]).values, typed) == [0.1f0]
        @test occursin("too large", refusal(() -> X.add_run!(typed, (angle=1, cl=1e39))).message)
        @test refusal(() -> X.new_runs(inputs=(a="1",), results=(cl=(units="1", dtype=Int64),))) isa GamutError
        for (change, why) in ((:cl => nothing, "numbers are needed"), (:cl => "broken", "one of the reasons"),
                              (:cl => NaN, "NaN or infinity"), (:cl => true, "numbers are needed"),
                              (:cl => [1.0], "one number is needed"), (:cl => 2^60, "may not fit Float64"),
                              (:angle => "failed", "never missing"), (:heat => [1.0, 2.0], "a vector of 3 numbers"),
                              (:heat => [2^53 + 1, 0, 0], "may not fit Float64"), (:heat => Any[true, 0.5, 1], "Bool"),
                              (:heat => [1.0, missing, 2.0], "missing value"), (:drag => 1.0, "not declared"))
            e = refusal(() -> X.add_run!(runs, merge(good, NamedTuple((change,)))))
            @test e isa GamutError && occursin(why, e.message)
        end
        for name in keys(good)
            e = refusal(() -> X.add_run!(runs, Base.structdiff(good, NamedTuple{(name,)}((0,)))))
            @test e isa GamutError && occursin("$name is missing", e.message)
        end
        e = refusal(() -> X.add_run!(runs, merge(Dict{Any,Any}(pairs(good)), Dict("cl" => "failed"))))
        @test e isa GamutError && occursin("given twice", e.message)
        @test X.study(X.row_count, runs) == 2
        for (given, why) in (((supports=(wing=merge(wing, (cells=([5], [0, 3], Bool[0, 1, 1]),)),),), "whole numbers"),
                             ((results=Dict("cl" => "1", :cl => "m"),), "given twice"),
                             ((results=(cl=(unit="1",),),), "unit is none of"), ((results=(angle="1",),), "both an input"),
                             ((results=(p=(units="Pa", support="tail"),),), "none of the supports"),
                             ((results=(p=(units="Pa", at="cell"),),), "needs a support"),
                             ((inputs=(a=(units="1", role=nothing),),), "the role is"),
                             ((inputs=(a=(units="1", lower=0),),), "both lower and upper"),
                             ((inputs=(a=(units="1", role="speed"),),), "role"),
                             ((supports=(wing=(units="m", points=[0.0, 1.0]),),), "sites × dimensions"),
                             ((supports=(wing=merge(wing, (cells=([5], [0, 3], [1, 2, 3]),)),),), "3"))
            e = refusal(() -> declared(; given...))
            @test e isa GamutError && occursin(why, e.message)
        end
    end
end
