"""
    GamutFile.Exchange

The `gamut/2` coupled-study exchange: studies, model contracts and
predictions, over the core the rest of the package uses for `gamut/1`.
`identify` names the reader a file needs.

It converts types and positions, nothing more: every rule is the core's.
Values keep the element type they are given, `Float64`, `Float32` or
`Int64`; nothing is converted, except by `new_runs`, which says how. Arrays have the logical axes in order, as
`describe` reports them: rows, then sites or cells, then fixed
axes, so `values[row, site, k]`. On a changing support one packed sample
dimension replaces the rows and the sites or cells, so `values[sample, k]`.
They cross to the core in C order. An array of another size is refused,
never reshaped or transposed. Row, instance, site and cell IDs are `Int64`.
Label codes are an `Int32` or `Int64` vector, stored and read back in that
width. Reason codes are a `UInt8` array of the values' size. Points are
`sites × dimensions` `Float64`, and on a moving support `instances × sites ×
dimensions`. A span selects 1-based positions of a named dimension,
`"band" => 2:3`. Selectors and cell, geometry and row offsets keep the
stored 0-based convention, as everywhere in the package.

A study, contract or request is released by `release`, at the end of its
do-block, or when the GC finalizes it. A view, such as a contract's
`layout` or a request's `inputs`, keeps its owner alive and is refused once
the owner is released.
"""
module Exchange

import ..GamutFile
using ..GamutFile: GamutError

const CError = GamutFile.CError
const DTYPE = GamutFile.DTYPE
# A missing category and the literal category "missing" have different meanings.
cs(value::AbstractString) = GamutFile.cs(value)
cs(value) = throw(GamutError("", "text is required, not $(typeof(value))"))

const NAME_SIZE = 256        # GAMUT_EXCHANGE_NAME_SIZE
const TEXT_SIZE = 65536      # GAMUT_EXCHANGE_TEXT_SIZE
const DISPLAY_SIZE = 1025    # GAMUT_EXCHANGE_DISPLAY_SIZE
const DESCRIPTION_SIZE = 4097   # GAMUT_EXCHANGE_DESCRIPTION_SIZE
const CATEGORY_SIZE = 4097   # GAMUT_EXCHANGE_CATEGORY_SIZE
# The collections names lists: GAMUT_EXCHANGE_SUPPORTS, _QUANTITIES,
# _CORRESPONDENCES, _AXES, _ROW_LABELS, _MESH_LABELS
const SUPPORTS, QUANTITIES, CORRESPONDENCES, AXES, ROW_LABELS, MESH_LABELS = 1, 2, 3, 4, 5, 6
# Why a value is missing: GAMUT_EXCHANGE_PRESENT, _NOT_OBSERVED, _FAILED,
# _WITHHELD, _UNSPECIFIED
const PRESENT, NOT_OBSERVED, FAILED, WITHHELD, UNSPECIFIED = 0x00, 0x01, 0x02, 0x03, 0x04
# The readers identify names: GAMUT_EXCHANGE_V1_DATA, _V1_MODEL, _STUDY, _CONTRACT
const V1_DATA, V1_MODEL, STUDY, CONTRACT = 1, 2, 3, 5

const ROLES = Dict(1 => "row", 2 => "sites", 3 => "axis", 4 => "samples", 5 => "cells",
                   6 => "cell_samples")
const ROLE_CODES = Dict(v => k for (k, v) in ROLES)
const AXIS_KINDS = Dict(1 => "coordinates", 2 => "labels", 3 => "index")
const SUPPORT_KINDS = Dict(1 => "fixed", 2 => "changing", 3 => "moving", 4 => "position_fields")
const TYPES = Dict(4 => Int64, 5 => Float32, 6 => Float64)
const CODE_TYPES = Dict(3 => Int32, 4 => Int64)      # a label's code width: GAMUT_INT32, GAMUT_INT64
const ROW_VALUES, SITE_VALUES, CELL_VALUES = 1, 2, 3
const NOTE_TEXT, NOTE_INT64, NOTE_FLOAT64 = 1, 2, 3

# --- the core -----------------------------------------------------------------------------

# A status-returning exchange call: @call name (argument types...) arguments...
# Returns the error structure, whose message may carry a notice on success.
macro call(name, types, args...)
    quote
        local err = Ref{CError}()
        local status = ccall(GamutFile.sym($(QuoteNode(name))), Cint, ($(types.args...), Ref{CError}),
                             $(map(esc, args)...), err)
        GamutFile.check(status, err)
        err
    end
end

notice(err) = GamutFile.text(err[].message)

"""    Exchange.format()    The format the exchange writes, "gamut/2"."""
format() = unsafe_string(ccall(GamutFile.sym(:gamut_exchange_format), Cstring, ()))

# --- the C structures ---------------------------------------------------------------------

struct CNote                 # gamut_exchange_note
    key::Ptr{UInt8}
    kind::Cint
    text::Ptr{UInt8}
    integer::Int64
    real::Cdouble
end

struct CSpan                 # gamut_exchange_span
    dimension::Ptr{UInt8}
    start::Int64
    count::Int64
end

struct COperation            # gamut_exchange_operation
    name::Ptr{UInt8}
    type::Ptr{UInt8}
    repr::Ptr{UInt8}
    inputs::Ptr{Ptr{UInt8}}
    n_inputs::Int64
    results::Ptr{Ptr{UInt8}}
    outputs::Ptr{Ptr{UInt8}}
    n_outputs::Int64
    numbers::Ptr{Cvoid}
end

struct CContractSpec         # gamut_exchange_contract_spec
    layout::Ptr{Cvoid}
    file_id::Ptr{UInt8}
    revision::Int64
    has_parent::Cint
    parent_revision::Int64
    operations::Ptr{COperation}
    n_operations::Int64
end

struct CDimension            # gamut_exchange_dimension
    role::Cint
    name::Ptr{UInt8}
    extent::Int64
end

struct CAnswer               # gamut_exchange_answer
    result::Ptr{UInt8}
    units::Ptr{UInt8}
    dimensions::Ptr{CDimension}
    rank::Int64
    entities::Ptr{Int64}
    n_entities::Int64
    dtype::Cint
    n_values::Int64
    values::Ptr{Cvoid}
end

struct CRequestInfo          # gamut_exchange_request_info
    inputs::Ptr{Cvoid}
    rows::Ptr{Int64}
    n_rows::Int64
    answers::Ptr{CAnswer}
    n_answers::Int64
    model_id::Ptr{UInt8}
    model_revision::Int64
    query_id::Ptr{UInt8}
    query_revision::Int64
    result_id::Ptr{UInt8}
    result_revision::Int64
end

struct CAttribution          # gamut_exchange_attribution
    model_id::Ptr{UInt8}
    model_revision::Int64
    query_id::Ptr{UInt8}
    query_revision::Int64
    operations::Ptr{COperation}
    n_operations::Int64
end

# --- what the application gives and reads ----------------------------------------------

"""
    Operation(name, type, inputs, results; numbers=nothing, repr=nothing)

Supply input names in order as a vector or tuple. Give each result
with its output key, e.g. `["heat_flux" => "flux"]`. The dictionary
`numbers` maps keys to `UInt8`, `Int32`, `Int64` or `Float64`
arrays only the application interprets; `repr` is descriptive text. Read
back, `numbers` is `nothing` (`numbers(contract, name)` reads them). An
attribution carries neither.
"""
struct Operation
    name::String
    type::String
    inputs::Vector{String}
    results::Vector{Pair{String,String}}
    numbers::Union{Nothing,Dict{String,Any}}
    repr::Union{Nothing,String}

    function Operation(name, type, inputs, results; numbers=nothing, repr=nothing)
        ins = String[cs(item) for item in ordered_names(inputs, "$name inputs")]
        results isa Union{AbstractDict,AbstractVector,Tuple} ||
            throw(GamutError("", "$name results: expected result and output pairs"))
        outs = Pair{String,String}[]
        for pair in results
            pair isa Union{Pair,Tuple{Any,Any}} ||
                throw(GamutError("", "$name results: each entry needs one result and one output key"))
            push!(outs, cs(first(pair)) => cs(last(pair)))
        end
        data = nothing
        if numbers !== nothing
            numbers isa AbstractDict ||
                throw(GamutError("", "$name numbers: a dictionary of arrays is required"))
            data = Dict{String,Any}()
            for (key, value) in numbers
                k = cs(key)
                haskey(data, k) && throw(GamutError("", "$name numbers: duplicate key $(Base.repr(k))"))
                data[k] = value
            end
        end
        return new(cs(name), cs(type), ins, outs, data, repr === nothing ? nothing : cs(repr))
    end
end

"""
What a prediction claims made it: the `(file_id, revision)` of the model
and of the query, and each operation's binding in name order. The claim is
its producer's; no reader verifies it.
"""
struct Attribution
    model::Tuple{String,Int64}
    query::Tuple{String,Int64}
    operations::Vector{Operation}
end

"""
One result a request expects: its units, element type, dimensions
`(role, name, extent)` with the rows first, and its site or cell IDs in the
support's order (`nothing` for a row result). `size` gives the extents.
"""
struct Expected
    result::String
    units::String
    dtype::DataType
    dimensions::Vector{Tuple{String,String,Int64}}
    entities::Union{Nothing,Vector{Int64}}
end
Base.size(e::Expected) = Tuple(d[3] for d in e.dimensions)

"""
    Answer(result, units, dimensions, entities, values)

The application's values for one result and the declaration it claims for
them: units, dimensions `(role, name, extent)` with the rows first, and
`Int64` site or cell IDs in order (`nothing` for a row result). `values`
has exactly the declared extents, in the result's element type. The core
compares every part with the request before it reads a value.
"""
struct Answer
    result::Any
    units::Any
    dimensions::Any
    entities::Any
    values::Any
end

# --- handles ------------------------------------------------------------------------------

"""
An open model contract: a layout of no rows and the operations that bind
its quantities. Opening, reading or copying it runs nothing.
"""
mutable struct Contract
    handle::Ptr{Cvoid}
    view::Ptr{CContractSpec}
    function Contract(h::Ptr{Cvoid})
        c = owns!(new(h, C_NULL))
        out = Ref{Ptr{CContractSpec}}(C_NULL)
        try
            @call gamut_exchange_contract_view (Ptr{Cvoid}, Ref{Ptr{CContractSpec}}) h out
        catch
            release(c)
            rethrow()
        end
        c.view = out[]
        return c
    end
end

"""
A checked request: a snapshot that owns everything it holds, valid after
its contract and query are released. The application computes from it and
publishes its answers; the core computes nothing.
"""
mutable struct Request
    handle::Ptr{Cvoid}
    view::Ptr{CRequestInfo}
    function Request(h::Ptr{Cvoid})
        r = owns!(new(h, C_NULL))
        out = Ref{Ptr{CRequestInfo}}(C_NULL)
        try
            @call gamut_exchange_request_view (Ptr{Cvoid}, Ref{Ptr{CRequestInfo}}) h out
        catch
            release(r)
            rethrow()
        end
        r.view = out[]
        return r
    end
end

"""
One in-memory study. A view, such as a contract's layout or a request's
inputs, reads what its owner holds and keeps the owner alive; releasing a
view releases nothing.
"""
mutable struct Study
    handle::Ptr{Cvoid}
    owner::Union{Nothing,Contract,Request}
    function Study(h::Ptr{Cvoid}, owner=nothing)
        s = new(h, owner)
        return owner === nothing ? owns!(s) : s
    end
end

# A duplicate would have an independent release state for the same pointer.
Base.copy(::Union{Study,Contract,Request}) = throw(ArgumentError("a handle cannot be copied"))
Base.deepcopy_internal(x::Union{Study,Contract,Request}, ::IdDict) = Base.copy(x)

free_symbol(::Study) = :gamut_exchange_release
free_symbol(::Contract) = :gamut_exchange_contract_release
free_symbol(::Request) = :gamut_exchange_request_release

# The handle is released once: by release, or by the GC when nothing refers to x.
function owns!(x)
    free = GamutFile.sym(free_symbol(x))
    finalizer(x) do y
        p = getfield(y, :handle)
        p == C_NULL || ccall(free, Cvoid, (Ptr{Cvoid},), p)
        setfield!(y, :handle, C_NULL)
    end
    return x
end

"""    release(x)    Releases a study, contract or request once; later calls do nothing."""
function release(x::Union{Study,Contract,Request})
    h, x.handle = x.handle, C_NULL
    view = x isa Study && x.owner !== nothing
    h == C_NULL || view || ccall(GamutFile.sym(free_symbol(x)), Cvoid, (Ptr{Cvoid},), h)
    return nothing
end

function live(x::Union{Contract,Request})
    x.handle == C_NULL &&
        throw(GamutError("", "this $(x isa Contract ? "contract" : "request") has been released"))
    return x.handle
end

function handle(s::Study)
    s.owner === nothing || live(s.owner)
    s.handle == C_NULL && throw(GamutError("", "this study has been released"))
    return s.handle
end

# Passed to the core as its handle: the call checks it and roots the object.
Base.unsafe_convert(::Type{Ptr{Cvoid}}, s::Study) = handle(s)
Base.unsafe_convert(::Type{Ptr{Cvoid}}, x::Union{Contract,Request}) = live(x)

load(x::Union{Contract,Request}) = (live(x); unsafe_load(x.view))

function with(f, x)
    try
        return f(x)
    finally
        release(x)
    end
end

# --- conversions --------------------------------------------------------------------------

opt(x) = x === nothing ? C_NULL : cs(x)

function from_buffer(buf::Vector{UInt8})
    n = something(findfirst(iszero, buf), length(buf) + 1) - 1
    return String(buf[1:n])
end

function int64(x, what)
    x isa Integer && !(x isa Bool) && typemin(Int64) <= x <= typemax(Int64) ||
        throw(GamutError("", "$what: an integer within Int64 is required, not $(repr(x))"))
    return Int64(x)
end

ids_of(v, what) = v isa AbstractVector{Int64} ? Vector{Int64}(v) :
    throw(GamutError("", "$what: a vector of Int64 is required, not $(typeof(v)); nothing is converted"))

# Names in their order, as `const char* const*`; keep the strings alive.
function ordered_names(items, what)
    items isa Union{AbstractVector,Tuple} ||
        throw(GamutError("", "$what: an ordered vector or tuple of names is required, not $(typeof(items))"))
    all(item -> item isa AbstractString, items) ||
        throw(GamutError("", "$what: each entry must be text"))
    return items
end

ordered(items, what) = GamutFile.cstrings(ordered_names(items, what))

function element_type(values, what)
    values isa AbstractArray && eltype(values) in (Float64, Float32, Int64) ||
        throw(GamutError("", "$what: an array of Float64, Float32 or Int64 values is required, not " *
                             "$(typeof(values)); nothing is converted"))
    return eltype(values)
end

