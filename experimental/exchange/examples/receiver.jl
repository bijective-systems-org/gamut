# Receive a study and a model contract, decide whether this application
# evaluates the contract, and apply it to rows of the study.
#
#   julia --project=julia experimental/exchange/examples/receiver.jl NEW_DIR
#
# GAMUT_LIBRARY names a core built with -DGAMUT_EXPERIMENTAL_EXCHANGE=ON.
# The program first plays the producer and writes runs.nc and model.nc in
# NEW_DIR, a new directory it creates. As the receiver it reads the study
# back exactly, inspects the contract without running anything, asks for
# two rows in its own order, computes example.duct/1 and publishes
# prediction.nc. The library checks the declarations and publishes; this
# program alone computes.
#
# Exit codes are 0 for a verified prediction, 1 for no prediction published,
# 2 for a usage error and 3 for a published prediction that failed readback.
using GamutFile

const X = GamutFile.Exchange

const MARKING = "Example data for the design team"
# Row IDs are Int64 and stay exact: 2^53 + 1 is not a Float64.
const LARGE_ROW = Int64(2)^53 + 1
const ROWS = Int64[7, LARGE_ROW, 12]
const SPEED = [2.5, 4.0, 3.0]                                         # m/s
const WALL = [310.0 312.0 315.0; 305.0 306.0 308.0; 320.0 318.0 316.0]   # K, [row, station]

# Text from a file as a terminal shows it without acting on it: printable
# ASCII as is, backslash and every other byte as \xNN.
shown(text) = join(0x20 <= b < 0x7f && b != UInt8('\\') ? string(Char(b)) :
                   "\\x" * uppercase(string(b; base=16, pad=2)) for b in codeunits(text))

notice(text) = isempty(text) || println("  library notice: ", shown(text))

# --- the producer -------------------------------------------------------------

function write_runs(path)
    X.new_study() do runs
        X.set_text!(runs, "file_id", "duct-runs")
        X.set_revision!(runs, 1)
        X.set_text!(runs, "marking", MARKING)
        X.set_rows!(runs, ROWS)
        X.add_index_axis!(runs, "station", 3)
        X.add_typed_quantity!(runs, "speed", "m/s", SPEED)
        X.add_typed_quantity!(runs, "wall", "K", WALL; axes=["station"])
        notice(X.create(runs, path))
    end
end

# A layout of no rows declares what the operation takes, in order, and
# supplies. The conductances are data only this application interprets.
function write_model(path)
    X.new_study() do layout
        X.set_text!(layout, "marking", MARKING)
        X.add_index_axis!(layout, "station", 3)
        X.add_typed_quantity!(layout, "speed", "m/s", Float64[])
        X.declare_input!(layout, "speed", "condition"; bounds=(0.5, 50.0))
        X.add_typed_quantity!(layout, "wall", "K", zeros(0, 3); axes=["station"])
        X.declare_input!(layout, "wall", "condition"; bounds=(280.0, 500.0))
        X.add_typed_quantity!(layout, "heat_flux", "W m-2", Float64[])
        cooling = X.Operation("cooling", "example.duct/1", ["speed", "wall"], ["heat_flux" => "flux"];
                              numbers=Dict("conductance" => [2.0, 1.5, 1.0]))
        notice(X.create_contract(layout, "duct-model", 1, [cooling], path))
    end
end

# --- the receiver -------------------------------------------------------------

# The study as written: row IDs, values and units, bit for bit.
function read_runs(runs)
    id = something(X.text(runs, "file_id"), "")
    marking = X.text(runs, "marking")
    rows = X.rows(runs)
    speed = X.block(runs, "speed", rows).values
    units = X.describe(runs, "speed").units
    println("study ", shown(id), " revision ", something(X.revision(runs)[1], 0), ", ", length(rows), " rows")
    marking === nothing || println("  marking: ", shown(marking))
    for (row, value) in zip(rows, speed)
        println("  row ", row, ": speed ", value, " ", shown(units))
    end
    wall = X.block(runs, "wall", rows).values
    return id == "duct-runs" && X.revision(runs) == (1, nothing) && marking == MARKING &&
           rows == ROWS && speed == SPEED && units == "m/s" &&
           wall == WALL && X.describe(runs, "wall").units == "K"
end

