# Frames and reference values in gamut/2: the cases that they are for, written run by run and read
# back; what is refused, in the words of the core; a column at a time; a mesh that comes from another
# study; and the calls of GamutFile.Exchange. runtests.jl includes it after shared.jl, whose refused
# it uses.
using LinearAlgebra: cross, dot

const XYZ = ["x", "y", "z"]
const MADE = (area="sref", dynamic_pressure="q")
const SET = (units="1", role="design")
const ANGLE = (units="degree", role="design")
const WIND = (units="Pa", role="condition")
in_axes(frame, units; more...) = (; units, vector=XYZ, frame, more...)
corners(points) = G.Mesh(points, ([5], [1, 4], [1, 2, 3]))
"""The axes of a frame turned about y of its parent, x aft and z up."""
nose_up(angle) = [cos(angle), 0.0, -sin(angle)], [sin(angle), 0.0, cos(angle)]
wind_axes(alpha) = [cosd(alpha), 0.0, sind(alpha)], [-sind(alpha), 0.0, cosd(alpha)]

# --- the cases, a file each ---

function one_force(path)
    G.create(path; format="gamut/2", frames=(body="x aft, y to starboard, z up",), inputs=(alpha=ANGLE,),
             results=(force=in_axes("body", "N"),)) do s
        G.add_run!(s, (alpha=4.0, force=[40.0, 0.0, 2800.0]))
        G.add_run!(s, (alpha=6.0, force="failed"))
    end
end

function wind_tunnel(path)
    G.create(path; format="gamut/2", frames=Dict(:model => Dict(:description => "x forward, y to starboard, z down")),
             inputs=(alpha=ANGLE, q=WIND),
             constants=(sref=(0.3, "m2"), cref=(0.2, "m"), balance=in_axes("model", "m"; value=[-0.5, 0, 0])),
             results=(cn=(units="1", component="-z", frame="model", reference_values=MADE),
                      pitching=(units="1", component=:y, frame=:model, reference_values=(MADE..., length=:cref, moment_center="balance")))) do s
        G.add_run!(s, (alpha=4.0, q=900.0, cn=0.3, pitching=-0.02))
    end
end

function turning_wind(path; more...)
    one(component) = (; units="1", component, frame="wind", reference_values=MADE)
    G.create(path; format="gamut/2",
             frames=(body="x aft, y to starboard, z up",
                     wind=(parent="body", origin="same", axes=(x="drag_direction", z="lift_direction"))),
             inputs=(alpha=ANGLE, q=WIND), constants=(sref=(12.5, "m2"),),
             results=(force=in_axes("body", "N"), cd=one("x"), cl=one("z")), more...) do s
        for alpha in (0.0, 4.0, 8.0)
            drag, lift = wind_axes(alpha)
            force = [12.0, 3.0, 150.0]
            G.add_run!(s, (; alpha, q=500.0, force, cd=dot(force, drag) / 6250, cl=dot(force, lift) / 6250,
                           drag_direction=drag, lift_direction=lift))
        end
    end
end

function falling_store(path)
    skin = corners([0.0 0 0; 2 0 0; 1 0.2 0])
    G.create(path; format="gamut/2",
             frames=(aircraft="x aft", store=(parent="aircraft", origin="store_position", axes=(x="store_x", y="same", z="store_z"))),
             inputs=(time=(units="s", role="time"),), meshes=(skin=(units="m", frame="store"),),
             results=(store_position=in_axes("aircraft", "m"), pressure=(units="Pa", at="node"))) do s
        for time in (0.0, 0.1)
            x, z = nose_up(0.3 * time)
            G.add_run!(s, (; time, store_position=[5, 2, -1 - 4.9 * time^2], store_x=x, store_z=z, pressure=ones(3)); mesh=skin)
        end
    end
end

function hinged_elevator(path)
    G.create(path; format="gamut/2",
             frames=(body="x aft, y to starboard, z up",
                     elevator=(parent="body", origin=([6.0, 0, 0.5], "m"), axes=(x="chord", y="same")),
                     fin=(parent="body", origin=(value=(1, 2, 3), units="m"), axes=Dict("x" => [1, 0, 0], "y" => (0, 0, 1), "z" => Float32[0, -1, 0]))),
             inputs=(deflection=ANGLE,),
             results=(hinge_moment=(units="N m", component="y", frame="elevator", reference_values=(moment_center="elevator_origin",)),)) do s
        for d in (-10, 0, 10)
            G.add_run!(s, (deflection=d, chord=nose_up(deg2rad(d))[1], hinge_moment=-3.0d))
        end
    end