# Label codes as given: their element type is the width the core stores.
function label_codes(codes, what)
    codes isa AbstractVector && eltype(codes) in (Int32, Int64) ||
        throw(GamutError("", "$what: a vector of Int32 or Int64 codes is required, not $(typeof(codes)); " *
                             "nothing is converted"))
    return collect(codes)
end

function code_type(code)
    haskey(CODE_TYPES, Int(code)) ||
        throw(GamutError("", "unknown code width $code. $(GamutFile.fix())"))
    return CODE_TYPES[Int(code)]
end

# A label's ordered dictionary, one entry per call of entry_at(position, buffer, length).
function dictionary(entry_at, n)
    buf, len = zeros(UInt8, CATEGORY_SIZE), Ref{Csize_t}(0)
    return String[(entry_at(p, buf, len); String(buf[1:len[]])) for p in 0:n-1]
end

function reason_codes(reasons, values, what)
    reasons isa AbstractArray{UInt8} ||
        throw(GamutError("", "$what reasons: an array of UInt8 codes is required, not $(typeof(reasons))"))
    size(reasons) == size(values) ||
        throw(GamutError("", "$what reasons: size $(size(reasons)) given, the values' $(size(values)) required"))
    return GamutFile.c_order(reasons)
end

function spans_of(spans, dimensions)
    keep, out = String[], CSpan[]
    spans === nothing && return keep, out
    for (d, r) in (spans isa NamedTuple ? pairs(spans) : spans)
        r isa AbstractUnitRange{<:Integer} ||
            throw(GamutError("", "span $(repr(d)): a range of 1-based positions is required, not $(repr(r))"))
        name = cs(d isa Symbol ? String(d) : d)   # NamedTuple keys are symbols
        # In the positions given: the core's refusal would count from 0.
        for (role, dimension, extent) in dimensions
            dimension == name && role in ("sites", "cells", "axis") && !isempty(r) &&
                !(1 <= first(r) && last(r) <= extent) &&
                throw(GamutError("", "span $name: positions $r given, 1:$extent are stored"))
        end
        push!(keep, name)
        push!(out, CSpan(pointer(name), int64(first(r), "span $name") - 1, length(r)))
    end
    return keep, out
end

strings_at(p::Ptr{Ptr{UInt8}}, n) = String[unsafe_string(unsafe_load(p, k)) for k in 1:n]
copied(p::Ptr{Int64}, n) = Int64[unsafe_load(p, k) for k in 1:n]

function operation(op::COperation)
    results, outputs = strings_at(op.results, op.n_outputs), strings_at(op.outputs, op.n_outputs)
    return Operation(unsafe_string(op.name), unsafe_string(op.type), strings_at(op.inputs, op.n_inputs),
                     Pair{String,String}[k => v for (k, v) in zip(results, outputs)];
                     repr=op.repr == C_NULL ? nothing : unsafe_string(op.repr))
end

# The options of one call as the core takes them, `nothing` leaving one at its
# default: NULL when none is given.
function with_options(f; options...)
    given = [k => v for (k, v) in options if v !== nothing && v !== false || k === :shuffle && v === false]
    isempty(given) && return f(C_NULL)
    out = Ref{Ptr{Cvoid}}(C_NULL)
    @call gamut_exchange_options_new (Ref{Ptr{Cvoid}},) out
    try
        for (key, value) in given
            text = value isa AbstractString ? value : string(value isa Bool ? Int(value) : int64(value, String(key)))
            @call gamut_exchange_options_set (Ptr{Cvoid}, Cstring, Cstring) out[] cs(String(key)) cs(text)
        end
        return f(out[])
    finally
        ccall(GamutFile.sym(:gamut_exchange_options_release), Cvoid, (Ptr{Cvoid},), out[])
    end
end

# --- opening ------------------------------------------------------------------------------

"""
    Exchange.set_for_reader(version)

The version of `gamut/2` that this process writes from now on where a call
does not say: "3.1", or "3.0" for receivers that have Gamut 3.0.
"""
set_for_reader(version) = (@call gamut_exchange_set_for_reader (Cstring,) cs(version); nothing)

"""
    Exchange.repack(source, path; complete=String[], memory=nothing, for_reader=nothing, compression=nothing, shuffle=nothing)

Writes the study or model at `source` again to a new file at `path` as Gamut
stores it, every value checked: a file that netCDF, xarray, h5py or
h5repack saved, one of version 3.0 to compress, or one for a reader that has
Gamut 3.0. `complete` names arrays you know to be wholly written where the
file does not show it; a refusal lists them. Returns the core's notice.
"""
function repack(source::AbstractString, path::AbstractString; complete=String[], memory=nothing,
                for_reader=nothing, compression=nothing, shuffle=nothing)
    strs, ptrs = ordered(complete, "complete")
    err = with_options(; memory, for_reader, compression, shuffle) do o
        GC.@preserve strs begin
            @call gamut_exchange_repack (Cstring, Cstring, Ptr{Ptr{UInt8}}, Int64, Ptr{Cvoid}) cs(source) cs(path) ptrs length(ptrs) o
        end
    end
    return notice(err)
end

"""
    Exchange.identify(path)

The reader a file declares, from its root alone: `V1_DATA` or `V1_MODEL`
(`gamut/1`, `GamutFile.open`), `STUDY` (`open_study`) or `CONTRACT`
(`open_contract`). Nothing else is checked: open the file before using it.
"""
function identify(path::AbstractString)
    reader = Ref{Cint}(0)
    @call gamut_exchange_identify (Cstring, Ref{Cint}) cs(path) reader
    return Int(reader[])
end

"""    Exchange.new_study()    An empty study to build; with a function, released after it."""
function new_study()
    out = Ref{Ptr{Cvoid}}(C_NULL)
    @call gamut_exchange_new (Ref{Ptr{Cvoid}},) out
    return Study(out[])
end
new_study(f::Function) = with(f, new_study())

"""
    Exchange.new_study(path; compression=nothing, shuffle=nothing)

An empty study built straight into the new file at `path`, for one larger
than memory: values go to the disk as they are supplied, and `create(study,
path)` finishes and publishes it.
"""
function new_study(path::AbstractString; compression=nothing, shuffle=nothing)
    out = Ref{Ptr{Cvoid}}(C_NULL)
    with_options(; compression, shuffle) do o
        @call gamut_exchange_new_at (Cstring, Ptr{Cvoid}, Ref{Ptr{Cvoid}}) cs(path) o out
    end
    return Study(out[])
end
new_study(f::Function, path::AbstractString; options...) = with(f, new_study(path; options...))

"""
    Exchange.open_study(path; check="as_read", memory=nothing)

A study or prediction file as a study the builders refuse. With a function,
released after it. The values stay in the file, open until the study is
released, and each is checked before it is returned; `validate` checks the
rest. `check="all"` checks the whole file first and brings it into memory.
`memory` bounds the bytes that values may take together, half of the
computer's memory unless given.
"""
function open_study(path::AbstractString; check=nothing, memory=nothing)
    out = Ref{Ptr{Cvoid}}(C_NULL)
    with_options(; check, memory) do o
        @call gamut_exchange_open_with (Cstring, Ptr{Cvoid}, Ref{Ptr{Cvoid}}) cs(path) o out
    end
    return Study(out[])
end
open_study(f::Function, path::AbstractString; options...) = with(f, open_study(path; options...))

"""    validate(study)    Checks every value of the study."""
validate(s::Study) = (@call gamut_exchange_validate (Ptr{Cvoid},) s; nothing)

"""    checked(study)    Whether every value of the study has been checked."""
function checked(s::Study)
    all = Ref{Cint}(0)
    @call gamut_exchange_checked (Ptr{Cvoid}, Ref{Cint}) s all
    return all[] != 0
end

"""    Exchange.open_contract(path; memory=nothing)    A model contract file, checked against `gamut/2`. Opening it runs nothing."""
function open_contract(path::AbstractString; memory=nothing)
    out = Ref{Ptr{Cvoid}}(C_NULL)
    with_options(; memory) do o
        @call gamut_exchange_open_contract_with (Cstring, Ptr{Cvoid}, Ref{Ptr{Cvoid}}) cs(path) o out
    end
    return Contract(out[])
end
open_contract(f::Function, path::AbstractString; options...) = with(f, open_contract(path; options...))

# --- building -----------------------------------------------------------------------------

"""    set_text!(study, key, value)    "file_id", "title", "marking", ...; `nothing` removes it."""
set_text!(s::Study, key, value) =
    (@call gamut_exchange_set_text (Ptr{Cvoid}, Cstring, Ptr{UInt8}) s cs(key) opt(value); nothing)

"""    set_display_name!(study, name, display)    A name for people, such as "L/D", for a support, axis, quantity, label or correspondence; `nothing` removes it."""
set_display_name!(s::Study, name, display) =
    (@call gamut_exchange_set_display_name (Ptr{Cvoid}, Cstring, Ptr{UInt8}) s cs(name) opt(display); nothing)

"""
    set_description!(study, name, description)

What a support, axis, quantity, label or correspondence is, in words of at most
4096 bytes; `nothing` removes it. Say what its name and units leave open: a sign
convention, gauge or absolute pressure, a coordinate frame, what a mean or a
standard deviation was taken over.
"""
set_description!(s::Study, name, description) =
    (@call gamut_exchange_set_description (Ptr{Cvoid}, Cstring, Ptr{UInt8}) s cs(name) opt(description); nothing)

"""    set_notes!(study, entries)    Replaces all public notes of a study, or of the predictions of a request: text, Int64 or Float64 values."""
function set_notes!(s::Union{Study,Request}, entries::AbstractDict)
    keep, notes = String[], CNote[]
    for (k, v) in entries
        key = cs(k)
        push!(keep, key)
        if v isa AbstractString
            t = cs(v)
            push!(keep, t)
            push!(notes, CNote(pointer(key), NOTE_TEXT, pointer(t), 0, 0.0))
        elseif v isa Float64
            push!(notes, CNote(pointer(key), NOTE_FLOAT64, C_NULL, 0, v))
        elseif v isa Integer && !(v isa Bool)
            push!(notes, CNote(pointer(key), NOTE_INT64, C_NULL, int64(v, "note $key"), 0.0))
        else
            throw(GamutError("", "note $key: text, an Int64 or a Float64 is required, not $(typeof(v)); " *
                                 "nothing is converted"))
        end
    end
    GC.@preserve keep begin
        if s isa Study
            @call gamut_exchange_set_notes (Ptr{Cvoid}, Ptr{CNote}, Int64) s notes length(notes)
        else
            @call gamut_exchange_request_set_notes (Ptr{Cvoid}, Ptr{CNote}, Int64) s notes length(notes)
        end
    end
    return nothing
end

"""
    set_text!(request, key, value)

What you say of a request's predictions in words: key "source" for the program
that computed them, "title", "license", "references" or "note"; `nothing`
removes it. The predictions published from here on have it.
"""
set_text!(r::Request, key, value) =
    (@call gamut_exchange_request_set_text (Ptr{Cvoid}, Cstring, Ptr{UInt8}) r cs(key) opt(value); nothing)

"""    set_revision!(study, revision; parent=nothing)"""
function set_revision!(s::Study, revision; parent=nothing)
    @call gamut_exchange_set_revision (Ptr{Cvoid}, Int64, Cint, Int64) s int64(revision, "revision") (parent === nothing ? 0 : 1) (parent === nothing ? 0 : int64(parent, "parent"))
    return nothing
end

"""    set_rows!(study, ids)    The Int64 row IDs, before any quantity per row."""
function set_rows!(s::Study, ids)
    r = ids_of(ids, "row IDs")
    @call gamut_exchange_set_rows (Ptr{Cvoid}, Ptr{Int64}, Int64) s r length(r)
    return nothing
end

# Points sites × dimensions, one row per site, in C order.
function site_points(name, ids, points)
    points isa AbstractMatrix{Float64} ||
        throw(GamutError("", "$name points: a Float64 matrix, sites × dimensions, is required, not $(typeof(points))"))
    size(points, 1) == length(ids) ||
        throw(GamutError("", "$name points: size $(size(points)) given, one row per site ($(length(ids))) required"))
    return GamutFile.c_order(points)
end

"""    add_support!(study, name, units, site_ids, points)    A fixed support; points are sites × dimensions."""
function add_support!(s::Study, name, units, site_ids, points)
    ids = ids_of(site_ids, "$name site IDs")
    p = site_points(name, ids, points)
    @call gamut_exchange_add_support_nd (Ptr{Cvoid}, Cstring, Cstring, Int64, Ptr{Int64}, Int64, Ptr{Float64}, Int64) s cs(name) cs(units) size(points, 2) ids length(ids) p length(p)
    return nothing
end

"""
    add_position_field_support!(study, name, units, site_ids, vector; dimensions=nothing, reference=nothing)

A support whose positions differ from row to row and are fields: for a shape
that a model computes or takes, or one measured with an uncertainty. Then add
one field per direction, `rows × sites` in `units`, and name each with
`set_component!(study, field, vector, "x")`. A standard deviation or quantile of
such a field (`set_relation!`) says how certain the position is. `reference`,
sites × dimensions, is a shape to compare with, such as the design. No row has
it as its geometry. Without one, give `dimensions`.
"""
function add_position_field_support!(s::Study, name, units, site_ids, vector; dimensions=nothing, reference=nothing)
    ids = ids_of(site_ids, "$name site IDs")
    p = reference === nothing ? nothing : site_points(name, ids, reference)
    if reference === nothing
        dimensions === nothing && throw(GamutError("", "$name: give dimensions, 1, 2 or 3, or a reference shape"))
    elseif !(dimensions in (nothing, size(reference, 2)))
        throw(GamutError("", "$name: dimensions is $dimensions and the reference has $(size(reference, 2)) coordinates per site"))
    end
    width = int64(reference === nothing ? dimensions : size(reference, 2), "dimensions")
    @call gamut_exchange_add_position_field_support (Ptr{Cvoid}, Cstring, Cstring, Int64, Ptr{Int64}, Int64, Ptr{Float64}, Int64, Cstring) s cs(name) cs(units) width ids length(ids) something(p, C_NULL) (p === nothing ? 0 : length(p)) cs(vector)
    return nothing
end

"""
    add_moving_support!(study, name, units, instance_ids, site_ids, points, selectors; group=nothing)

A moving support, after the rows: one set of site IDs and, per instance, a
position for each, points `instances × sites × dimensions`, and one 0-based
catalog position per row in `selectors`. With `group`, a row label of role
"group", each row selects the instance whose ID is the row's code.
"""
function add_moving_support!(s::Study, name, units, instance_ids, site_ids, points, selectors; group=nothing)
    instances, sites = ids_of(instance_ids, "$name instance IDs"), ids_of(site_ids, "$name site IDs")
    chosen = ids_of(selectors, "$name selectors")
    points isa AbstractArray{Float64,3} ||
        throw(GamutError("", "$name points: a Float64 array, instances × sites × dimensions, is required, " *
                             "not $(typeof(points))"))
    # The core cannot tell from the flat points whether instances or sites come first.
    size(points, 1) == length(instances) && size(points, 2) == length(sites) ||
        throw(GamutError("", "$name points: size $(size(points)) given, ($(length(instances)), $(length(sites)), " *
                             "dimensions) required for instances, sites, coordinates; nothing is reshaped or transposed"))
    p = GamutFile.c_order(points)
    @call gamut_exchange_add_moving_support (Ptr{Cvoid}, Cstring, Cstring, Int64, Ptr{Int64}, Int64, Ptr{Int64}, Int64, Ptr{Float64}, Int64, Ptr{Int64}, Int64, Ptr{UInt8}) s cs(name) cs(units) size(points, 3) instances length(instances) sites length(sites) p length(p) chosen length(chosen) opt(group)
    return nothing
