# Frames in gamut/2: along which axes a force, a coefficient or a mesh is given.
#
# One force in body axes; a lift coefficient that names its reference area;
# wind axes that turn with the angle of attack; and a store that falls away
# from an aircraft. The numbers stand for those of a solver.
# examples/13_frames.py is the same program in Python. Positions count from 1.
using GamutFile
using LinearAlgebra
using Printf

GamutFile.create("one_force.gamut"; format="gamut/2",
                 frames=(body="x aft, y to starboard, z up, origin at the nose",),
                 inputs=(alpha=(units="degree", role="condition"),),
                 results=(force=(units="N", vector=("x", "y", "z"), frame="body"),)) do study
    GamutFile.add_run!(study, (alpha=4.0, force=[40.0, 0.0, 2800.0]))
end

GamutFile.open("one_force.gamut") do study
    println(study)
    force = GamutFile.values(study, "force"; rows=1)
    @printf("%g %g %g in %s\n", force..., GamutFile.describe(study, "force").frame)
end

GamutFile.create("coefficient.gamut"; format="gamut/2",
                 inputs=(alpha=(units="degree", role="condition"), q=(units="Pa", role="condition")),
                 constants=(sref=(12.5, "m2"),),
                 results=(cl=(units="1", reference_values=(area="sref", dynamic_pressure="q")),)) do study
    GamutFile.add_run!(study, (alpha=4.0, q=520.0, cl=0.43))
end

GamutFile.open("coefficient.gamut") do study
    of = GamutFile.describe(study, "cl").reference_values
    @printf("area: %s, %g\n", of["area"], GamutFile.values(study, of["area"]))
    @printf("dynamic_pressure: %s, %g\n", of["dynamic_pressure"], GamutFile.values(study, of["dynamic_pressure"]; rows=1))
end

"""The directions of drag and lift at an angle of attack in degrees, in body axes with x aft and z up."""
wind_axes(alpha) = [cosd(alpha), 0.0, sind(alpha)], [-sind(alpha), 0.0, cosd(alpha)]

made_with = (area="sref", dynamic_pressure="q")
GamutFile.create("wing.gamut"; format="gamut/2",
                 frames=(body="x aft, y to starboard, z up, origin at the nose",
                         wind=(parent="body", origin="same", axes=(x="drag_direction", z="lift_direction"))),
                 inputs=(alpha=(units="degree", role="condition"), q=(units="Pa", role="condition")),
                 constants=(sref=(12.5, "m2"),),
                 results=(force=(units="N", vector=("x", "y", "z"), frame="body"),
                          cd=(units="1", component="x", frame="wind", reference_values=made_with),
                          cl=(units="1", component="z", frame="wind", reference_values=made_with))) do study
    for (alpha, force) in (0.0 => [120.0, 0.0, 900.0], 4.0 => [40.0, 0.0, 2800.0])
        drag, lift = wind_axes(alpha)
        GamutFile.add_run!(study, (; alpha, q=520.0, force, cd=dot(force, drag) / (520.0 * 12.5),
                                   cl=dot(force, lift) / (520.0 * 12.5), drag_direction=drag, lift_direction=lift))
    end
end

GamutFile.open("wing.gamut") do study
    println(study)
    cl, wind = GamutFile.describe(study, "cl"), GamutFile.describe(study, "wind")
    lift = GamutFile.values(study, wind.axes["z"])
    area, q = (GamutFile.values(study, cl.reference_values[word]) for word in ("area", "dynamic_pressure"))
    stored, force = GamutFile.values(study, "cl"), GamutFile.values(study, "force")
    for row in 1:study.n_rows
        @printf("stored %.4f, from force %.4f\n", stored[row], dot(force[row, :], lift[row, :]) / (q[row] * area))
    end
end

skin = GamutFile.Mesh([0.0 0.0 0.0; 2.0 0.0 0.0; 1.0 0.2 0.0], ([5], [1, 4], [1, 2, 3]))
GamutFile.create("store.gamut"; format="gamut/2",
                 frames=(aircraft="x aft, y to starboard, z up, origin at the nose",
                         store=(parent="aircraft", origin="store_position", axes=(x="store_x", y="same", z="store_z"))),
                 inputs=(time=(units="s", role="time"),),
                 meshes=(skin=(units="m", frame="store"),),
                 results=(store_position=(units="m", vector=("x", "y", "z"), frame="aircraft"),
                          pressure=(units="Pa", at="node"))) do study
    for time in (0.0, 0.1, 0.2)
        pitch = 0.3 * time                                           # radians, nose up
        GamutFile.add_run!(study, (; time, store_position=[5.0, 2.0, -1.0 - 4.9 * time^2],
                                   store_x=[cos(pitch), 0.0, -sin(pitch)], store_z=[sin(pitch), 0.0, cos(pitch)],
                                   pressure=[101.0, 99.0, 98.0]); mesh=skin)
    end
end

GamutFile.open("store.gamut") do study
    println(study)
    mesh, store = GamutFile.mesh(study; row=3), GamutFile.describe(study, "store")
    origin, x, z = (GamutFile.values(study, name; rows=3) for name in (store.origin, store.axes["x"], store.axes["z"]))
    point = mesh.points[2, :]
    there = origin + [x cross(z, x) z] * point
    @printf("%g %g %g in %s is %.3f %.3f %.3f in %s\n", point..., mesh.frame, there..., store.parent)
end