end

function turning_blade(path)
    along = ("r", "theta", "x")
    G.create(path; format="gamut/2",
             frames=(casing=(cylindrical_axis="x",),
                     rotor=(parent="casing", origin="same", cylindrical_axis="x", axes=(x="same", y="rotor_y", z="rotor_z"))),
             inputs=(time=(units="s", role="time"),), meshes=(blade=(units="m", frame="rotor"),),
             results=(w=(units="m/s", at="node", vector=along, frame="rotor"),)) do s
        for time in (0.0, 0.001)
            a = 800time
            G.add_run!(s, (; time, rotor_y=[0, cos(a), sin(a)], rotor_z=[0, -sin(a), cos(a)], w=reshape(1.0:9, 3, 3));
                       mesh=corners([0 0.5 0; 0 0 0.6; 0.1 0.7 0]))
        end
    end
end

function two_coordinates(path)
    field(mesh, vector; more...) = (; units="m/s", mesh, at="node", vector, more...)
    G.create(path; format="gamut/2", frames=(duct=(cylindrical_axis="x",), body="x aft, y to starboard, z up"), inputs=(mach=SET,),
             meshes=(wall=(units="m", frame="duct", coordinates=("r", "x")),
                     section=(units="m", frame="body", coordinates=["x", "z"], varies="points")),
             results=(u=field("wall", ["r", "theta", "x"]; frame="duct"), v=field("wall", ["r", "x"]),
                      minus=field("section", ["x", "-z"]; frame="body"),
                      lone=(units="Pa", mesh="section", at="node", component="x", frame="body"))) do s
        G.add_run!(s, (mach=0.3, u=reshape(0.0:8, 3, 3), v=reshape(0.0:5, 3, 2), minus=reshape(0.0:5, 3, 2), lone=ones(3));
                   meshes=(wall=corners([0 1; 1 1; 1 2]), section=corners([0 0; 1 0; 0.3 0.1])))
    end
end

