# Transient runs: every saved step is a row.
#
# Two transient runs, each saved at many time steps. Time is an input with
# the role `time`, and a group label says which run each step belongs to, so
# tools keep a run's steps together. examples/05_time_series.py is the same
# program in Python and prints the same lines. Positions count from 1.
using GamutFile
using Printf

steps = range(0.0, 10.0; length=101)

# Stands for the solver: the lift coefficient at every step.
function lift(speed)
    frequency = 0.2 * speed / 10.0                              # shedding, Strouhal 0.2
    return 0.8 .* sin.(2π * frequency .* steps) .* (1 .- exp.(-steps))
end

GamutFile.create("transient.gamut"; source="example transient",
                 labels=(run="group",),
                 inputs=(t=(units="s", role="time", run_group="run"),
                         speed=(units="m s-1", role="condition")),
                 results=(cl="1",)) do study
    for (run, speed) in ("slow" => 20.0, "fast" => 35.0)
        for (t, cl) in zip(steps, lift(speed))
            GamutFile.add_run!(study, (; run, t, speed, cl))
        end
    end
end

GamutFile.open("transient.gamut") do study
    run = GamutFile.values(study, "run")
    println(study.n_rows, " rows, ", length(unique(run)), " runs")
    fast = run .== "fast"
    t, cl = GamutFile.values(study, "t"; rows=fast), GamutFile.values(study, "cl"; rows=fast)
    peak = argmax(abs.(cl))
    @printf("fast run: %d steps, peak |cl| %.2f at t = %.1f s\n", length(t), abs(cl[peak]), t[peak])
end