# Whether this application evaluates the contract, decided from its
# declarations alone; if so, the conductances.
function recognize(model)
    id, revision = X.identity(model)
    ops = X.operations(model)
    println("model ", shown(id), " revision ", revision)
    for op in ops
        println("  operation ", shown(op.name), ", type ", shown(op.type))
    end
    length(ops) == 1 && ops[1].type == "example.duct/1" && ops[1].inputs == ["speed", "wall"] &&
        ops[1].results == ["heat_flux" => "flux"] ||
        error("unsupported operation; example.duct/1 takes speed and wall")

    layout = X.layout(model)
    wall = X.describe(layout, "wall")
    input = X.input(layout, "wall")
    X.dtype(layout, "wall") == Float64 && wall.units == "K" && [d[3] for d in wall.dimensions] == [0, 3] &&
        wall.dimensions[2][1] == "axis" && input !== nothing && input[2] !== nothing ||
        error("unsupported declaration of wall")
    println("  wall takes 3 temperatures per run, each from ", input[2][1], " to ", input[2][2], " K")

    conductance = get(X.numbers(model, ops[1].name), "conductance", nothing)
    conductance isa Vector{Float64} && length(conductance) == 3 || error("invalid conductance data")
    return conductance
end

# heat_flux = speed × the sum over stations of conductance × (wall - 300 K),
# for the request's rows in its order.
function evaluate(request, conductance)
    inputs = X.inputs(request)
    rows = X.rows(inputs)
    speed = X.block(inputs, "speed", rows).values
    wall = X.block(inputs, "wall", rows).values
    size(speed) == (length(rows),) && size(wall) == (length(rows), 3) ||
        error("the request does not match the recognized model")
    return [speed[r] * sum(conductance .* (wall[r, :] .- 300.0)) for r in eachindex(rows)]
end

function main(args)
    if length(args) != 1
        println(stderr, "usage: julia --project=julia receiver.jl NEW_DIR")
        return 2
    end
    dir = args[1]
    try
        mkdir(dir)                          # an existing directory is never reused
    catch e
        println(stderr, "receiver: choose a new directory: ", shown(sprint(showerror, e)))
        return 2
    end
    runs_path, model_path, result_path = (joinpath(dir, n) for n in ("runs.nc", "model.nc", "prediction.nc"))

    published = false
    try
        write_runs(runs_path)
        write_model(model_path)

        runs = X.open_study(runs_path)
        read_runs(runs) || error("the study did not read back as written")
        println("read back exactly")
        model = X.open_contract(model_path)
        conductance = recognize(model)

        # The rows and their order are this program's choice. The request
        # keeps what it needs, so both sources are released before the reply.
        request = X.prepare_request(model, runs, Int64[12, LARGE_ROW], "duct-flux", 1)
        X.release(model)
        X.release(runs)
        rows = X.rows(request)
        flux = evaluate(request, conductance)
        # The answer states its own shape, units and row order; the library
        # compares them with the contract before it reads a value.
        answer = X.Answer("heat_flux", "W m-2", [("row", "row", length(rows))], nothing, flux)
        said = X.publish(request, rows, [answer], result_path)
        published = true
        notice(said)
        X.release(request)

        X.open_study(result_path) do result
            claim = X.attribution(result)
            got = X.block(result, "heat_flux", rows).values
            claim !== nothing && claim.model == ("duct-model", 1) && claim.query == ("duct-runs", 1) &&
                X.text(result, "file_id") == "duct-flux" && X.revision(result) == (1, nothing) &&
                X.text(result, "marking") == MARKING && X.describe(result, "heat_flux").units == "W m-2" &&
                X.rows(result) == rows && got == flux ||
                error("the prediction did not read back as written")
            println("prediction duct-flux revision 1, rows in the requested order")
            for (row, value) in zip(rows, got)
                println("  row ", row, ": heat_flux ", value, " W m-2")
            end
            # The attribution is this program's claim; no reader verifies it.
            println("  claims model ", shown(claim.model[1]), " revision ", claim.model[2],
                    ", query ", shown(claim.query[1]), " revision ", claim.query[2])
        end
    catch e
        println(stderr, "receiver: ", published ? "prediction published, but " : "no prediction published: ",
                shown(sprint(showerror, e)))
        return published ? 3 : 1
    end
    return 0
end

exit(main(ARGS))