end

"""
    add_changing_support!(study, name, units, instance_ids, geometry, site_ids, points, selectors; group=nothing)

A changing support, after the rows: a catalog of instances, the `k`th
holding the sites `geometry[k]` to `geometry[k + 1] - 1` (0-based, one
more offset than instances) of `site_ids` and of `points`, sites ×
dimensions, and one 0-based catalog position per row in `selectors`. A
site ID has meaning within its instance alone. `group` as for
`add_moving_support!`.
"""
function add_changing_support!(s::Study, name, units, instance_ids, geometry, site_ids, points, selectors;
                               group=nothing)
    instances, bounds = ids_of(instance_ids, "$name instance IDs"), ids_of(geometry, "$name geometry offsets")
    sites, chosen = ids_of(site_ids, "$name site IDs"), ids_of(selectors, "$name selectors")
    p = site_points(name, sites, points)
    @call gamut_exchange_add_changing_support_with_group (Ptr{Cvoid}, Cstring, Cstring, Int64, Ptr{Int64}, Int64, Ptr{Int64}, Int64, Ptr{Int64}, Int64, Ptr{Float64}, Int64, Ptr{Int64}, Int64, Ptr{UInt8}) s cs(name) cs(units) size(points, 2) instances length(instances) bounds length(bounds) sites length(sites) p length(p) chosen length(chosen) opt(group)
    return nothing
end

function cell_arrays(support, ids, types, offsets, node_ids)
    cells = ids_of(ids, "$support cell IDs")
    types isa AbstractVector{UInt8} ||
        throw(GamutError("", "$support cell types: a vector of UInt8 VTK types is required, not $(typeof(types))"))
    return cells, Vector{UInt8}(types), ids_of(offsets, "$support cell offsets"), ids_of(node_ids, "$support node IDs")
end

"""
    set_cells!(study, support, ids, types, offsets, node_ids)

Cells on a fixed or moving support: Int64 cell IDs, UInt8 VTK types,
0-based offsets into `node_ids` (one more than cells), and the ordered site
IDs of each cell.
"""
function set_cells!(s::Study, support, ids, types, offsets, node_ids)
    cells, t, o, n = cell_arrays(support, ids, types, offsets, node_ids)
    @call gamut_exchange_set_cells (Ptr{Cvoid}, Cstring, Ptr{Int64}, Int64, Ptr{UInt8}, Int64, Ptr{Int64}, Int64, Ptr{Int64}, Int64) s cs(support) cells length(cells) t length(t) o length(o) n length(n)
    return nothing
end

"""
    set_changing_cells!(study, support, instance_offsets, ids, types, offsets, node_ids)

Cells on a changing support in catalog order: the `k`th instance owns the
cells `instance_offsets[k]` to `instance_offsets[k + 1] - 1` (0-based, one
more offset than instances); the rest as for `set_cells!`, with `offsets`
across the whole catalog. Cell and node IDs are local to their instance.
"""
function set_changing_cells!(s::Study, support, instance_offsets, ids, types, offsets, node_ids)
    bounds = ids_of(instance_offsets, "$support instance offsets")
    cells, t, o, n = cell_arrays(support, ids, types, offsets, node_ids)
    @call gamut_exchange_set_changing_cells (Ptr{Cvoid}, Cstring, Ptr{Int64}, Int64, Ptr{Int64}, Int64, Ptr{UInt8}, Int64, Ptr{Int64}, Int64, Ptr{Int64}, Int64) s cs(support) bounds length(bounds) cells length(cells) t length(t) o length(o) n length(n)
    return nothing
end

"""    add_coordinate_axis!(study, name, units, coordinates)    A fixed axis of Float64 coordinates, in order."""
function add_coordinate_axis!(s::Study, name, units, coordinates)
    coordinates isa AbstractVector{Float64} ||
        throw(GamutError("", "$name coordinates: a Float64 vector is required, not $(typeof(coordinates))"))
    c = Vector{Float64}(coordinates)
    @call gamut_exchange_add_coordinate_axis (Ptr{Cvoid}, Cstring, Cstring, Ptr{Float64}, Int64) s cs(name) cs(units) c length(c)
    return nothing
end

"""    add_label_axis!(study, name, labels)    A fixed axis of labels, in order."""
function add_label_axis!(s::Study, name, labels)
    strs, ptrs = ordered(labels, "$name labels")
    GC.@preserve strs begin
        @call gamut_exchange_add_label_axis (Ptr{Cvoid}, Cstring, Ptr{Ptr{UInt8}}, Int64) s cs(name) ptrs length(ptrs)
    end
    return nothing
end

"""    add_index_axis!(study, name, length)    Positions without coordinates or labels."""
add_index_axis!(s::Study, name, n) =
    (@call gamut_exchange_add_index_axis (Ptr{Cvoid}, Cstring, Int64) s cs(name) int64(n, "$name length"); nothing)

"""
    add_typed_quantity!(study, name, units, values; axes=(), support=nothing, reasons=nothing)

Values per row (`[row, axes...]`) or, on a support, per site
(`[row, site, axes...]`, or `[sample, axes...]` on a changing support), of
size the core plans for the declaration.
`reasons`, when given, holds a `UInt8` code per value; a missing value is
`NaN` beside its nonzero code.
"""
add_typed_quantity!(s::Study, name, units, values; axes=(), support=nothing, reasons=nothing) =
    add_values!(s, name, units, values, axes, support, reasons, false)

"""    add_cell_quantity!(study, name, units, values, support; axes=(), reasons=nothing)    Values `[row, cell, axes...]`, or `[cell sample, axes...]` on a changing support."""
add_cell_quantity!(s::Study, name, units, values, support; axes=(), reasons=nothing) =
    add_values!(s, name, units, values, axes, support, reasons, true)

function add_values!(s::Study, name, units, values, axes, support, reasons, cells::Bool)
    T = element_type(values, name)
    strs, ptrs = ordered(axes, "$name axes")
    association = cells ? CELL_VALUES : support === nothing ? ROW_VALUES : SITE_VALUES
    capacity = length(ptrs) + 2
    roles, extents, rank = zeros(Cint, capacity), zeros(Int64, capacity), Ref{Int64}(0)
    GC.@preserve strs begin
        @call gamut_exchange_plan_quantity (Ptr{Cvoid}, Cstring, Cstring, Ptr{UInt8}, Ptr{Ptr{UInt8}}, Int64, Cint, Cint, Ptr{Cint}, Ptr{Int64}, Int64, Ref{Int64}, Ptr{Int64}) s cs(name) cs(units) opt(support) ptrs length(ptrs) DTYPE[T] association roles extents capacity rank C_NULL
        want = Tuple(extents[1:rank[]])
        size(values) == want ||
            throw(GamutError("", "$name: size $(size(values)) given, $want required for " *
                                 join((ROLES[Int(r)] for r in roles[1:rank[]]), ", ") *
                                 "; nothing is reshaped or transposed"))
        codes = reasons === nothing ? C_NULL : reason_codes(reasons, values, name)
        buf = GamutFile.c_order(values)
        n_codes = reasons === nothing ? 0 : length(buf)
        if cells
            @call gamut_exchange_add_cell_quantity (Ptr{Cvoid}, Cstring, Cstring, Ptr{UInt8}, Ptr{Ptr{UInt8}}, Int64, Cint, Ptr{Cvoid}, Int64, Ptr{UInt8}, Int64) s cs(name) cs(units) opt(support) ptrs length(ptrs) DTYPE[T] buf length(buf) codes n_codes
        else
            @call gamut_exchange_add_typed_quantity (Ptr{Cvoid}, Cstring, Cstring, Ptr{UInt8}, Ptr{Ptr{UInt8}}, Int64, Cint, Ptr{Cvoid}, Int64, Ptr{UInt8}, Int64) s cs(name) cs(units) opt(support) ptrs length(ptrs) DTYPE[T] buf length(buf) codes n_codes
        end
    end
    return nothing
end

"""
    add_quantity_in_parts!(study, name, units, T, parts; axes=(), support=nothing, cells=false)

A quantity of element type `T` supplied a part at a time, for one larger than
memory. `parts` gives arrays, or `(values, reasons)` pairs, that follow each
other in the order of `add_typed_quantity!`. Each is some whole rows,
`[k, site, axes...]`, or one row, `[site, axes...]` (on a changing support
samples in place of rows and sites), or any number of values as a vector, the
last axis fastest. A failure drops the quantity.
"""
function add_quantity_in_parts!(s::Study, name, units, T::Type, parts; axes=(), support=nothing, cells=false)
    haskey(DTYPE, T) && T in (Float64, Float32, Int64) ||
        throw(GamutError("", "$name: the element type is Float64, Float32 or Int64, not $T"))
    strs, ptrs = ordered(axes, "$name axes")
    association = cells ? CELL_VALUES : support === nothing ? ROW_VALUES : SITE_VALUES
    count = Ref{Int64}(0)
    extents, rank = zeros(Int64, length(ptrs) + 2), Ref{Int64}(0)
    GC.@preserve strs begin
        @call gamut_exchange_plan_quantity (Ptr{Cvoid}, Cstring, Cstring, Ptr{UInt8}, Ptr{Ptr{UInt8}}, Int64, Cint, Cint, Ptr{Cint}, Ptr{Int64}, Int64, Ref{Int64}, Ptr{Int64}) s cs(name) cs(units) opt(support) ptrs length(ptrs) DTYPE[T] association C_NULL extents length(extents) rank C_NULL
        @call gamut_exchange_begin_typed_quantity (Ptr{Cvoid}, Cstring, Cstring, Ptr{UInt8}, Ptr{Ptr{UInt8}}, Int64, Cint, Cint, Ref{Int64}) s cs(name) cs(units) opt(support) ptrs length(ptrs) DTYPE[T] association count
    end
    row = Tuple(extents[2:rank[]])
    try
        first = 0
        for part in parts
            values, reasons = part isa Tuple ? part : (part, nothing)
            values isa AbstractVector || size(values) == row || size(values)[2:end] == row ||
                throw(GamutError("", "$name: a part of size $(size(values)) given; it is whole rows, " *
                                     "k × $(join(row, " × ")), or one row of size $row, or a vector; " *
                                     "nothing is reshaped or transposed"))
            values isa AbstractVector || first % max(1, prod(row; init=1)) == 0 ||
                throw(GamutError("", "$name: rows are given where part of a row is written; finish that row with a vector first"))
            element_type(values, name) === T ||
                throw(GamutError("", "$name: a part of $(eltype(values)) values given for $T; nothing is converted"))
            codes = reasons === nothing ? C_NULL : reason_codes(reasons, values, name)
            isempty(values) && continue
            buf = GamutFile.c_order(values)
            @call gamut_exchange_write_typed_values (Ptr{Cvoid}, Int64, Cint, Ptr{Cvoid}, Int64, Ptr{UInt8}, Int64) s first DTYPE[T] buf length(buf) codes (reasons === nothing ? 0 : length(buf))
            first += length(buf)
        end
        @call gamut_exchange_finish_quantity (Ptr{Cvoid},) s
    catch
        ccall(GamutFile.sym(:gamut_exchange_discard_quantity), Cint, (Ptr{Cvoid}, Ptr{Cvoid}), handle(s), C_NULL)
        rethrow()
    end
    return nothing
end

"""
    add_moving_support_in_parts!(study, name, units, instance_ids, site_ids, points, selectors; dimensions=3, group=nothing)

A moving support whose positions are supplied an instance at a time: `points`
gives a Float64 matrix, sites × dimensions, for each instance in the order of
`instance_ids`. The rest is as `add_moving_support!` takes it.
"""
function add_moving_support_in_parts!(s::Study, name, units, instance_ids, site_ids, points, selectors;
                                      dimensions=3, group=nothing)
    instances, sites = ids_of(instance_ids, "$name instance IDs"), ids_of(site_ids, "$name site IDs")
    chosen = ids_of(selectors, "$name selectors")
    @call gamut_exchange_begin_moving_support (Ptr{Cvoid}, Cstring, Cstring, Int64, Ptr{Int64}, Int64, Ptr{Int64}, Int64, Ptr{Int64}, Int64, Ptr{UInt8}) s cs(name) cs(units) int64(dimensions, "dimensions") instances length(instances) sites length(sites) chosen length(chosen) opt(group)
    supply_instances(s, name, instances, ((nothing, p, nothing) for p in points), dimensions)
end

"""
    add_changing_support_in_parts!(study, name, units, instance_ids, site_counts, parts, selectors;
                                   dimensions=3, cell_counts=nothing, node_id_count=0, group=nothing)

A changing support supplied an instance at a time: `parts` gives `(site_ids,
points, cells)` for each instance in the order of `instance_ids`, `cells`
being `(ids, types, offsets, node_ids)` with 0-based offsets from 0, or
`nothing`. `site_counts` and `cell_counts` are the sites and cells of each,
and `node_id_count` the node IDs of all cells together.
"""
function add_changing_support_in_parts!(s::Study, name, units, instance_ids, site_counts, parts, selectors;
                                        dimensions=3, cell_counts=nothing, node_id_count=0, group=nothing)
    instances, chosen = ids_of(instance_ids, "$name instance IDs"), ids_of(selectors, "$name selectors")
    ends(counts, what) = Int64[0; cumsum(ids_of(counts, "$name $what"))]
    sites = ends(site_counts, "site counts")
    cells = cell_counts === nothing ? Int64[] : ends(cell_counts, "cell counts")
    GC.@preserve cells @call gamut_exchange_begin_changing_support (Ptr{Cvoid}, Cstring, Cstring, Int64, Ptr{Int64}, Int64, Ptr{Int64}, Int64, Ptr{Int64}, Int64, Int64, Ptr{Int64}, Int64, Ptr{UInt8}) s cs(name) cs(units) int64(dimensions, "dimensions") instances length(instances) sites length(sites) (cell_counts === nothing ? C_NULL : pointer(cells)) length(cells) int64(node_id_count, "node_id_count") chosen length(chosen) opt(group)
    supply_instances(s, name, instances, parts, dimensions)
end

