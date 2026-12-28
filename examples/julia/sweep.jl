# Write three runs to first.gamut, print what the file holds, and read one result.
using GamutFile
using Printf

GamutFile.create("first.gamut"; source="example sweep",
                 inputs=(alpha=(units="degree", role="condition"),),
                 results=(cl="1",)) do study
    for (alpha, cl) in ((0.0, 0.0), (2.0, 0.22), (4.0, 0.44))
        GamutFile.add_run!(study, (; alpha, cl))
    end
end

lift = GamutFile.open("first.gamut") do study
    println(study)
    GamutFile.values(study, "cl")
end

println("cl: ", join([@sprintf("%.2f", value) for value in lift], " "))
