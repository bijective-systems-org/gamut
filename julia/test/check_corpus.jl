# Holds the Julia package to the corpus written by corpus/generate.py:
# the same cases and expected answers as the Python and MATLAB checkers.
#   julia check_corpus.jl CORPUS_DIR     (with JSON and GamutFile loadable)
using JSON
using GamutFile

# The external evaluator for the test.echo cases, supplied by this checker
# alone. Its numbers are empty; its one output, answer, is the last value of
# each row's wall when the model reads one, else alpha.
struct Echo end
load_echo(numbers) = Echo()
GamutFile.call(::Echo, inputs, wanted) = Dict{String,Any}("answer" => Dict{String,Any}(
    "values" => haskey(inputs, "wall") ? inputs["wall"][:, end] : inputs["alpha"]))

# A nested JSON list as an array in logical order (first index outermost).
function nested(v, ::Type{T}) where {T}
    v isa AbstractVector || return T(v)
    isempty(v) && return T[]
    v[1] isa AbstractVector || return T[T(x) for x in v]
    parts = [nested(x, T) for x in v]
    return permutedims(cat(parts...; dims=ndims(parts[1]) + 1), (ndims(parts[1]) + 1, 1:ndims(parts[1])...))
end

const DTYPES = Dict("float64" => Float64, "float32" => Float32, "int64" => Int64,
                    "int32" => Int32, "uint8" => UInt8, "int8" => Int8)

positions(x) = x === nothing ? nothing : Int.(x) .+ 1

# A file-level attribute as `describe` gives it: nothing when absent.
function described(f, p)
    got = get(GamutFile.describe(f), p["describe"], nothing)
    return got == p["value"] ? nothing : "describe $(p["describe"]): $(repr(got)) != $(repr(p["value"]))"
end

# Opening the file twice under a capturing sink (which forgets what was
# shown): the notice once, `want` after its first line, or none.
function noticed(path, want)
    got = String[]
    GamutFile.set_marking_notice((shown_path, text) -> push!(got, text))
    try
        for _ in 1:2
            close(GamutFile.open(path))
        end
    finally
        GamutFile.set_marking_notice(true)
    end
    want === nothing && return isempty(got) ? nothing : "notice: $(repr(got)), expected none"
    expect = ["gamut: $path carries a portion marking\n" * want]
    return got == expect ? nothing : "notice: $(repr(got)) != $(repr(expect))"
end

# This file appended into a copy of another case, or another case into a
# copy of this one: refused with the file unchanged, or appended.
function appended(path, p)
    into = haskey(p, "append_into")
    other = joinpath(dirname(path), (into ? p["append_into"] : p["append_from"]) * ".gamut")
    mktempdir() do tmp
        dst = joinpath(tmp, "dst.gamut")
        cp(into ? other : path, dst)
        before = read(dst)
        try
            GamutFile.append!(dst, into ? path : other; marking=get(p, "marking", nothing))
        catch x
            x isa GamutError || rethrow()
            x.rule == get(p, "refused", nothing) ||
                return "append: refused with $(repr(x.rule)), expected $(repr(get(p, "refused", nothing)))"
            return read(dst) == before ? nothing : "append: refused, the destination changed"
        end
        haskey(p, "refused") && return "append: appended, expected refusal $(p["refused"])"
        GamutFile.open(dst) do f
            f.row_count == p["rows"] || return "append: $(f.row_count) rows, not $(p["rows"])"
            described(f, p)
        end
    end
end