function supply_instances(s::Study, name, instances, parts, dimensions)
    try
        for (k, (site_ids, points, cells)) in enumerate(parts)
            k <= length(instances) ||
                throw(GamutError("", "$name: more parts than its $(length(instances)) instances"))
            where = "$name, instance $(instances[k])"
            points isa AbstractMatrix{Float64} && size(points, 2) == dimensions ||
                throw(GamutError("", "$where points: a Float64 matrix, sites × $dimensions, is required"))
            sites = site_ids === nothing ? Int64[] : ids_of(site_ids, "$where site IDs")
            ids, types, offsets, nodes = cells === nothing ? (Int64[], UInt8[], Int64[], Int64[]) :
                                         cell_arrays(where, cells...)
            length(ids) == length(types) ||
                throw(GamutError("", "$where: $(length(ids)) cell IDs and $(length(types)) types given"))
            p = GamutFile.c_order(points)
            @call gamut_exchange_write_instance (Ptr{Cvoid}, Int64, Ptr{Int64}, Int64, Ptr{Float64}, Int64, Ptr{Int64}, Ptr{UInt8}, Int64, Ptr{Int64}, Int64, Ptr{Int64}, Int64) s instances[k] sites length(sites) p length(p) ids types length(ids) offsets length(offsets) nodes length(nodes)
        end
        @call gamut_exchange_finish_support (Ptr{Cvoid},) s
    catch
        ccall(GamutFile.sym(:gamut_exchange_discard_support), Cint, (Ptr{Cvoid}, Ptr{Cvoid}), handle(s), C_NULL)
        rethrow()
    end
    return nothing
end

"""    add_constant!(study, name, units, value)    One Float64, Float32 or Int64 value for the whole study."""
function add_constant!(s::Study, name, units, value)
    value isa Union{Float64,Float32,Int64} ||
        throw(GamutError("", "$name: a Float64, Float32 or Int64 value is required, not $(typeof(value)); " *
                             "nothing is converted"))
    v = [value]
    @call gamut_exchange_add_constant (Ptr{Cvoid}, Cstring, Cstring, Cint, Ptr{Cvoid}) s cs(name) cs(units) DTYPE[typeof(value)] v
    return nothing
end

"""    declare_input!(study, name, role; bounds=nothing)    "design", "condition" or "time"; role `nothing` clears it."""
function declare_input!(s::Study, name, role; bounds=nothing)
    bounds === nothing || bounds isa Tuple{Float64,Float64} ||
        throw(GamutError("", "$name bounds: (lower, upper) as two Float64 values are required, not $(repr(bounds))"))
    lower, upper = something(bounds, (0.0, 0.0))
    @call gamut_exchange_declare_input (Ptr{Cvoid}, Cstring, Ptr{UInt8}, Cint, Cdouble, Cdouble) s cs(name) opt(role) (bounds === nothing ? 0 : 1) lower upper
    return nothing
end

"""    declare_result!(study, name, result=true)    States that a quantity is a result, in place of an input declaration."""
function declare_result!(s::Study, name, result::Bool=true)
    @call gamut_exchange_declare_result (Ptr{Cvoid}, Cstring, Cint) s cs(name) (result ? 1 : 0)
    return nothing
end

"""    set_round_bits!(study, name, bits)    Records a result's BitRound mantissa count; `nothing` clears it. No value is rounded."""
function set_round_bits!(s::Study, name, bits)
    @call gamut_exchange_set_round_bits (Ptr{Cvoid}, Cstring, Cint, Int64) s cs(name) (bits === nothing ? 0 : 1) (bits === nothing ? 0 : int64(bits, "$name round_bits"))
    return nothing
end

"""
    set_relation!(study, name, of; statistic=nothing, q=nothing, method=nothing, with_respect_to=nothing)

Declares the result `of` that quantity `name` describes, replacing any
relation it had: a `statistic`, "std" or "quantile" with `q`, its
probability, a `Float64`, and optionally the `method` that obtained it; or
`with_respect_to`, the scalar input of a derivative. `of` and every part
`nothing` clears it; a part given as "" is the core's to refuse.
"""
function set_relation!(s::Study, name, of; statistic=nothing, q=nothing, method=nothing, with_respect_to=nothing)
    q === nothing || q isa Float64 ||
        throw(GamutError("", "$name q: a Float64 is required, not $(repr(q)); nothing is converted"))
    @call gamut_exchange_set_relation (Ptr{Cvoid}, Cstring, Ptr{UInt8}, Ptr{UInt8}, Ptr{UInt8}, Cint, Cdouble, Ptr{UInt8}) s cs(name) opt(of) opt(statistic) opt(method) (q === nothing ? 0 : 1) something(q, 0.0) opt(with_respect_to)
    return nothing
end

"""    set_component!(study, name, vector, axis)    Names a field's vector and its component axis, "x", "y" or "z"; two `nothing`s clear both."""
function set_component!(s::Study, name, vector, axis)
    @call gamut_exchange_set_component (Ptr{Cvoid}, Cstring, Ptr{UInt8}, Ptr{UInt8}) s cs(name) opt(vector) opt(axis)
    return nothing
end

"""
    add_row_label!(study, name, role, categories, codes)

One category per row, after the rows: `codes[r]` is the 0-based position
of row `r`'s entry in the ordered vector or tuple `categories`. Role
"group", "split", "status", or for a category "categorical", "design" or
"condition" where it was set and "result" where it was found. The codes are an `Int32` or
`Int64` vector, the width stored. A contract layout gives its dictionary
and no codes, `Int32[]` or `Int64[]`.
"""
function add_row_label!(s::Study, name, role, categories, codes)
    c = label_codes(codes, "$name codes")
    strs, ptrs = ordered(categories, "$name categories")
    GC.@preserve strs begin
        @call gamut_exchange_add_row_label (Ptr{Cvoid}, Cstring, Cstring, Ptr{Ptr{UInt8}}, Int64, Cint, Ptr{Cvoid}, Int64) s cs(name) cs(role) ptrs length(ptrs) DTYPE[eltype(c)] c length(c)
    end
    return nothing
end

"""
    add_mesh_label!(study, name, support, dimension, codes; categories=nothing)

One code per stored site (`dimension` "sites") or cell ("cells") of a
support, in its order (catalog order on a changing support), an `Int32` or
`Int64` vector, the width stored.
Without `categories` each code is a signed identifier; with an ordered
vector or tuple of them, a 0-based position in it.
"""
function add_mesh_label!(s::Study, name, support, dimension, codes; categories=nothing)
    dimension in ("sites", "cells") ||
        throw(GamutError("", "$name: dimension \"sites\" or \"cells\" is required, not $(repr(dimension))"))
    c = label_codes(codes, "$name codes")
    strs, ptrs = categories === nothing ? (String[], Ptr{UInt8}[]) : ordered(categories, "$name categories")
    categories === nothing || !isempty(ptrs) ||
        throw(GamutError("", "$name: give at least one category, or omit categories for signed identifiers"))
    GC.@preserve strs begin
        @call gamut_exchange_add_mesh_label (Ptr{Cvoid}, Cstring, Cstring, Cint, Ptr{Ptr{UInt8}}, Int64, Cint, Ptr{Cvoid}, Int64) s cs(name) cs(support) ROLE_CODES[dimension] ptrs length(ptrs) DTYPE[eltype(c)] c length(c)
    end
    return nothing
end

"""    set_generalisation_group!(study, label)    Names a group row label as the study's generalisation group; `nothing` clears it."""
set_generalisation_group!(s::Study, label) =
    (@call gamut_exchange_set_generalisation_group (Ptr{Cvoid}, Ptr{UInt8}) s opt(label); nothing)

"""    set_run_group!(study, name, label)    Names a group row label as a time input's run group; `nothing` clears it."""
set_run_group!(s::Study, name, label) =
    (@call gamut_exchange_set_run_group (Ptr{Cvoid}, Cstring, Ptr{UInt8}) s cs(name) opt(label); nothing)

"""
    add_correspondence!(study, name, from_support, to_support, from_sites, to_sites)

The claim that site `from_sites[k]` of `from_support` is site `to_sites[k]`
of `to_support`, Int64 site IDs paired by position, in the order given.
"""
function add_correspondence!(s::Study, name, from_support, to_support, from_sites, to_sites)
    from, to = ids_of(from_sites, "$name from site IDs"), ids_of(to_sites, "$name to site IDs")
    length(from) == length(to) ||
        throw(GamutError("", "$name: $(length(from)) from site IDs and $(length(to)) to site IDs given; " *
                             "each pair holds one of each"))
    @call gamut_exchange_add_correspondence (Ptr{Cvoid}, Cstring, Cstring, Cstring, Ptr{Int64}, Ptr{Int64}, Int64) s cs(name) cs(from_support) cs(to_support) from to length(from)
    return nothing
end

# --- new files ----------------------------------------------------------------------------

"""
    Exchange.create(study, path; for_reader=nothing, compression=nothing, shuffle=nothing)

Publishes the study at a new path. `for_reader` "3.0" writes a file that
Gamut 3.0 opens, uncompressed; `compression` is the gzip level 0 to 9, 4
unless given. Returns the core's notice after
publication ("" when it has none); a failure raises and publishes nothing.
"""
function create(s::Study, path::AbstractString; for_reader=nothing, compression=nothing, shuffle=nothing)
    err = with_options(; for_reader, compression, shuffle) do o
        @call gamut_exchange_create_with (Ptr{Cvoid}, Cstring, Ptr{Cvoid}) s cs(path) o
    end
    return notice(err)
end

"""
    Exchange.create_revision(base, batch, revision, path; for_reader=nothing, compression=nothing, shuffle=nothing)

Publishes revision `revision` of `base` at a new path: its rows, then the
rows of `batch`, a study of the same declarations without an identity.
Returns `(appended, notice)`, the rows `batch` added and the core's notice
after publication; a failure raises and publishes nothing. Neither study
changes.
"""
function create_revision(base::Study, batch::Study, revision, path::AbstractString; for_reader=nothing,
                         compression=nothing, shuffle=nothing)
    appended = Ref{Int64}(-1)
    err = with_options(; for_reader, compression, shuffle) do o
        @call gamut_exchange_create_revision_with (Ptr{Cvoid}, Ptr{Cvoid}, Int64, Cstring, Ptr{Cvoid}, Ref{Int64}) base batch int64(revision, "revision") cs(path) o appended
    end
    return (appended=appended[], notice=notice(err))
end

"""
    Exchange.add_results(base, results, revision, path; belong=false, missing=nothing, status=Dict(),
                         for_reader=nothing, compression=nothing, shuffle=nothing)

Publishes revision `revision` of `base` at a new path with the results that
another study, `results`, holds for some of its rows: quantities
`base` lacks, and values it is missing. Nothing it holds changes. `results`
names the study it was computed from in the text "computed_from_version_id";
without it, `belong=true` is your word for it. `missing`, a reason code such
as `NOT_OBSERVED`, says why a new quantity misses the rows `results` lacks.
`status` gives rows of `results` another category of the status label.

Returns `(values, repeated, compared, status, notice)`: how many values `base` did
not have, how many it had and was given again, how many inputs and row labels both
hold, which agree (with none, only the row IDs say that a result is in its row),
and the category of the status label for each row of `results`, or `nothing` without such a label. A row
that was filled in can still say that it failed.
"""
function add_results(base::Study, results::Study, revision, path::AbstractString; belong=false, missing=nothing,
                     status=Dict{Int64,String}(), for_reader=nothing, compression=nothing, shuffle=nothing)
    changed = collect(Int64, keys(status))
    strs, ptrs = ordered([status[row] for row in changed], "status categories")
    added, repeated, compared = Ref{Int64}(0), Ref{Int64}(0), Ref{Int64}(0)
    err = with_options(; for_reader, compression, shuffle) do o
        GC.@preserve strs begin
            @call gamut_exchange_add_results (Ptr{Cvoid}, Ptr{Cvoid}, Int64, Cstring, Cint, Cint, Ptr{Int64}, Ptr{Ptr{UInt8}}, Int64, Ptr{Cvoid}, Ref{Int64}, Ref{Int64}, Ref{Int64}) base results int64(revision, "revision") cs(path) belong something(missing, 0) changed ptrs length(changed) o added repeated compared
        end
    end
    now = nothing
    for name in names(base, ROW_LABELS)
        label = row_label(base, name)
        label.role == "status" || continue
        category = Dict(zip(rows(base), (label.categories[c+1] for c in label.codes)))
        merge!(category, status)
        now = Dict(row => category[row] for row in rows(results))
    end
    return (values=added[], repeated=repeated[], compared=compared[], status=now, notice=notice(err))
end

# An operation's numbers, an empty dictionary as C_NULL.
tree(numbers::AbstractDict) = isempty(numbers) ? C_NULL : GamutFile.to_tree(numbers; bytes=true)

"""
    create_contract(layout, model_id, revision, operations, path; parent=nothing, for_reader=nothing, compression=nothing, shuffle=nothing)

Publishes a model contract at a new path. The study `layout`, without rows
or identity, declares the quantities, and each `Operation` binds
them by name. Returns the core's notice after publication.
"""
function create_contract(layout::Study, model_id, revision, operations, path::AbstractString; parent=nothing,
                         for_reader=nothing, compression=nothing, shuffle=nothing)
    operations isa Union{AbstractVector,Tuple} && all(op -> op isa Operation, operations) ||
        throw(GamutError("", "operations: an ordered vector of Operation values is required"))
    keep, trees, ops = Any[], Ptr{Cvoid}[], COperation[]
    try
        for op in operations
            name, type = cs(op.name), cs(op.type)
            description = op.repr === nothing ? nothing : cs(op.repr)
            inputs = ordered(op.inputs, "$(op.name) inputs")
            results = ordered(first.(op.results), "$(op.name) results")
            outputs = ordered(last.(op.results), "$(op.name) outputs")
            t = tree(something(op.numbers, Dict{String,Any}()))
            t == C_NULL || push!(trees, t)
            push!(keep, name, type, description, inputs, results, outputs)
            push!(ops, COperation(pointer(name), pointer(type),
                                  description === nothing ? C_NULL : pointer(description),
                                  pointer(inputs[2]), length(inputs[2]), pointer(results[2]),
                                  pointer(outputs[2]), length(results[2]), t))
        end
        id = cs(model_id)
        spec = Ref(CContractSpec(handle(layout), pointer(id), int64(revision, "revision"),
                                 parent === nothing ? 0 : 1, parent === nothing ? 0 : int64(parent, "parent"),
                                 pointer(ops), length(ops)))
        err = GC.@preserve layout keep ops id begin
            with_options(; for_reader, compression, shuffle) do o
                @call gamut_exchange_create_contract_with (Ref{CContractSpec}, Cstring, Ptr{Cvoid}) spec cs(path) o
            end
        end
        return notice(err)
    finally
        for t in trees
            ccall(GamutFile.sym(:gamut_tree_free), Cvoid, (Ptr{Cvoid},), t)
        end
    end
end

# --- inspecting ---------------------------------------------------------------------------

