# Forces with the direction of each axis, and axes that turn, in gamut/2.
#
# The force of each run is in body axes. A matrix for each run gives the wind
# axes in body axes, and the program turns the forces into lift and drag.
# The last part of examples/11_several_meshes.py is the same program in
# Python and prints the same lines. Positions count from 1.
using GamutFile
using Printf

GamutFile.create("forces.gamut"; format="gamut/2",
                 inputs=(alpha=(units="degree", role="condition", description="Angle of attack, positive nose up"),),
                 axes=(body=["x aft", "y starboard", "z up"], wind=["x downstream", "y starboard", "z along lift"]),
                 results=(force=(units="N", axes=["body"]),
                          wind_axes=(units="1", axes=["wind", "body"],
                                     description="Each wind axis in body axes; wind_axes times force is in wind axes"))) do study
    for (alpha, force) in (0.0 => [12.0, 0.0, 300.0], 8.0 => [-30.0, 0.0, 820.0])
        s, c = sind(alpha), cosd(alpha)
        GamutFile.add_run!(study, (; alpha, force, wind_axes=[c 0 s; 0 1 0; -s 0 c]))
    end
end

GamutFile.open("forces.gamut") do study
    println(study)
    alpha = GamutFile.values(study, "alpha")
    for row in 1:study.n_rows
        drag, _, lift = GamutFile.values(study, "wind_axes"; rows=row) * GamutFile.values(study, "force"; rows=row)
        @printf("%g degree: drag %.1f N, lift %.1f N\n", alpha[row], drag, lift)
    end
end