function probe(path, p)
    haskey(p, "notice") && return noticed(path, p["notice"])
    (haskey(p, "append_into") || haskey(p, "append_from")) && return appended(path, p)
    if haskey(p, "evaluate")
        # An array's rows arrive as a list of lists: rows × length.
        given(v) = v[1] isa AbstractString ? String.(v) :
                   v[1] isa AbstractVector ? permutedims(reduce(hcat, [Float64.(r) for r in v])) : Float64.(v)
        inputs = Dict(k => given(v) for (k, v) in p["evaluate"])
        out = GamutFile.evaluate(path, inputs)
        try
            haskey(p, "describe") && return described(out, p)
            got = GamutFile.get_scalar(out, p["scalar"])
            return got == Float64.(p["values"]) ? nothing : "evaluate $(p["scalar"]): $got != $(p["values"])"
        finally
            close(out)
        end
    end
    if haskey(p, "copy")
        return mktempdir() do tmp
            dst = joinpath(tmp, "copy.gamut")
            p["copy"] == "extract" ? GamutFile.extract(path, dst, positions(p["rows"])) :
                                     GamutFile.write_copy(path, dst)
            GamutFile.open(f -> described(f, p), dst)
        end
    end
    GamutFile.open(path) do f
        if haskey(p, "describe")
            return described(f, p)
        elseif haskey(p, "info")
            got = getproperty(f, Symbol(p["info"]))
            return got == p["value"] ? nothing : "$(p["info"]): $(repr(got)) != $(repr(p["value"]))"
        elseif haskey(p, "label")
            got = GamutFile.get_label(f, p["label"]; rows=positions(p["rows"]))
            return got == p["names"] ? nothing : "label $(p["label"]): $got != $(p["names"])"
        elseif haskey(p, "select")
            got = GamutFile.select(f, p["select"])
            return got == positions(p["positions"]) ? nothing : "select: $got != $(p["positions"])"
        end
        T = DTYPES[p["dtype"]]
        got = GamutFile.read(f, p["read"], positions(get(p, "rows", nothing)),
                          positions(get(p, "sites", nothing)), T; squeeze=false)
        want = nested(p["values"], T)
        size(got) == size(want) || return "read $(p["read"]): shape $(size(got)) != $(size(want))"
        reinterpret(UInt8, vec(collect(got))) == reinterpret(UInt8, vec(collect(want))) ||
            return "read $(p["read"]): $got != $want"
        return nothing
    end
end

function hostile(path, e)
    try
        GamutFile.open(path) do f
            GamutFile.names(f, "parameters")
            for r in get(e, "reads", [])
                try
                    if haskey(r, "label")
                        GamutFile.get_label(f, r["label"])
                    elseif haskey(r, "cells")
                        GamutFile.get_cells(f; row=r["cells"] + 1)
                    elseif haskey(r, "select")
                        GamutFile.select(f, r["select"])
                    elseif haskey(r, "scalar")
                        GamutFile.get_scalar(f, r["scalar"])
                    elseif haskey(r, "evaluate")
                        inputs = Dict(k => Float64.(v) for (k, v) in r["evaluate"])
                        close(GamutFile.evaluate(path, inputs))
                    end
                catch x
                    x isa GamutError || rethrow()
                end
            end
        end
        haskey(e, "refused") && return "opened; expected refusal $(e["refused"])"
    catch x
        x isa GamutError || return "raised $(typeof(x)): $x"
        haskey(e, "refused") && x.rule != e["refused"] &&
            return "refused with $(repr(x.rule)), expected $(e["refused"])"
    end
    return nothing
end

function main(corpus)
    expected = JSON.parsefile(joinpath(corpus, "expected.json"); allownan=true)
    failures = String[]
    counts = Dict("valid" => 0, "rules" => 0, "hostile" => 0)
    for name in sort(collect(keys(expected)))
        e = expected[name]
        path = joinpath(corpus, "$name.gamut")
        counts[e["group"]] += 1
        findings = try
            GamutFile.validate(path)
        catch x
            push!(failures, "$name: validate raised $x")
            continue
        end
        found = Set(f.rule for f in findings)
        if e["group"] == "valid"
            isempty(findings) || push!(failures, "$name: a valid file drew " *
                                       join(("$(f.rule) $(f.path): $(f.message)" for f in findings), "; "))
            for p in get(e, "probes", [])
                why = try
                    probe(path, p)
                catch x
                    "probe raised $x"
                end
                why === nothing || push!(failures, "$name: $why")
            end
        else
            # A rule case breaks exactly its rules; a hostile case may draw more.
            want = Set{String}(e["rules"])
            wrong = e["group"] == "rules" ? Set{String}(found) != want : !issubset(want, found)
            wrong && push!(failures, "$name: expected $(sort(collect(want))), found $(sort(collect(found)))")
            if e["group"] == "hostile"
                why = hostile(path, e)
                why === nothing || push!(failures, "$name: $why")
                for p in get(e, "probes", [])
                    why = probe(path, p)
                    why === nothing || push!(failures, "$name: $why")
                end
            end
        end
    end
    total = sum(values(counts))
    failed = length(unique(first(split(f, ":")) for f in failures))
    println("$total cases ($(counts["valid"]) valid, $(counts["rules"]) rule, $(counts["hostile"]) " *
            "hostile): $(total - failed) hold")
    foreach(f -> println("  FAIL ", f), failures)
    return isempty(failures) ? 0 : 1
end

# test.echo is registered for this check only.
GamutFile.register_model_type("test.echo", load_echo)
status = try
    main(ARGS[1])
finally
    delete!(GamutFile.LOADERS, "test.echo")
end
exit(status)