"""    text(study, key)    "file_id", "marking", "title", ..., "format_version", "version_id", "created" or "writer"; `nothing` when absent."""
function text(s::Study, key)
    buf, n, present = zeros(UInt8, TEXT_SIZE), Ref{Csize_t}(0), Ref{Cint}(0)
    @call gamut_exchange_get_text (Ptr{Cvoid}, Cstring, Ptr{UInt8}, Csize_t, Ref{Csize_t}, Ref{Cint}) s cs(key) buf TEXT_SIZE n present
    return present[] == 0 ? nothing : String(buf[1:n[]])
end

"""    display_name(study, name)    The name for people of an object, or `nothing`."""
function display_name(s::Study, name)
    buf, n, present = zeros(UInt8, DISPLAY_SIZE), Ref{Csize_t}(0), Ref{Cint}(0)
    @call gamut_exchange_display_name (Ptr{Cvoid}, Cstring, Ptr{UInt8}, Csize_t, Ref{Csize_t}, Ref{Cint}) s cs(name) buf DISPLAY_SIZE n present
    return present[] == 0 ? nothing : String(buf[1:n[]])
end

"""    description(study, name)    What an object is, in the producer's words, or `nothing`."""
function description(s::Study, name)
    buf, n, present = zeros(UInt8, DESCRIPTION_SIZE), Ref{Csize_t}(0), Ref{Cint}(0)
    @call gamut_exchange_description (Ptr{Cvoid}, Cstring, Ptr{UInt8}, Csize_t, Ref{Csize_t}, Ref{Cint}) s cs(name) buf DESCRIPTION_SIZE n present
    return present[] == 0 ? nothing : String(buf[1:n[]])
end

"""    notes(study)    The public notes. The marking is `text(study, "marking")`."""
function notes(s::Study)
    count = Ref{Int64}(0)
    @call gamut_exchange_note_count (Ptr{Cvoid}, Ref{Int64}) s count
    key, value = zeros(UInt8, NAME_SIZE), zeros(UInt8, TEXT_SIZE)
    kind, integer, number = Ref{Cint}(0), Ref{Int64}(0), Ref{Cdouble}(0)
    out = Dict{String,Any}()
    for i in 0:count[]-1
        @call gamut_exchange_note_at (Ptr{Cvoid}, Int64, Ptr{UInt8}, Csize_t, Ref{Cint}, Ptr{UInt8}, Csize_t, Ref{Int64}, Ref{Cdouble}) s i key NAME_SIZE kind value TEXT_SIZE integer number
        out[from_buffer(key)] = kind[] == NOTE_TEXT ? from_buffer(value) :
                                kind[] == NOTE_INT64 ? integer[] :
                                kind[] == NOTE_FLOAT64 ? number[] :
                                throw(GamutError("", "unknown public note kind $(kind[]). " *
                                                     GamutFile.fix()))
    end
    return out
end

"""    revision(study)    `(revision, parent)`, each `nothing` when absent."""
function revision(s::Study)
    has, rev, has_parent, parent = Ref{Cint}(0), Ref{Int64}(0), Ref{Cint}(0), Ref{Int64}(0)
    @call gamut_exchange_get_revision (Ptr{Cvoid}, Ref{Cint}, Ref{Int64}, Ref{Cint}, Ref{Int64}) s has rev has_parent parent
    return (has[] == 0 ? nothing : rev[], has_parent[] == 0 ? nothing : parent[])
end

function row_count(s::Study)
    n = Ref{Int64}(0)
    @call gamut_exchange_rows (Ptr{Cvoid}, Ptr{Int64}, Int64, Ref{Int64}) s C_NULL 0 n
    return n[]
end

"""    rows(study)    The Int64 row IDs in stored order."""
function rows(s::Study)
    ids, n = Vector{Int64}(undef, row_count(s)), Ref{Int64}(0)
    @call gamut_exchange_rows (Ptr{Cvoid}, Ptr{Int64}, Int64, Ref{Int64}) s ids length(ids) n
    return ids
end

"""    names(study, what)    The names of the SUPPORTS, QUANTITIES, CORRESPONDENCES, AXES, ROW_LABELS or MESH_LABELS."""
function names(s::Study, what::Integer)
    what in (SUPPORTS, QUANTITIES, CORRESPONDENCES, AXES, ROW_LABELS, MESH_LABELS) ||
        throw(GamutError("", "names lists SUPPORTS, QUANTITIES, CORRESPONDENCES, AXES, ROW_LABELS or " *
                             "MESH_LABELS, not $what"))
    n, buf, out = Ref{Int64}(0), zeros(UInt8, NAME_SIZE), String[]
    @call gamut_exchange_count (Ptr{Cvoid}, Cint, Ref{Int64}) s what n
    for i in 0:n[]-1
        if what == SUPPORTS
            @call gamut_exchange_support_info (Ptr{Cvoid}, Int64, Ptr{UInt8}, Csize_t, Ptr{UInt8}, Csize_t, Ptr{Cint}, Ptr{Int64}, Ptr{Int64}, Ptr{Int64}) s i buf NAME_SIZE C_NULL 0 C_NULL C_NULL C_NULL C_NULL
        elseif what == QUANTITIES
            @call gamut_exchange_quantity_info (Ptr{Cvoid}, Int64, Ptr{UInt8}, Csize_t, Ptr{UInt8}, Csize_t, Ptr{UInt8}, Csize_t, Ptr{Int64}, Ptr{Int64}) s i buf NAME_SIZE C_NULL 0 C_NULL 0 C_NULL C_NULL
        elseif what == ROW_LABELS
            @call gamut_exchange_row_label (Ptr{Cvoid}, Int64, Ptr{UInt8}, Csize_t, Ptr{UInt8}, Csize_t, Ptr{Int64}, Ptr{Cint}, Ptr{Int64}) s i buf NAME_SIZE C_NULL 0 C_NULL C_NULL C_NULL
        elseif what == MESH_LABELS
            @call gamut_exchange_mesh_label (Ptr{Cvoid}, Int64, Ptr{UInt8}, Csize_t, Ptr{UInt8}, Csize_t, Ptr{Cint}, Ptr{Int64}, Ptr{Cint}, Ptr{Int64}) s i buf NAME_SIZE C_NULL 0 C_NULL C_NULL C_NULL C_NULL
        elseif what == CORRESPONDENCES
            @call gamut_exchange_correspondence (Ptr{Cvoid}, Int64, Ptr{UInt8}, Csize_t, Ptr{UInt8}, Csize_t, Ptr{UInt8}, Csize_t, Ptr{Int64}) s i buf NAME_SIZE C_NULL 0 C_NULL 0 C_NULL
        else
            @call gamut_exchange_axis (Ptr{Cvoid}, Int64, Ptr{UInt8}, Csize_t, Ptr{Cint}, Ptr{UInt8}, Csize_t, Ptr{Int64}) s i buf NAME_SIZE C_NULL C_NULL 0 C_NULL
        end
        push!(out, from_buffer(buf))
    end
    return out
end

function find(s::Study, what, name)
    i = Ref{Int64}(0)
    @call gamut_exchange_find (Ptr{Cvoid}, Cint, Cstring, Ref{Int64}) s what cs(name) i
    return i[]
end

function rank_of(s::Study, i)
    rank = Ref{Int64}(0)
    @call gamut_exchange_quantity_info (Ptr{Cvoid}, Int64, Ptr{UInt8}, Csize_t, Ptr{UInt8}, Csize_t, Ptr{UInt8}, Csize_t, Ref{Int64}, Ptr{Int64}) s i C_NULL 0 C_NULL 0 C_NULL 0 rank C_NULL
    return rank[]
end

function type_at(s::Study, i)
    code = Ref{Cint}(0)
    @call gamut_exchange_quantity_dtype (Ptr{Cvoid}, Int64, Ref{Cint}) s i code
    haskey(TYPES, Int(code[])) ||
        throw(GamutError("", "unknown element type $(code[]). $(GamutFile.fix())"))
    return TYPES[Int(code[])]
end

"""    dtype(study, name)    The element type a quantity stores: Float64, Float32 or Int64."""
dtype(s::Study, name) = type_at(s, find(s, QUANTITIES, name))

"""
    describe(study, name)

`(units, support, dimensions)` of any quantity: `support` is `nothing`
without one, and each dimension is `(role, name, extent)`, role "row",
"sites", "cells", "axis", "samples" or "cell_samples", in stored order.
"""
function describe(s::Study, name)
    i = find(s, QUANTITIES, name)
    units, support, rank = zeros(UInt8, NAME_SIZE), zeros(UInt8, NAME_SIZE), Ref{Int64}(0)
    @call gamut_exchange_quantity_info (Ptr{Cvoid}, Int64, Ptr{UInt8}, Csize_t, Ptr{UInt8}, Csize_t, Ptr{UInt8}, Csize_t, Ref{Int64}, Ptr{Int64}) s i C_NULL 0 units NAME_SIZE support NAME_SIZE rank C_NULL
    function dimension(d)
        role, dim, extent = Ref{Cint}(0), zeros(UInt8, NAME_SIZE), Ref{Int64}(0)
        @call gamut_exchange_quantity_dimension (Ptr{Cvoid}, Int64, Int64, Ref{Cint}, Ptr{UInt8}, Csize_t, Ref{Int64}) s i d role dim NAME_SIZE extent
        return (ROLES[Int(role[])], from_buffer(dim), extent[])
    end
    on = from_buffer(support)
    return (units=from_buffer(units), support=isempty(on) ? nothing : on,
            dimensions=Tuple{String,String,Int64}[dimension(d) for d in 0:rank[]-1])
end

"""    input(study, name)    `(role, bounds)` of a declared input, bounds `(lower, upper)` or `nothing`; else `nothing`."""
function input(s::Study, name)
    declared, limited = Ref{Cint}(0), Ref{Cint}(0)
    role, lower, upper = zeros(UInt8, NAME_SIZE), Ref{Cdouble}(0), Ref{Cdouble}(0)
    @call gamut_exchange_quantity_input (Ptr{Cvoid}, Int64, Ref{Cint}, Ptr{UInt8}, Csize_t, Ref{Cint}, Ref{Cdouble}, Ref{Cdouble}) s find(s, QUANTITIES, name) declared role NAME_SIZE limited lower upper
    declared[] == 0 && return nothing
    return (from_buffer(role), limited[] == 0 ? nothing : (lower[], upper[]))
end

"""    is_result(study, name)    Whether the file says that a quantity is a result; `false` where it does not say."""
function is_result(s::Study, name)
    result = Ref{Cint}(0)
    @call gamut_exchange_quantity_is_result (Ptr{Cvoid}, Int64, Ref{Cint}) s find(s, QUANTITIES, name) result
    return result[] != 0
end

"""    round_bits(study, name)    The BitRound mantissa count declared for a result, or `nothing`."""
function round_bits(s::Study, name)
    present, bits = Ref{Cint}(0), Ref{Int64}(0)
    @call gamut_exchange_quantity_round_bits (Ptr{Cvoid}, Int64, Ref{Cint}, Ref{Int64}) s find(s, QUANTITIES, name) present bits
    return present[] == 0 ? nothing : bits[]
end

"""
    relation(study, name)

`(of, statistic, q, method, with_respect_to)` of the relation a quantity
declares, each part `nothing` when not declared, or `nothing` without one.
"""
function relation(s::Study, name)
    present, has_q, q = Ref{Cint}(0), Ref{Cint}(0), Ref{Cdouble}(0)
    of, statistic, wrt = (zeros(UInt8, NAME_SIZE) for _ in 1:3)
    method = zeros(UInt8, DISPLAY_SIZE)
    @call gamut_exchange_quantity_relation (Ptr{Cvoid}, Int64, Ref{Cint}, Ptr{UInt8}, Csize_t, Ptr{UInt8}, Csize_t, Ptr{UInt8}, Csize_t, Ref{Cint}, Ref{Cdouble}, Ptr{UInt8}, Csize_t) s find(s, QUANTITIES, name) present of NAME_SIZE statistic NAME_SIZE method DISPLAY_SIZE has_q q wrt NAME_SIZE
    present[] == 0 && return nothing
    # C writes "" for a part not declared; the core never holds an empty one.
    part(buf) = (t = from_buffer(buf); isempty(t) ? nothing : t)
    return (of=from_buffer(of), statistic=part(statistic), q=has_q[] == 0 ? nothing : q[], method=part(method),
            with_respect_to=part(wrt))
end

"""    component(study, name)    `(vector, axis)` of a field's vector component, or `nothing`."""
function component(s::Study, name)
    present, vector, axis = Ref{Cint}(0), zeros(UInt8, NAME_SIZE), zeros(UInt8, NAME_SIZE)
    @call gamut_exchange_quantity_component (Ptr{Cvoid}, Int64, Ref{Cint}, Ptr{UInt8}, Csize_t, Ptr{UInt8}, Csize_t) s find(s, QUANTITIES, name) present vector NAME_SIZE axis NAME_SIZE
    return present[] == 0 ? nothing : (vector=from_buffer(vector), axis=from_buffer(axis))
end

"""    run_group(study, name)    The group row label a time input names as its run group, or `nothing`."""
function run_group(s::Study, name)
    present, label = Ref{Cint}(0), zeros(UInt8, NAME_SIZE)
    @call gamut_exchange_quantity_run_group (Ptr{Cvoid}, Int64, Ref{Cint}, Ptr{UInt8}, Csize_t) s find(s, QUANTITIES, name) present label NAME_SIZE
    return present[] == 0 ? nothing : from_buffer(label)
end

"""    generalisation_group(study)    The group row label the study names as its generalisation group, or `nothing`."""
function generalisation_group(s::Study)
    present, label = Ref{Cint}(0), zeros(UInt8, NAME_SIZE)
    @call gamut_exchange_get_generalisation_group (Ptr{Cvoid}, Ref{Cint}, Ptr{UInt8}, Csize_t) s present label NAME_SIZE
    return present[] == 0 ? nothing : from_buffer(label)
end

"""
    correspondence(study, name)

`(from_support, to_support, from_sites, to_sites)` of a correspondence, its
Int64 site ID pairs in stored order.
"""
function correspondence(s::Study, name)
    i = find(s, CORRESPONDENCES, name)
    from, to, n = zeros(UInt8, NAME_SIZE), zeros(UInt8, NAME_SIZE), Ref{Int64}(0)
    @call gamut_exchange_correspondence (Ptr{Cvoid}, Int64, Ptr{UInt8}, Csize_t, Ptr{UInt8}, Csize_t, Ptr{UInt8}, Csize_t, Ref{Int64}) s i C_NULL 0 from NAME_SIZE to NAME_SIZE n
    from_sites, to_sites = Vector{Int64}(undef, n[]), Vector{Int64}(undef, n[])
    @call gamut_exchange_correspondence_pairs (Ptr{Cvoid}, Int64, Ptr{Int64}, Ptr{Int64}, Int64) s i from_sites to_sites n[]
    return (from_support=from_buffer(from), to_support=from_buffer(to), from_sites=from_sites, to_sites=to_sites)
end