mktempdir() do folder
    file(name) = joinpath(folder, name)

    @testset "a force, a coefficient and a fixed vector" begin
        one_force(file("force"))
        G.open(file("force")) do s
            @test G.names(s, "frames") == ["body"] && G.names(s, "vectors") == ["force"]
            @test values(s, "force"; rows=1) == [40, 0, 2800] && G.reasons(s, "force"; rows=2) == fill("failed", 3)
            force, body = G.describe(s, "force"), G.describe(s, "body")
            @test (force.frame, force.component, force.directions, force.reference_values) == ("body", nothing, XYZ, nothing)
            @test Dict(body) == Dict("name" => "body", "description" => "x aft, y to starboard, z up")
            @test body.parent === body.origin === body.axes === body.cylindrical_axis === nothing
            @test occursin("along x, y, z of body", sprint(print, s))
            @test refused(() -> values(s, "body"), "is a frame, which has directions and no values")
        end
        wind_tunnel(file("tunnel"))
        G.open(file("tunnel")) do s
            cn, pitching = G.describe(s, "cn"), G.describe(s, "pitching")
            @test cn.component == "-z" && cn.vector === nothing && cn.reference_values == Dict("area" => "sref", "dynamic_pressure" => "q")
            @test pitching.reference_values["length"] == "cref" && values(s, pitching.reference_values["moment_center"]) == [-0.5, 0, 0]
            @test G.names(s, "vectors") == ["balance"] && G.describe(s, "balance").frame == "model"
        end
        # A constant keeps its type, and reference values need no frame.
        G.create(file("typed"); format="gamut/2", inputs=(a=SET,), frames=(b="",), constants=(
                     k=in_axes("b", "m"; value=Float32[0.1, 2, 3]), n=in_axes("b", "1"; value=[2^53 + 1, 2, 3], dtype=Int64), sref=(12.5, "m2")),
                 results=(cl=(units="1", reference_values=Dict(:area => :sref)),)) do s
            G.add_run!(s, (a=1.0, cl=0.4))
        end
        G.open(file("typed")) do s
            @test values(s, "k") == Float32[0.1, 2, 3] && G.describe(s, "k").dtype == "float32"
            @test values(s, "n") == [2^53 + 1, 2, 3] && G.describe(s, "cl").reference_values == Dict("area" => "sref")
        end
    end

    @testset "axes that turn, move, stay or are about a third" begin
        turning_wind(file("wind"))
        G.open(file("wind")) do s
            wind = G.describe(s, "wind")
            @test (wind.parent, wind.origin, wind.axes) == ("body", "same", Dict("x" => "drag_direction", "z" => "lift_direction"))
            @test G.names(s, "other") == ["$(v)_$c" for v in ("drag_direction", "lift_direction") for c in XYZ]
            made = G.describe(s, "cl").reference_values
            lift = sum(values(s, "force") .* values(s, wind.axes["z"]); dims=2)[:, 1]
            @test lift ./ (values(s, made["area"]) .* values(s, made["dynamic_pressure"])) ≈ values(s, "cl")
        end
        falling_store(file("store"))
        G.open(file("store")) do s
            mesh, held = G.mesh(s; row=2), G.describe(s, "skin")
            @test held.frame == mesh.frame == copy(mesh).frame == "store" && held.coordinates == mesh.coordinates == XYZ
            @test occursin("in m, x, y, z of store", sprint(print, mesh)) && !(:from in propertynames(mesh))
            x, z = nose_up(0.03)
            @test values(s, "store_x"; rows=2) == x && values(s, "store_z"; rows=2) == z && values(s, "store_position"; rows=2) ≈ [5, 2, -1.049]
        end
        hinged_elevator(file("elevator"))
        G.open(file("elevator")) do s
            @test values(s, "elevator_origin") == [6, 0, 0.5] && G.describe(s, "elevator_origin").units == "m"
            @test values(s, "fin_y_axis") == [0, 0, 1] && values(s, "fin_z_axis") == [0, -1, 0] && values(s, "fin_origin") == 1:3
            @test G.describe(s, "elevator").axes == Dict("x" => "chord", "y" => "same")
        end
        turning_blade(file("blade"))
        G.open(file("blade")) do s
            @test G.describe(s, "w").directions == ["r", "theta", "x"] && G.describe(s, "w").components == ["w_r", "w_theta", "w_x"]
            @test values(s, "w"; rows=2) == reshape(1:9, 3, 3) && G.describe(s, "rotor").cylindrical_axis == "x"
        end
        two_coordinates(file("two"))
        G.open(file("two")) do s
            @test G.describe(s, "wall").coordinates == ["r", "x"] && G.mesh(s, "section"; row=1).coordinates == ["x", "z"]
            @test G.describe(s, "v").frame == "duct" && G.describe(s, "minus").directions == ["x", "-z"] && G.describe(s, "lone").component == "x"
        end
    end

    @testset "what a run and a declaration are refused for" begin
        body = (b="x aft",)
        turned = (frames=(b="x aft", w=(parent="b", axes=(x="ex", y="ey", z="ez"))),)
        x, y, z = [1, 0, 0], [0, 1, 0], [0, 0, 1]
        p = file("refused")
        # Whether the study is refused, in its declarations or in its run, and leaves no file.
        function no(words, given; run=(;), format="gamut/2")
            found = refused(words) do
                G.create(s -> G.add_run!(s, (; a=1.0, run...)), p; format, inputs=(a=SET,), given...)
            end
            return found && !isfile(p)
        end
        for (words, run) in (("run 1: w: its x axis, \"ex\", has the length 4", (ex=4x, ey=y, ez=z)),
                             ("run 1: w: its x and y axes are not perpendicular", (ex=x, ey=[0.1, 0.995, 0], ez=z)),
                             ("run 1: w: its axes are left-handed", (ex=-x, ey=y, ez=z)),
                             ("run 1: ey is missing; it is the y axis of w", (ex=x, ez=z)),
                             ("ey takes numbers, not nothing", (ex=x, ey=[0, nothing, 0], ez=z)),
                             ("holds a missing value", (ex=x, ey=[0, missing, 0], ez=z)),
                             ("not declared", (ex=x, ey=y, ez=z, mach=0.3)), ("not declared", (ex=x, ey=y, ez=z, mach=[nothing])))
            @test no(words, turned; run=run)
        end
        # A run that is refused leaves the study as it was.
        G.create(file("some"); format="gamut/2", inputs=(a=SET,), turned...) do s
            @test G.add_run!(s, (a=1.0, ex=x, ey=y, ez=z)) == 0
            @test refused(() -> G.add_run!(s, (a=2.0, ex=x, ey=y, ez=y)), "run 2: w: its y and z axes are not perpendicular")
            @test G.add_run!(s, (a=3.0, ex=y, ey=-x, ez="failed")) == 1
        end
        @test G.open(s -> (values(s, "a"), G.reasons(s, "ez"; rows=2)), file("some")) == ([1, 3], fill("failed", 3))
        for (words, given) in (("f: a vector that is not on a mesh needs the frame", (results=(f=(units="N", vector=XYZ),),)),
                               ("f: \"bdy\" is not declared as a frame; the frames are b", (frames=body, results=(f=in_axes("bdy", "N"),))),
                               ("b: every frame is right-handed", (frames=(b=(handedness="left",),),)),
                               ("Axes are given as directions, not as angles", (frames=(; body..., c=(parent="b", rotation=[1 0 0; 0 1 0; 0 0 1])),)),
                               ("An angle is turned into directions first", (frames=(; body..., c=(parent="b", axes=(x=4.0,))),)),
                               ("c: its origin is three numbers without units", (frames=(; body..., c=(parent="b", origin=[1, 0, 0])),)),
                               ("c: the axes of a frame are x, y and z, not \"r\"", (frames=(; body..., c=(parent="b", axes=(r="same",))),)),
                               ("is no constant, quantity or vector", (results=(cl=(units="1", reference_values=(area="Sref",)),),)),
                               ("the reference value area is the name of a constant", (results=(cl=(units="1", reference_values=(area=12.5,)),),)),
                               ("list its directions in vector", (constants=(h=([1, 2, 3], "m"),),)),
                               ("m: its coordinates are those of a frame", (meshes=(m=(units="m", coordinates=["x", "z"]),),)),
                               ("give the description of the frame", (frames=(b=3,),)))
            @test no(words, given)
        end
        for (words, given) in (("b: gamut/1 has no frames; use format gamut/2", (frames=body,)),
                               ("f: gamut/1 has no frames; use format gamut/2", (results=(f=(units="1", component="x", frame="b"),),)),
                               ("f: gamut/1 has no frames; use format gamut/2", (results=(f=in_axes("b", "1"),),)),
                               ("f: gamut/1 has no reference values; use format gamut/2", (results=(f=(units="1", reference_values=MADE),),)),
                               ("f: gamut/1 has no constant that is a vector", (constants=(f=(value=[1, 2, 3], units="1", vector=XYZ),),)),
                               ("mesh: gamut/1 has no frames; use format gamut/2", (meshes=(mesh=(units="m", frame="b"),),)))
            @test no(words, given; format="gamut/1")
        end
    end

    @testset "frames by column" begin
        flat = corners([0 1; 1 1; 1 2])
        G.create(file("columns"); format="gamut/2", n_rows=3, constants=(sref=(12.5, "m2"),), frames=(body="x aft, y to starboard, z up",)) do s
            axes = wind_axes.((0.0, 4.0, 8.0))
            drag, lift = (permutedims(reduce(hcat, getindex.(axes, k))) for k in 1:2)
            force = [12.0, 3.0, 150.0]
            G.add_frame!(s, "wind"; parent="body", origin="same", axes=(x="drag_direction", z="lift_direction"))
            G.add_quantity!(s, "alpha", "degree", [0.0, 4.0, 8.0]; role="design")
            G.add_quantity!(s, "q", "Pa", fill(500.0, 3); role="condition")
            G.add_quantity!(s, "force", "N", repeat(force', 3); role="result", frame="body", vector=XYZ)
            for (name, component, along) in (("cd", "x", drag), ("cl", "z", lift))
                G.add_quantity!(s, name, "1", along * force / 6250; role="result", frame="wind", component, reference_values=MADE)
            end
            @test refused(() -> G.add_quantity!(s, "drag_direction", "1", [1, 2, 1] .* drag; frame="body", vector=XYZ), "row ID 1: its x axis")
            G.add_quantity!(s, "drag_direction", "1", drag; frame="body", vector=XYZ)
            @test refused(() -> close(s), "the study has no vector of that name")
            G.add_quantity!(s, "lift_direction", "1", (lift[k:k, :] for k in 1:3); frame="body", vector=XYZ)
            @test refused(() -> G.add_mesh!(s, "wall", flat; units="m", frame="duct", coordinates=["r", "x"]), "\"duct\" is not declared as a frame")
            G.add_frame!(s, "duct", "the outlet at x = 1"; cylindrical_axis="x")
            @test refused(() -> G.add_mesh!(s, "wall", flat; units="m", frame="duct"), "say which of duct")
            G.add_mesh!(s, "wall", flat; units="m", frame="duct", coordinates=("r", "x"))
            G.add_mesh!(s, "own", [flat, "failed", flat]; varies="mesh", units="m", frame="duct", coordinates=["r", "x"])
            G.add_frame!(s, "hinge"; parent="duct", origin=([1.0, 0.0, 2.0], "m"), axes=(x=[1, 0, 0],))
        end
        G.open(file("columns")) do s
            turning_wind(file("by_run"))
            G.open(file("by_run")) do runs
                for name in ("wind", "cd", "cl", "force", "drag_direction", "lift_direction")
                    @test Dict(G.describe(s, name)) == Dict(G.describe(runs, name)) && (name == "wind" || values(s, name) ≈ values(runs, name))
                end
            end
            @test G.names(s, "frames") == ["body", "wind", "duct", "hinge"] && values(s, "hinge_origin") == [1, 0, 2]
            @test G.describe(s, "duct").description == "the outlet at x = 1" && G.describe(s, "own").coordinates == ["r", "x"]
        end
        @test refused("this study is written run by run") do
            G.create(s -> G.add_frame!(s, "body"), file("no"); format="gamut/2", inputs=(a=SET,))
        end
    end

    @testset "a mesh and its values say the frame they come from" begin
        skin = corners([0.0 0 0; 1 0 0; 0 1 0])
        down(frame) = (units="Pa", at="node", vector=["x", "y", "-z"], frame)
        plain = (units="Pa", at="node", vector=XYZ)
        store, both = (units="m", frame="store"), (body="as told", store="as told")
        write(f, name, mesh, shear) =
            G.create(f, file(name); format="gamut/2", inputs=(a=SET,), frames=both, meshes=(skin=mesh,), results=(shear=shear,))
        write("a", store, down("store")) do s
            G.add_run!(s, (a=1.0, shear=ones(3, 3)); mesh=skin)
        end
        there, outline = G.open(s -> (G.mesh(s; row=1), G.mesh(s)), file("a"))
        @test (outline.frame, outline.coordinates) == ("store", XYZ) && isempty(outline.point_data)
        @test_logs (:warn, r"shear was not given by itself") write(s -> G.add_run!(s, (a=1.0,); mesh=there), "same", store, down("store"))
        write("b", (units="m", frame="body"), down("body")) do s
            @test refused(() -> G.add_run!(s, (a=1.0,); mesh=there), "skin is in the frame store where it comes from, and is declared in the frame body")
            moved = copy(there)
            moved.frame = "body"
            @test refused(() -> G.add_run!(s, (a=1.0,); mesh=moved), "shear is in the frame store where it comes from")
            moved.point_data["shear"] = fill(2.0, 3, 3)            # a new array, of which nothing is known
            G.add_run!(s, (a=1.0,); mesh=moved)
        end
        write("c", store, plain) do s
            @test refused(() -> G.add_run!(s, (a=1.0,); mesh=there), "shear is along x, y and -z where it comes from, and is declared along x, y and z")
            G.add_run!(s, (a=1.0, shear=ones(3, 3)); mesh=outline)
        end
        write("d", "m", plain) do s
            @test refused(() -> G.add_run!(s, (a=1.0, shear=ones(3, 3)); mesh=outline), "declared without a frame")
            G.add_run!(s, (a=1.0, shear=ones(3, 3)); mesh=skin)
        end
        G.create(file("old"); inputs=(a=SET,), meshes=(mesh="m",), results=(shear=plain,)) do s
            @test refused(() -> G.add_run!(s, (a=1.0, shear=ones(3, 3)); mesh=outline), "declared without a frame")
            G.add_run!(s, (a=1.0, shear=ones(3, 3)); mesh=skin)
        end
        flat = corners([0.0 0; 1 0; 0 1])
        flat.frame, flat.coordinates = :store, (:x, :z)
        write("e", (units="m", frame="store", coordinates=["x", "y"]), (units="Pa", at="node")) do s
            @test refused(() -> G.add_run!(s, (a=1.0, shear=ones(3)); mesh=flat), "skin is along x and z where it comes from")
            flat.coordinates = ["x", "y"]
            G.add_run!(s, (a=1.0, shear=ones(3)); mesh=flat)
        end
        G.create(file("f"); format="gamut/2", n_rows=1, frames=both) do s
            @test refused(() -> G.add_mesh!(s, "skin", outline; units="m", frame="body"), "skin is in the frame store")
            G.add_mesh!(s, "skin", outline; units="m", frame="store")
        end
    end

    @testset "the calls of Exchange" begin
        X.new_study() do s
            X.set_rows!(s, Int64[3, 4])
            X.add_frame!(s, "duct"; cylindrical_axis="x")
            X.add_frame!(s, "tail"; parent="duct", origin="same", x_axis="same")
            G.add_frame!(s, "fin", "a frame with a description"; parent="duct", axes=(z=[0, 0, 1],))
            @test X.names(s, X.FRAMES) == ["duct", "tail", "fin"]
            X.add_support!(s, "wall", "m", Int64[0, 1], [0.0 1.0; 1.0 1.0])
            @test X.support_frame(s, "wall") === nothing
            X.set_support_frame!(s, "wall", "duct", ["r", "x"])
            X.add_constant!(s, "sref", "m2", 2.0)
            X.add_typed_quantity!(s, "load", "N", [1.0, 2.0])
            @test X.frame_component(s, "load") === nothing && isempty(X.reference_values(s, "load"))
            X.set_frame_component!(s, "load", nothing, "duct", "-z")
            X.set_reference_values!(s, "load", (area="sref",))
            @test refusal(() -> X.set_frame_component!(s, "load", nothing, "dcut", "z")) isa GamutError
            @test refusal(() -> X.set_reference_values!(s, "load", (area=2.0,))) isa GamutError
            X.create(s, file("exchange"))
        end
        X.open_study(file("exchange")) do s
            @test X.support_frame(s, "wall") == (frame="duct", coordinates=["r", "x"])
            @test X.frame_component(s, "load") == (vector=nothing, frame="duct", direction="-z")
            @test X.reference_values(s, "load") == Dict("area" => "sref")
            unsaid = (parent=nothing, origin=nothing, x_axis=nothing, y_axis=nothing, z_axis=nothing, cylindrical_axis=nothing)
            @test X.frame(s, "duct") == merge(unsaid, (cylindrical_axis="x",))
            @test X.frame(s, "tail") == merge(unsaid, (parent="duct", origin="same", x_axis="same"))
            @test X.frame(s, "fin") == merge(unsaid, (parent="duct", z_axis="fin_z_axis")) && G.describe(s, "fin").description == "a frame with a description"
            X.new_study(t -> (X.add_frame!(t, "duct"); X.add_frame!(t, "tail"; X.frame(s, "tail")...); @test X.frame(t, "tail") == X.frame(s, "tail")))
        end
        X.new_study() do s
            X.add_frame!(s, "b")
            X.add_constant!(s, "k", "1", 2.0)
            X.set_frame_component!(s, "k", nothing, "b", "x")
            X.set_reference_values!(s, "k", Dict("own_other" => "later"))
            X.set_reference_values!(s, "k", (;))
            X.set_frame_component!(s, "k", nothing, nothing, nothing)
            @test X.frame_component(s, "k") === nothing && isempty(X.reference_values(s, "k"))
        end
    end
end