"""    constant(study, name)    A constant's one value in its stored type."""
function constant(s::Study, name)
    i = find(s, QUANTITIES, name)
    rank_of(s, i) == 0 || throw(GamutError("", "$name has dimensions; read it with block"))
    T = type_at(s, i)
    v = Vector{T}(undef, 1)
    @call gamut_exchange_quantity_typed_values (Ptr{Cvoid}, Int64, Cint, Ptr{Cvoid}, Int64, Ptr{UInt8}, Int64, Ptr{Int64}, Ptr{Int64}) s i DTYPE[T] v 1 C_NULL 0 C_NULL C_NULL
    return v[1]
end

"""
    support(study, name)

`(units, site_ids, points)` of a fixed support, points sites × dimensions.
It leaves out the cells of a mesh: `geometry` gives sites, points and cells
together, for a support of any kind.
`support_info` names the kind of any support: read a moving one with
`moving_support`, a changing one with `catalog`, and one whose positions are
fields with `position_field_support`.
"""
function support(s::Study, name)
    i = find(s, SUPPORTS, name)
    units, n, dims = zeros(UInt8, NAME_SIZE), Ref{Int64}(0), Ref{Int64}(0)
    @call gamut_exchange_support (Ptr{Cvoid}, Int64, Ptr{UInt8}, Csize_t, Ptr{UInt8}, Csize_t, Ref{Int64}) s i C_NULL 0 units NAME_SIZE n
    @call gamut_exchange_support_dimensions (Ptr{Cvoid}, Int64, Ref{Int64}) s i dims
    ids, points = Vector{Int64}(undef, n[]), Vector{Float64}(undef, dims[] * n[])
    @call gamut_exchange_support_sites_nd (Ptr{Cvoid}, Int64, Int64, Ptr{Int64}, Int64, Ptr{Float64}, Int64) s i dims[] ids length(ids) points length(points)
    return (units=from_buffer(units), site_ids=ids, points=GamutFile.from_c_order(points, [n[], dims[]]))
end

function support_at(s::Study, i)
    units, kind = zeros(UInt8, NAME_SIZE), Ref{Cint}(0)
    instances, sites, samples, dims = Ref{Int64}(0), Ref{Int64}(0), Ref{Int64}(0), Ref{Int64}(0)
    @call gamut_exchange_support_info (Ptr{Cvoid}, Int64, Ptr{UInt8}, Csize_t, Ptr{UInt8}, Csize_t, Ref{Cint}, Ref{Int64}, Ref{Int64}, Ref{Int64}) s i C_NULL 0 units NAME_SIZE kind instances sites samples
    @call gamut_exchange_support_dimensions (Ptr{Cvoid}, Int64, Ref{Int64}) s i dims
    haskey(SUPPORT_KINDS, Int(kind[])) ||
        throw(GamutError("", "unknown support kind $(kind[]). $(GamutFile.fix())"))
    return (kind=SUPPORT_KINDS[Int(kind[])], units=from_buffer(units), instances=instances[], sites=sites[],
            samples=samples[], dimensions=dims[])
end

"""
    support_info(study, name)

`(kind, units, instances, sites, samples, dimensions)` of any support:
kind "fixed", "moving", "changing" or "position_fields", its stored instances
(on a moving or changing support alone) and site IDs, the sites its rows select in all (on a
changing support alone), and the coordinates per site.
"""
support_info(s::Study, name) = support_at(s, find(s, SUPPORTS, name))

"""    support_group(study, name)    The row label whose codes are the instance IDs the rows of a moving or changing support select, or `nothing`."""
function support_group(s::Study, name)
    has, group = Ref{Cint}(0), zeros(UInt8, NAME_SIZE)
    @call gamut_exchange_support_group (Ptr{Cvoid}, Int64, Ref{Cint}, Ptr{UInt8}, Csize_t) s find(s, SUPPORTS, name) has group NAME_SIZE
    return has[] == 0 ? nothing : from_buffer(group)
end

"""
    moving_support(study, name)

`(units, instance_ids, site_ids, points, selectors, group)` of a moving
support: points `instances × sites × dimensions`, and row `r` takes the
positions at the 0-based catalog position `selectors[r]`. `group` is
`nothing` without one.
"""
function moving_support(s::Study, name)
    i = find(s, SUPPORTS, name)
    about = support_at(s, i)
    dims = about.dimensions
    # The core refuses any other kind before buffers are sized for it.
    @call gamut_exchange_moving_support (Ptr{Cvoid}, Int64, Int64, Ptr{Int64}, Int64, Ptr{Int64}, Int64, Ptr{Float64}, Int64, Ptr{Int64}, Int64, Ptr{Cint}, Ptr{UInt8}, Csize_t) s i dims C_NULL 0 C_NULL 0 C_NULL 0 C_NULL 0 C_NULL C_NULL 0
    instances, sites = Vector{Int64}(undef, about.instances), Vector{Int64}(undef, about.sites)
    points = Vector{Float64}(undef, about.instances * about.sites * dims)
    selectors = Vector{Int64}(undef, row_count(s))
    has, group = Ref{Cint}(0), zeros(UInt8, NAME_SIZE)
    @call gamut_exchange_moving_support (Ptr{Cvoid}, Int64, Int64, Ptr{Int64}, Int64, Ptr{Int64}, Int64, Ptr{Float64}, Int64, Ptr{Int64}, Int64, Ref{Cint}, Ptr{UInt8}, Csize_t) s i dims instances length(instances) sites length(sites) points length(points) selectors length(selectors) has group NAME_SIZE
    return (units=about.units, instance_ids=instances, site_ids=sites,
            points=GamutFile.from_c_order(points, [about.instances, about.sites, dims]), selectors=selectors,
            group=has[] == 0 ? nothing : from_buffer(group))
end

"""
    position_field_support(study, name)

`(units, dimensions, vector, site_ids, reference)` of a support whose positions
are the components of `vector`. `reference`, sites × dimensions, is a shape to
compare with and no row's geometry, or `nothing`. `geometry(study, name;
row=...)` gives the shape of a row.
"""
function position_field_support(s::Study, name)
    i = find(s, SUPPORTS, name)
    about = support_at(s, i)
    has, vector = Ref{Cint}(0), zeros(UInt8, NAME_SIZE)
    # The core refuses any other kind before buffers are sized for it.
    @call gamut_exchange_position_field_support (Ptr{Cvoid}, Int64, Int64, Ptr{UInt8}, Csize_t, Ptr{Int64}, Int64, Ref{Cint}, Ptr{Float64}, Int64) s i about.dimensions vector NAME_SIZE C_NULL 0 has C_NULL 0
    sites, points = Vector{Int64}(undef, about.sites), Vector{Float64}(undef, has[] == 0 ? 0 : about.sites * about.dimensions)
    @call gamut_exchange_position_field_support (Ptr{Cvoid}, Int64, Int64, Ptr{UInt8}, Csize_t, Ptr{Int64}, Int64, Ref{Cint}, Ptr{Float64}, Int64) s i about.dimensions C_NULL 0 sites length(sites) has (has[] == 0 ? C_NULL : points) length(points)
    return (units=about.units, dimensions=about.dimensions, vector=from_buffer(vector), site_ids=sites,
            reference=has[] == 0 ? nothing : GamutFile.from_c_order(points, [about.sites, about.dimensions]))
end

"""
    geometry(study, name; row=nothing, instance=nothing)

`(instance, site_ids, points, cells)`: the sites, points (sites × dimensions)
and cells of a support that one row has, or of one instance of its catalog,
read alone. A fixed support takes neither and has instance `nothing`. Where the
positions are fields, give the row; one with a missing position is refused. `cells`
is `(ids, types, offsets, node_ids)` with offsets from 0, or `nothing`.
"""
function geometry(s::Study, name; row=nothing, instance=nothing)
    i = find(s, SUPPORTS, name)
    about = support_at(s, i)
    at = Ref{Int64}(0)
    if about.kind == "position_fields"
        row !== nothing && instance === nothing ||
            throw(GamutError("", "$name takes its positions from fields and has no instances: give a row"))
        ids, points = Vector{Int64}(undef, about.sites), Vector{Float64}(undef, about.sites * about.dimensions)
        # The site IDs alone: a damaged reference shape is none of the row's.
        @call gamut_exchange_position_field_support (Ptr{Cvoid}, Int64, Int64, Ptr{UInt8}, Csize_t, Ptr{Int64}, Int64, Ptr{Cint}, Ptr{Float64}, Int64) s i about.dimensions C_NULL 0 ids length(ids) C_NULL C_NULL 0
        @call gamut_exchange_row_positions (Ptr{Cvoid}, Int64, Int64, Int64, Ptr{Float64}, Int64) s i int64(row, "row") about.dimensions points length(points)
        return (instance=nothing, site_ids=ids, points=GamutFile.from_c_order(points, [about.sites, about.dimensions]),
                cells=cells(s, name))
    end
    if about.kind == "fixed"
        instance === row === nothing ||
            throw(GamutError("", "$name is a fixed support, the same for every row: give neither a row nor an instance"))
    elseif (row === nothing) == (instance === nothing)
        throw(GamutError("", "$name is a $(about.kind) support: give either a row or an instance"))
    elseif row !== nothing
        @call gamut_exchange_row_instances (Ptr{Cvoid}, Int64, Ref{Int64}, Int64, Ref{Int64}, Int64) s i Ref(int64(row, "row")) 1 at 1
    else
        at[] = int64(instance, "instance")
    end
    sites, n, refs = Ref{Int64}(0), Ref{Int64}(0), Ref{Int64}(0)
    @call gamut_exchange_instance_info (Ptr{Cvoid}, Int64, Int64, Ref{Int64}, Ref{Int64}, Ref{Int64}) s i at[] sites n refs
    has = Ref{Cint}(n[] > 0)
    if about.kind == "changing"
        @call gamut_exchange_changing_cell_info (Ptr{Cvoid}, Int64, Ref{Cint}, Ptr{Int64}, Ptr{Int64}, Ptr{Int64}) s i has C_NULL C_NULL C_NULL
    end
    ids, points = Vector{Int64}(undef, sites[]), Vector{Float64}(undef, sites[] * about.dimensions)
    own = (ids=Vector{Int64}(undef, n[]), types=Vector{UInt8}(undef, n[]), offsets=zeros(Int64, n[] + 1),
           node_ids=Vector{Int64}(undef, refs[]))
    @call gamut_exchange_instance (Ptr{Cvoid}, Int64, Int64, Int64, Ptr{Int64}, Int64, Ptr{Float64}, Int64, Ptr{Int64}, Ptr{UInt8}, Int64, Ptr{Int64}, Int64, Ptr{Int64}, Int64) s i at[] about.dimensions ids length(ids) points length(points) own.ids own.types n[] own.offsets n[]+1 own.node_ids refs[]
    return (instance=about.kind == "fixed" ? nothing : at[], site_ids=ids,
            points=GamutFile.from_c_order(points, [sites[], about.dimensions]),
            cells=has[] == 0 ? nothing : own)
end

"""
    catalog(study, name)

`(units, instance_ids, geometry, site_ids, points)` of a changing support
in catalog order, as `add_changing_support!` takes them: the `k`th
instance holds the sites `geometry[k]` to `geometry[k + 1] - 1`, points
sites × dimensions.
"""
function catalog(s::Study, name)
    i = find(s, SUPPORTS, name)
    about = support_at(s, i)
    ids, geometry = Vector{Int64}(undef, about.instances), Vector{Int64}(undef, about.instances + 1)
    sites, points = Vector{Int64}(undef, about.sites), Vector{Float64}(undef, about.sites * about.dimensions)
    @call gamut_exchange_support_catalog_nd (Ptr{Cvoid}, Int64, Int64, Ptr{Int64}, Int64, Ptr{Int64}, Int64, Ptr{Int64}, Int64, Ptr{Float64}, Int64) s i about.dimensions ids length(ids) geometry length(geometry) sites length(sites) points length(points)
    return (units=about.units, instance_ids=ids, geometry=geometry, site_ids=sites,
            points=GamutFile.from_c_order(points, [about.sites, about.dimensions]))
end

"""
    selection(study, support, rows)

`(instance_ids, row_offsets)` of the rows whose IDs `rows` holds, in that
order, on a changing support, even one that holds no field: the `k`th row
selects instance `instance_ids[k]`, whose sites are the 0-based samples
`row_offsets[k]` to `row_offsets[k + 1] - 1`. A field's block carries its
own offsets.
"""
function selection(s::Study, support, rows)
    r = ids_of(rows, "row IDs")
    ids, offsets = Vector{Int64}(undef, length(r)), Vector{Int64}(undef, length(r) + 1)
    @call gamut_exchange_support_selection (Ptr{Cvoid}, Int64, Ptr{Int64}, Int64, Ptr{Int64}, Int64, Ptr{Int64}, Int64, Ptr{Int64}) s find(s, SUPPORTS, support) r length(r) ids length(ids) offsets length(offsets) C_NULL
    return (instance_ids=ids, row_offsets=offsets)
end

"""    cells(study, support)    `(ids, types, offsets, node_ids)` of the cells of a support that is not changing, or `nothing`."""
function cells(s::Study, name)
    i = find(s, SUPPORTS, name)
    n, refs = Ref{Int64}(0), Ref{Int64}(0)
    @call gamut_exchange_cell_counts (Ptr{Cvoid}, Int64, Ref{Int64}, Ref{Int64}) s i n refs
    n[] == 0 && return nothing
    ids, types = Vector{Int64}(undef, n[]), Vector{UInt8}(undef, n[])
    offsets, nodes = Vector{Int64}(undef, n[] + 1), Vector{Int64}(undef, refs[])
    @call gamut_exchange_cells (Ptr{Cvoid}, Int64, Ptr{Int64}, Int64, Ptr{UInt8}, Int64, Ptr{Int64}, Int64, Ptr{Int64}, Int64) s i ids length(ids) types length(types) offsets length(offsets) nodes length(nodes)
    return (ids=ids, types=types, offsets=offsets, node_ids=nodes)
end

"""
    changing_cells(study, support)

`(instance_offsets, ids, types, offsets, node_ids)` of a changing
support's cells in catalog order, as `set_changing_cells!` takes them, or
`nothing` when it declares none.
"""
function changing_cells(s::Study, name)
    i = find(s, SUPPORTS, name)
    has, n, refs = Ref{Cint}(0), Ref{Int64}(0), Ref{Int64}(0)
    @call gamut_exchange_changing_cell_info (Ptr{Cvoid}, Int64, Ref{Cint}, Ref{Int64}, Ref{Int64}, Ptr{Int64}) s i has n refs C_NULL
    has[] == 0 && return nothing
    bounds = Vector{Int64}(undef, support_at(s, i).instances + 1)
    ids, types = Vector{Int64}(undef, n[]), Vector{UInt8}(undef, n[])
    offsets, nodes = Vector{Int64}(undef, n[] + 1), Vector{Int64}(undef, refs[])
    @call gamut_exchange_changing_cells (Ptr{Cvoid}, Int64, Ptr{Int64}, Int64, Ptr{Int64}, Int64, Ptr{UInt8}, Int64, Ptr{Int64}, Int64, Ptr{Int64}, Int64) s i bounds length(bounds) ids length(ids) types length(types) offsets length(offsets) nodes length(nodes)
    return (instance_offsets=bounds, ids=ids, types=types, offsets=offsets, node_ids=nodes)
end

"""
    axis(study, name)

`("coordinates", units, coordinates)`, `("labels", "", labels)` or
`("index", "", positions)`, the positions 1-based.
"""
function axis(s::Study, name)
    i = find(s, AXES, name)
    kind, units, n = Ref{Cint}(0), zeros(UInt8, NAME_SIZE), Ref{Int64}(0)
    @call gamut_exchange_axis (Ptr{Cvoid}, Int64, Ptr{UInt8}, Csize_t, Ref{Cint}, Ptr{UInt8}, Csize_t, Ref{Int64}) s i C_NULL 0 kind units NAME_SIZE n
    k = get(AXIS_KINDS, Int(kind[]), "")
    if k == "coordinates"
        positions = Vector{Float64}(undef, n[])
        @call gamut_exchange_axis_coordinates (Ptr{Cvoid}, Int64, Ptr{Float64}, Int64) s i positions length(positions)
    elseif k == "labels"
        label, len = zeros(UInt8, CATEGORY_SIZE), Ref{Csize_t}(0)
        positions = map(0:n[]-1) do p
            @call gamut_exchange_axis_label (Ptr{Cvoid}, Int64, Int64, Ptr{UInt8}, Csize_t, Ref{Csize_t}) s i p label CATEGORY_SIZE len
            String(label[1:len[]])
        end
    elseif k == "index"
        positions = collect(Int64, 1:n[])
    else
        throw(GamutError("", "unknown axis kind $(kind[]). $(GamutFile.fix())"))
    end
    return (k, from_buffer(units), positions)
end

"""
    row_label(study, name)

`(role, categories, codes)` of a row label: its ordered dictionary, unused
entries included, and one 0-based code per row in row order, in the
width stored, `Int32` or `Int64`.
"""
function row_label(s::Study, name)
    i = find(s, ROW_LABELS, name)
    role, n, dtype, count = zeros(UInt8, NAME_SIZE), Ref{Int64}(0), Ref{Cint}(0), Ref{Int64}(0)
    @call gamut_exchange_row_label (Ptr{Cvoid}, Int64, Ptr{UInt8}, Csize_t, Ptr{UInt8}, Csize_t, Ref{Int64}, Ref{Cint}, Ref{Int64}) s i C_NULL 0 role NAME_SIZE n dtype count
    categories = dictionary(n[]) do p, buf, len
        @call gamut_exchange_row_label_category (Ptr{Cvoid}, Int64, Int64, Ptr{UInt8}, Csize_t, Ref{Csize_t}) s i p buf CATEGORY_SIZE len
    end
    codes = Vector{code_type(dtype[])}(undef, count[])
    @call gamut_exchange_row_label_codes (Ptr{Cvoid}, Int64, Cint, Ptr{Cvoid}, Int64, Ptr{Int64}) s i dtype[] codes length(codes) C_NULL
    return (role=from_buffer(role), categories=categories, codes=codes)
end

"""
    mesh_label(study, name)

`(support, dimension, categories, codes)` of a mesh label: dimension
"sites" or "cells", the ordered dictionary or `nothing` for signed
identifiers, and one code per site or cell in the support's order, in the
width stored, `Int32` or `Int64`.
"""
function mesh_label(s::Study, name)
    i = find(s, MESH_LABELS, name)
    on, role, n, dtype, count = zeros(UInt8, NAME_SIZE), Ref{Cint}(0), Ref{Int64}(0), Ref{Cint}(0), Ref{Int64}(0)
    @call gamut_exchange_mesh_label (Ptr{Cvoid}, Int64, Ptr{UInt8}, Csize_t, Ptr{UInt8}, Csize_t, Ref{Cint}, Ref{Int64}, Ref{Cint}, Ref{Int64}) s i C_NULL 0 on NAME_SIZE role n dtype count
    categories = dictionary(n[]) do p, buf, len
        @call gamut_exchange_mesh_label_category (Ptr{Cvoid}, Int64, Int64, Ptr{UInt8}, Csize_t, Ref{Csize_t}) s i p buf CATEGORY_SIZE len
    end
    codes = Vector{code_type(dtype[])}(undef, count[])
    @call gamut_exchange_mesh_label_codes (Ptr{Cvoid}, Int64, Ptr{UInt8}, Cint, Cint, Ptr{Cvoid}, Int64, Ptr{Int64}) s i on role[] dtype[] codes length(codes) C_NULL
    return (support=from_buffer(on), dimension=ROLES[Int(role[])],
            categories=isempty(categories) ? nothing : categories, codes=codes)
end

"""
    block(study, name, rows; spans=nothing)

The values and reason codes of a row quantity or a node field on fixed or
moving sites, for the rows whose IDs `rows` holds, in that order. Each span
selects 1-based positions of one named dimension, `"band" => 2:3`. The
block keeps the quantity's rank and element type.
"""
block(s::Study, name, rows; spans=nothing) = read_block(s, name, :dense, nothing, rows, spans)

"""    cell_block(study, name, support, rows; spans=nothing)    As `block`, for a field on the cells of a fixed or moving support."""
cell_block(s::Study, name, support, rows; spans=nothing) = read_block(s, name, :cells, cs(support), rows, spans)

"""
    changing_block(study, name, support, rows; spans=nothing)

`(values, reasons, instance_ids, row_offsets)` of a node field on the
changing support `support`, for the rows whose IDs `rows` holds, in that
order, each with all its sampled sites: the `k`th row selects instance
`instance_ids[k]` and holds the 0-based samples `row_offsets[k]` to
`row_offsets[k + 1] - 1`, in its sites' catalog order. Spans select fixed
axes only. The block keeps the quantity's rank and element type.
"""
changing_block(s::Study, name, support, rows; spans=nothing) =
    read_block(s, name, :changing, cs(support), rows, spans)

"""    changing_cell_block(study, name, support, rows; spans=nothing)    As `changing_block`, for a field on a changing support's cells, with its own offsets in cell samples."""
changing_cell_block(s::Study, name, support, rows; spans=nothing) =
    read_block(s, name, :changing_cells, cs(support), rows, spans)

function read_block(s::Study, name, how::Symbol, on, rows, spans)
    r = ids_of(rows, "row IDs")
    i = find(s, QUANTITIES, name)
    T = type_at(s, i)
    extents = zeros(Int64, rank_of(s, i))
    keep, chosen = spans_of(spans, describe(s, name).dimensions)
    packed = how === :changing || how === :changing_cells
    function copy_block(values, n_values, reasons, n_reasons, ids, n_ids, offsets, n_offsets)
        if how === :cells
            @call gamut_exchange_cell_block (Ptr{Cvoid}, Int64, Cstring, Ptr{Int64}, Int64, Ptr{CSpan}, Int64, Ptr{Int64}, Int64, Cint, Ptr{Cvoid}, Int64, Ptr{UInt8}, Int64, Ptr{Int64}, Ptr{Int64}) s i on r length(r) chosen length(chosen) extents length(extents) DTYPE[T] values n_values reasons n_reasons C_NULL C_NULL
        elseif how === :changing_cells
            @call gamut_exchange_changing_cell_block (Ptr{Cvoid}, Int64, Cstring, Ptr{Int64}, Int64, Ptr{CSpan}, Int64, Ptr{Int64}, Int64, Cint, Ptr{Cvoid}, Int64, Ptr{UInt8}, Int64, Ptr{Int64}, Int64, Ptr{Int64}, Int64, Ptr{Int64}, Ptr{Int64}) s i on r length(r) chosen length(chosen) extents length(extents) DTYPE[T] values n_values reasons n_reasons ids n_ids offsets n_offsets C_NULL C_NULL
        else
            @call gamut_exchange_typed_block (Ptr{Cvoid}, Int64, Ptr{UInt8}, Ptr{Int64}, Int64, Ptr{CSpan}, Int64, Ptr{Int64}, Int64, Cint, Ptr{Cvoid}, Int64, Ptr{UInt8}, Int64, Ptr{Int64}, Int64, Ptr{Int64}, Int64, Ptr{Int64}, Ptr{Int64}) s i opt(on) r length(r) chosen length(chosen) extents length(extents) DTYPE[T] values n_values reasons n_reasons ids n_ids offsets n_offsets C_NULL C_NULL
        end
    end
    GC.@preserve keep begin
        copy_block(C_NULL, 0, C_NULL, 0, C_NULL, 0, C_NULL, 0)      # the extents, before allocating
        values = Vector{T}(undef, prod(extents; init=1))
        reasons = Vector{UInt8}(undef, length(values))
        if packed
            # The segmentation comes from the call that copies the values, never from another.
            ids, offsets = Vector{Int64}(undef, length(r)), Vector{Int64}(undef, length(r) + 1)
            copy_block(values, length(values), reasons, length(reasons), ids, length(ids), offsets, length(offsets))
        else
            copy_block(values, length(values), reasons, length(reasons), C_NULL, 0, C_NULL, 0)
        end
    end
    v, c = GamutFile.from_c_order(values, extents), GamutFile.from_c_order(reasons, extents)
    return packed ? (values=v, reasons=c, instance_ids=ids, row_offsets=offsets) : (values=v, reasons=c)
end

"""    attribution(study)    What a prediction claims made it, an `Attribution`, or `nothing` for any other study."""
function attribution(s::Study)
    out = Ref{Ptr{CAttribution}}(C_NULL)
    claim = GC.@preserve s begin
        @call gamut_exchange_attribution_view (Ptr{Cvoid}, Ref{Ptr{CAttribution}}) s out
        if out[] == C_NULL
            nothing
        else
            a = unsafe_load(out[])
            Attribution((unsafe_string(a.model_id), a.model_revision),
                        (unsafe_string(a.query_id), a.query_revision),
                        Operation[operation(unsafe_load(a.operations, k)) for k in 1:a.n_operations])
        end
    end
    return claim
end

# --- contracts ----------------------------------------------------------------------------

"""    identity(contract)    The model's `(file_id, revision)`."""
identity(c::Contract) = GC.@preserve c (v = load(c); (unsafe_string(v.file_id), v.revision))

parent_revision(c::Contract) = GC.@preserve c (v = load(c); v.has_parent == 0 ? nothing : v.parent_revision)

"""    layout(contract)    A view of the declarations, with the model's marking and notes."""
layout(c::Contract) = Study(load(c).layout, c)

"""    operations(contract)    Each operation's binding in name order, numbers `nothing`."""
operations(c::Contract) =
    GC.@preserve c (v = load(c); Operation[operation(unsafe_load(v.operations, k)) for k in 1:v.n_operations])

"""    numbers(contract, operation)    A copy of the operation's data, which only the application interprets."""
function numbers(c::Contract, operation_name)
    want = cs(operation_name)
    found = GC.@preserve c begin
        v = load(c)
        k = findfirst(j -> unsafe_string(unsafe_load(v.operations, j).name) == want, 1:v.n_operations)
        if k === nothing
            nothing
        else
            t = unsafe_load(v.operations, k).numbers
            t == C_NULL ? Dict{String,Any}() : GamutFile.from_tree(t)
        end
    end
    found === nothing && throw(GamutError("", "the contract has no operation $(repr(want))"))
    return found
end

"""    copy(contract, path; for_reader=nothing, compression=nothing, shuffle=nothing)    Publishes the whole contract unchanged at a new path; returns the core's notice."""
function copy(c::Contract, path::AbstractString; for_reader=nothing, compression=nothing, shuffle=nothing)
    live(c)
    err = with_options(; for_reader, compression, shuffle) do o
        GC.@preserve c begin
            @call gamut_exchange_create_contract_with (Ptr{CContractSpec}, Cstring, Ptr{Cvoid}) c.view cs(path) o
        end
    end
    return notice(err)
end

"""
    prepare_request(contract, query, rows, result_id, result_revision; model_values=false, strict=false)

Checks a request to apply every operation to the rows of `query` whose
Int64 IDs `rows` holds, in that order, for a result identified as
`(result_id, result_revision)`. Nothing is computed. With a function,
the request is released after it. A query that states another value of a constant
than the contract, or another support or axis of a result, is refused;
`model_values=true` asks for the contract's. `remarks` says what else to look at,
such as inputs outside the contract's bounds. All but the status of the rows is
also shown as a warning when the request is made, and `strict=true` refuses it.
"""
function prepare_request(c::Contract, query::Study, rows, result_id, result_revision; model_values=false, strict=false)
    r = ids_of(rows, "row IDs")
    out = Ref{Ptr{Cvoid}}(C_NULL)
    with_options(; strict, model_values) do o
        @call gamut_exchange_prepare_request_with (Ptr{Cvoid}, Ptr{Cvoid}, Ptr{Int64}, Int64, Cstring, Int64, Ptr{Cvoid}, Ref{Ptr{Cvoid}}) c query r length(r) cs(result_id) int64(result_revision, "result_revision") o out
    end
    return Request(out[])
end
prepare_request(f::Function, c::Contract, query::Study, rows, result_id, result_revision; model_values=false, strict=false) =
    with(f, prepare_request(c, query, rows, result_id, result_revision; model_values, strict))

# --- requests -----------------------------------------------------------------------------

"""
    inputs(request)

A view of the selected study: the requested rows in order, each input with
the contract's declaration and the query's values, the supports, axes and
labels they use, and the contract's constants. Read-only, without identity.
"""
inputs(r::Request) = Study(load(r).inputs, r)

"""
    remarks(request)

What to look at, a sentence each. First what `model_values` accepted: a constant,
or a support or axis of a result, that is another in the query. Then inputs
outside the contract's bounds, and descriptions and reference shapes that differ.
Last, how many of the requested rows have each category of the query's status label.
"""
function remarks(r::Request)
    out = String[]
    while true
        p = GC.@preserve r ccall(GamutFile.sym(:gamut_exchange_request_remark), Ptr{UInt8}, (Ptr{Cvoid}, Int64), live(r), length(out))
        p == C_NULL && return out
        push!(out, unsafe_string(p))
    end
end

"""    rows(request)    The requested row IDs in the requested order."""
rows(r::Request) = GC.@preserve r (v = load(r); copied(v.rows, v.n_rows))

model(r::Request) = GC.@preserve r (v = load(r); (unsafe_string(v.model_id), v.model_revision))
query(r::Request) = GC.@preserve r (v = load(r); (unsafe_string(v.query_id), v.query_revision))
result(r::Request) = GC.@preserve r (v = load(r); (unsafe_string(v.result_id), v.result_revision))

"""    expected(request)    Each result in the contract layout's order, as an answer declares it."""
function expected(r::Request)
    GC.@preserve r begin
        v = load(r)
        out = map(1:v.n_answers) do k
            a = unsafe_load(v.answers, k)
            dims = Tuple{String,String,Int64}[(ROLES[Int(d.role)], unsafe_string(d.name), d.extent)
                                              for d in (unsafe_load(a.dimensions, j) for j in 1:a.rank)]
            Expected(unsafe_string(a.result), unsafe_string(a.units), TYPES[Int(a.dtype)], dims,
                     a.n_entities == 0 ? nothing : copied(a.entities, a.n_entities))
        end
    end
    return Expected[out...]
end

"""
    publish(request, rows, answers, path; for_reader=nothing, compression=nothing, shuffle=nothing)

Publishes one `Answer` per result, in any order, for the request's
rows in its order, with an attribution naming both sources and every
binding. Returns the core's notice after publication. A refusal publishes
nothing and leaves the request as it was, to answer again.
"""
function publish(r::Request, rows, answers, path::AbstractString; for_reader=nothing, compression=nothing,
                 shuffle=nothing)
    ids = ids_of(rows, "row IDs")
    answers isa Union{AbstractVector,Tuple} ||
        throw(GamutError("", "answers: a vector of Answer values is required, not $(typeof(answers))"))
    keep, given = Any[], CAnswer[]
    for a in answers
        a isa Answer || throw(GamutError("", "answers: each is an Answer, not $(typeof(a))"))
        what = cs(a.result)
        T = element_type(a.values, what)
        a.dimensions isa Union{AbstractVector,Tuple} ||
            throw(GamutError("", "$what dimensions: an ordered vector of (role, name, extent) is required"))
        dims = map(collect(a.dimensions)) do d
            d isa Tuple && length(d) == 3 && haskey(ROLE_CODES, d[1]) ||
                throw(GamutError("", "$what: each dimension is (role, name, extent), role one of " *
                                     "$(join(sort!(collect(keys(ROLE_CODES))), ", ")); not $(repr(d))"))
            name = cs(d[2])
            push!(keep, name)
            CDimension(ROLE_CODES[d[1]], pointer(name), int64(d[3], "$what extent"))
        end
        want = Tuple(d.extent for d in dims)
        size(a.values) == want ||
            throw(GamutError("", "$what: values of size $(size(a.values)) given for the declared extents " *
                                 "$want; nothing is reshaped or transposed"))
        entities = a.entities === nothing ? Int64[] : ids_of(a.entities, "$what entity IDs")
        units, buf = cs(a.units), GamutFile.c_order(a.values)
        dimensions = CDimension[dims...]
        push!(keep, what, units, dimensions, entities, buf)
        push!(given, CAnswer(pointer(what), pointer(units), isempty(dimensions) ? C_NULL : pointer(dimensions),
                             length(dimensions), isempty(entities) ? C_NULL : pointer(entities),
                             length(entities), DTYPE[T], length(buf), pointer(buf)))
    end
    err = with_options(; for_reader, compression, shuffle) do o
        GC.@preserve keep given begin
            @call gamut_exchange_publish_prediction_with (Ptr{Cvoid}, Ptr{Int64}, Int64, Ptr{CAnswer}, Int64, Cstring, Ptr{Cvoid}) r ids length(ids) given length(given) cs(path) o
        end
    end
    return notice(err)
end

# --- a short way to a first study -----------------------------------------------

const REASON_TEXTS = Dict("not observed" => NOT_OBSERVED, "failed" => FAILED, "withheld" => WITHHELD,
                          "unspecified" => UNSPECIFIED)
const GIVE_REASON = "For a result that this run does not have, give the reason, such as \"failed\". For a field " *
                    "that misses some values only, build the study with new_study"

"""Runs collected in memory and written as one gamut/2 study (`new_runs`)."""
struct Runs
    inputs::Vector{Pair{String,Dict{String,Any}}}
    results::Vector{Pair{String,Dict{String,Any}}}
    supports::Vector{Pair{String,NamedTuple}}
    rows::Vector{Dict{String,Any}}
    first_row::Int64
end

run_refusal(message) = throw(GamutError("", message))

# The values of `given`, a named tuple or a Dict, by name.
function run_names(what, given)
    given isa Union{NamedTuple,AbstractDict} || run_refusal("$what: a named tuple or a Dict is needed")
    named = Dict{String,Any}()
    for (k, v) in pairs(given)
        haskey(named, String(k)) && run_refusal("$what: $k is given twice")   # :cl and "cl"
        named[String(k)] = v
    end
    return named
end

# Whole numbers as Int64.
function run_whole(what, value)
    value isa AbstractVector && all(x -> x isa Real && !(x isa Bool) && isinteger(x), value) ||
        run_refusal("$what: a vector of whole numbers is needed")
    return Vector{Int64}(value)
end

# The declaration of `what`: its units alone, or named values with no name unknown.
function run_parts(what, given, required, optional)
    given isa AbstractString && (given = (units=given,))
    given isa Union{NamedTuple,AbstractDict} || run_refusal("$what: give its units, or named values with units")
    parts = run_names(what, given)
    for k in sort!(collect(keys(parts)))
        k in required || k in optional || run_refusal("$what: $k is none of $(join((required..., optional...), ", "))")
    end
    for k in required
        haskey(parts, k) || run_refusal("$what: $k is missing")
    end
    return parts
end

run_type(what, d) = get(d, "dtype", Float64) in (Float32, Float64) ||
    run_refusal("$what: dtype is Float32 or Float64. add_typed_quantity! stores Int64")

# A copy of `value` as Float32 if it is that, or as Float64 without loss.
function run_numbers(what, value)
    each = value isa AbstractArray ? value : (value,)
    for x in each
        ismissing(x) && run_refusal("$what holds a missing value. $GIVE_REASON")
        x isa Real && !(x isa Bool) || run_refusal("$what: numbers are needed, not $(typeof(x))")
        x isa Union{Float64,Float32,Float16} || (abs(big(x)) <= big(2)^53 && Float64(x) == x) ||
            run_refusal("$what: $x may not fit Float64. add_typed_quantity! stores Int64")
    end
    T = eltype(each) <: Union{Float32,Float16} || value isa Union{Float32,Float16} ? Float32 : Float64
    return value isa AbstractArray ? Array{T}(value) : T(value)
end

"""
    new_runs(; inputs, results, supports=(;), first_row=0)

A short way to a study of a few runs: declare what each run has, add the runs
one at a time, then write them.

    runs = new_runs(inputs=(angle="degree",), results=(cl="1",))
    add_run!(runs, (angle=2.0, cl=0.22))
    create(runs, "sweep.gamut")

- `inputs`: what sets a run apart, by its units, or as named values `units`,
  `role` ("design" unless given, "condition" or "time") and both or neither of
  `lower` and `upper`.
- `results`: one number per run, by its units. For one number per point of a mesh,
  `units`, `support` and `at`, "site" (the default) or "cell".
- `supports`: point sets and meshes that are the same in every run, each with
  `units`, `points` (sites × dimensions) and optional `cells`, the tuple `(types,
  offsets, connectivity)` that `GamutFile.set_mesh!` takes, counted from 0. The
  offsets say where each cell starts in the connectivity, and last its length: for
  two triangles, `([5, 5], [0, 3, 6], [0, 1, 2, 1, 3, 2])`.

Each is a named tuple or a `Dict`. Sites and cells get the IDs 0, 1, 2 and so on, and
rows the IDs from `first_row` on. To append the runs to a study with
`create_revision`, start after its last row. Values are stored as `Float64`, or
`Float32` where every run gave that. An input or a result with `dtype`, `Float32` or
`Float64`, is stored as that, and numbers given in another type are rounded to it.
Give it when the runs go into a study of `Float32` fields: a run whose field failed
has no type of its own. The runs are kept in memory until `create`. `study(runs)`
gives the study behind them, for what is not covered here.
"""
function new_runs(; inputs, results, supports=(;), first_row=0)
    r = Runs([], [], [], [], int64(first_row, "first_row"))
    foreach(run_names, ("the inputs", "the results", "the supports"), (inputs, results, supports))
    for (name, d) in pairs(supports)
        what = "support $name"
        d = run_parts(what, d, ("units", "points"), ("cells",))
        d["points"] isa AbstractMatrix || run_refusal("$what: points are sites × dimensions")
        points = Matrix{Float64}(run_numbers("$what points", d["points"]))
        cells = get(d, "cells", nothing)
        if cells !== nothing
            cells isa Tuple && length(cells) == 3 ||
                run_refusal("$what: cells are the tuple (types, offsets, connectivity)")
            types, offsets, connectivity = run_whole.("$what cells", cells)
            all(x -> 0 <= x <= 255, types) || run_refusal("$what: a cell type is a VTK type from 0 to 255")
            cells = (Vector{UInt8}(types), offsets, connectivity)
        end
        push!(r.supports, String(name) => (units=d["units"], points=points, cells=cells))
    end
    for (name, d) in pairs(inputs)
        d = run_parts("input $name", d, ("units",), ("role", "lower", "upper", "dtype"))
        run_type("input $name", d)
        get!(d, "role", "design") isa AbstractString ||
            run_refusal("input $name: the role is \"design\", \"condition\" or \"time\", not $(repr(d["role"]))")
        haskey(d, "lower") == haskey(d, "upper") || run_refusal("input $name: give both lower and upper, or neither")
        for bound in ("lower", "upper")
            haskey(d, bound) || continue
            d[bound] isa AbstractArray && run_refusal("input $name: $bound is one number")
            d[bound] = Float64(run_numbers("input $name $bound", d[bound]))
        end
        d["length"] = nothing
        push!(r.inputs, String(name) => d)
    end
    for (name, d) in pairs(results)
        String(name) in first.(r.inputs) && run_refusal("$name is both an input and a result")
        d = run_parts("result $name", d, ("units",), ("support", "at", "dtype"))
        run_type("result $name", d)
        support = get(d, "support", nothing)
        support === nothing && haskey(d, "at") && run_refusal("result $name: at needs a support")
        d["length"] = nothing
        if support !== nothing
            k = findfirst(==(String(support)), first.(r.supports))
            k === nothing && run_refusal("result $name: $(repr(support)) is none of the supports")
            get!(d, "at", "site") in ("site", "cell") ||
                run_refusal("result $name: at is \"site\" or \"cell\", not $(repr(d["at"]))")
            on = last(r.supports[k])
            d["at"] == "cell" && on.cells === nothing && run_refusal("result $name: $support has no cells")
            d["length"] = d["at"] == "site" ? size(on.points, 1) : length(on.cells[1])
        end
        push!(r.results, String(name) => d)
    end
    release(study(r))   # the core decides the declarations now, before any run
    return r
end

"""
    add_run!(runs, values)

Adds one run and returns its row ID. `values`, a named tuple or a
`Dict`, gives every input and every result by name, in its units: a number, or for
a result on a support one number per site or cell in order. The arrays are copied.
For a result that a run does not have, give the reason instead: "not observed",
"failed", "withheld" or "unspecified".
"""
function add_run!(r::Runs, values)
    given = run_names("the run", values)
    declared = vcat(r.inputs, r.results)
    for name in sort!(collect(keys(given)))
        name in first.(declared) || run_refusal("$name is not declared as an input or a result")
    end
    row = Dict{String,Any}()
    for (k, (name, d)) in enumerate(declared)
        input = k <= length(r.inputs)
        haskey(given, name) || run_refusal("$name is missing. " * (input ? "Every run has its inputs" :
            "For a result that this run does not have, give the reason, such as \"failed\""))
        value = given[name]
        if value isa AbstractString
            input && run_refusal("$name is an input, which is never missing; $(repr(value)) is no number")
            haskey(REASON_TEXTS, value) || run_refusal("$name: a missing result has one of the reasons " *
                "not observed, failed, withheld, unspecified, not $(repr(value))")
            d["length"] == 0 && run_refusal("$name has no $(d["at"]) on $(d["support"]), so no reason can be stored")
            row[name] = REASON_TEXTS[value]
            continue
        end
        n = d["length"]
        if n === nothing
            value isa AbstractArray && run_refusal("$name: one number is needed, not an array of size $(size(value))")
        else
            value isa AbstractVector && length(value) == n ||
                run_refusal("$name: a vector of $n numbers is needed, one per $(d["at"]) of $(d["support"])")
        end
        v = run_numbers(name, value)
        all(isfinite, v) || run_refusal("$name holds NaN or infinity. $GIVE_REASON")
        T = get(d, "dtype", eltype(v))
        v = v isa AbstractArray ? Array{T}(v) : T(v)
        all(isfinite, v) || run_refusal("$name holds a number too large for Float32")
        row[name] = v
    end
    push!(r.rows, row)
    return r.first_row + length(r.rows) - 1
end

"""
    study(runs)
    study(f, runs)

The runs so far as a study that can still be built: add to it what `new_runs` does
not cover, such as notes, constants, axes or a correspondence, then write it with
`create`. With a function, or a `do` block, it is released after it.
"""
function study(r::Runs)
    s = new_study()
    try
        set_rows!(s, collect(Int64, r.first_row .+ (0:length(r.rows)-1)))
        for (name, d) in r.supports
            add_support!(s, name, d.units, collect(Int64, 0:size(d.points, 1)-1), d.points)
            d.cells === nothing ||
                set_cells!(s, name, collect(Int64, 0:length(d.cells[1])-1), d.cells...)
        end
        for (k, (name, d)) in enumerate(vcat(r.inputs, r.results))
            all_given = [row[name] for row in r.rows]
            there = [v for v in all_given if !(v isa UInt8)]
            T = haskey(d, "dtype") ? d["dtype"] : !isempty(there) && all(v -> eltype(v) == Float32, there) ? Float32 : Float64
            shape = d["length"] === nothing ? (length(all_given),) : (length(all_given), d["length"])
            values, codes = fill(T(NaN), shape), zeros(UInt8, shape)
            for (i, v) in enumerate(all_given)
                v isa UInt8 ? (selectdim(codes, 1, i) .= v) : (selectdim(values, 1, i) .= v)
            end
            reasons = any(!=(0), codes) ? codes : nothing
            if get(d, "at", "site") == "cell"
                add_cell_quantity!(s, name, d["units"], values, String(d["support"]); reasons)
            else
                add_typed_quantity!(s, name, d["units"], values; support=get(d, "support", nothing), reasons)
            end
            if k <= length(r.inputs)
                declare_input!(s, name, d["role"]; bounds=haskey(d, "lower") ? (d["lower"], d["upper"]) : nothing)
            else
                declare_result!(s, name)
            end
        end
    catch
        release(s)
        rethrow()
    end
    return s
end
function study(f::Function, r::Runs)
    s = study(r)
    try
        return f(s)
    finally
        release(s)
    end
end

"""
    create(runs, path; options...)

Writes every run so far to a new file, with the options of `create` for a study,
and returns its notice. Nothing is on the disk before this call.
"""
create(r::Runs, path; options...) = study(s -> create(s, path; options...), r)

end # module
