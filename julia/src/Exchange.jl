"""
    GamutFile.Exchange

The `gamut/2` coupled-study exchange: studies, model contracts and
predictions, over the core the rest of the package uses for `gamut/1`.
`identify` names the reader a file needs.

It converts types and positions, nothing more: every rule is the core's.
Values keep the element type they are given, `Float64`, `Float32` or
`Int64`; nothing is converted. Arrays have the logical axes in order, as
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
const LONG_NAME_SIZE = 1025    # GAMUT_EXCHANGE_LONG_NAME_SIZE
const CATEGORY_SIZE = 4097   # GAMUT_EXCHANGE_CATEGORY_SIZE
# The collections names lists: GAMUT_EXCHANGE_SUPPORTS, _QUANTITIES,
# _CORRESPONDENCES, _AXES, _ROW_LABELS, _MESH_LABELS, _FRAMES
const SUPPORTS, QUANTITIES, CORRESPONDENCES, AXES, ROW_LABELS, MESH_LABELS, FRAMES = 1, 2, 3, 4, 5, 6, 7
const SAME = "gamut_same"    # the origin or the axis of the parent, for the core
# Why a value is missing: GAMUT_EXCHANGE_PRESENT, _NOT_OBSERVED, _FAILED,
# _WITHHELD, _UNSPECIFIED, _NOT_APPLICABLE
const PRESENT, NOT_OBSERVED, FAILED, WITHHELD, UNSPECIFIED, NOT_APPLICABLE = 0x00, 0x01, 0x02, 0x03, 0x04, 0x05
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

# Held for each call and each release, so that no task releases what another is in the
# middle of reading. The core takes one call at a time in any case.
const TURN = ReentrantLock()

# A status-returning exchange call: @call name (argument types...) arguments...
# Returns the error structure, whose message may carry a notice on success.
macro call(name, types, args...)
    quote
        local err = Ref{CError}()
        local status = @lock TURN ccall(GamutFile.sym($(QuoteNode(name))), Cint, ($(types.args...), Ref{CError}),
                                        $(map(esc, args)...), err)
        GamutFile.check(status, err)
        err
    end
end

# Runs `body`, which reads through pointers into what x holds.
macro held(x, body)
    return esc(:(GC.@preserve $x @lock TURN $body))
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
    owner::Any                  # a contract, a request or an open study that it is a view of, or nothing
    writer::Any                 # what adds a column to it, while one is being added
    turn::ReentrantLock         # held for a whole column
    function Study(h::Ptr{Cvoid}, owner=nothing)
        s = new(h, owner, nothing, ReentrantLock())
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
    @lock TURN begin
        h, x.handle = x.handle, C_NULL
        view = x isa Study && x.owner !== nothing
        x isa Study && x.writer !== nothing && GamutFile.release(x.writer)      # it refers to this one
        h == C_NULL || view || ccall(GamutFile.sym(free_symbol(x)), Cvoid, (Ptr{Cvoid},), h)
    end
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

# Notes as the core takes them, and the texts that they point to.
function notes_in(entries)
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
    return keep, notes
end

# A successful join stands even if copying its remarks fails.
function with_remarks(f, remarks)
    remarks === nothing && return f(C_NULL)
    remarks isa Vector{String} ||
        throw(GamutError("", "remarks: a Vector{String} or nothing is required, not $(typeof(remarks))"))
    empty!(remarks)
    out = Ref{Ptr{Cvoid}}(C_NULL)
    try
        return f(out)
    finally
        if out[] != C_NULL
            try
                Base.append!(remarks, GamutFile.take_strings(out[]))
            catch e
                empty!(remarks)
                @warn "The file was written but its join remarks could not be read" exception = e
            end
        end
    end
end

# The options of one call as the core takes them, `nothing` leaving one at its
# default: NULL when none is given.
function with_options(f; options...)
    for key in (:marking, :marking_from)
        value = get(options, key, nothing)
        value isa Union{Nothing,AbstractString} || throw(GamutError("", "$key must be text"))
    end
    given = [k => v for (k, v) in options if v !== nothing && v !== false]
    isempty(given) && return f(C_NULL)
    out = Ref{Ptr{Cvoid}}(C_NULL)
    @call gamut_exchange_options_new (Ref{Ptr{Cvoid}},) out
    try
        for (key, value) in given
            if key === :notes
                keep, notes = notes_in(GamutFile.named("notes", value))
                GC.@preserve keep @call gamut_exchange_options_set_notes (Ptr{Cvoid}, Ptr{CNote}, Int64) out[] notes length(notes)
                continue
            end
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
    Exchange.repack(source, path; complete=String[], memory=nothing, for_reader=nothing, compression=nothing)

Writes the study or model at `source` again to a new file at `path` as Gamut
stores it, every value checked: a file that netCDF, xarray, h5py or
h5repack saved, one of version 3.0 to compress, or one for a reader that has
Gamut 3.0. `complete` names arrays you know to be wholly written where the
file does not show it; a refusal lists them. Returns the core's notice.
"""
function repack(source::AbstractString, path::AbstractString; complete=String[], memory=nothing,
                for_reader=nothing, compression=nothing)
    strs, ptrs = ordered(complete, "complete")
    err = with_options(; memory, for_reader, compression) do o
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

"""
    Exchange.new_study()

An empty study to build; with a function, released after it. One larger than memory is
written by column, from `GamutFile.create` with `n_rows`.
"""
function new_study()
    out = Ref{Ptr{Cvoid}}(C_NULL)
    @call gamut_exchange_new (Ref{Ptr{Cvoid}},) out
    return Study(out[])
end
new_study(f::Function) = with(f, new_study())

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

"""    set_long_name!(study, name, long_name)    A name for people, such as "L/D", for a support, axis, quantity, label or correspondence; `nothing` removes it."""
set_long_name!(s::Study, name, long_name) =
    (@call gamut_exchange_set_long_name (Ptr{Cvoid}, Cstring, Ptr{UInt8}) s cs(name) opt(long_name); nothing)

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
    keep, notes = notes_in(entries)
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
    add_frame!(study, name; parent=nothing, origin=nothing, x_axis=nothing, y_axis=nothing, z_axis=nothing,
               cylindrical_axis=nothing)

A right-handed coordinate frame. `origin` and the axes, given in the frame `parent`, are each the
name of a vector, or "same" for that of the parent. The parent and the vectors can come after it,
and what names the frame cannot. `GamutFile.add_frame!` takes numbers too, and a description.
"""
function add_frame!(s::Study, name; parent=nothing, origin=nothing, x_axis=nothing, y_axis=nothing, z_axis=nothing,
                    cylindrical_axis=nothing)
    part(x) = opt(x == "same" ? SAME : x)
    @call gamut_exchange_add_frame (Ptr{Cvoid}, Cstring, Ptr{UInt8}, Ptr{UInt8}, Ptr{UInt8}, Ptr{UInt8}, Ptr{UInt8}, Ptr{UInt8}) s cs(name) opt(parent) part(origin) part(x_axis) part(y_axis) part(z_axis) opt(cylindrical_axis)
    return nothing
end

"""
    set_support_frame!(study, support, frame, coordinates)

Says which frame the points of a support are in and which of its coordinates they have, as
`["x", "z"]`; two `nothing`s clear both.
"""
function set_support_frame!(s::Study, support, frame, coordinates)
    joined = coordinates === nothing ? nothing : join(ordered_names(coordinates, "$support coordinates"), "/")
    @call gamut_exchange_set_support_frame (Ptr{Cvoid}, Cstring, Ptr{UInt8}, Ptr{UInt8}) s cs(support) opt(frame) opt(joined)
    return nothing
end

"""
    set_frame_component!(study, name, vector, frame, direction)

Says along which direction of a frame a quantity is given: "x", "y", "z", "r" or "theta", or "-z" for
the opposite of one. `vector` names the vector that it is a component of, `nothing` for one by itself.
Three `nothing`s clear them.
"""
function set_frame_component!(s::Study, name, vector, frame, direction)
    @call gamut_exchange_set_frame_component (Ptr{Cvoid}, Cstring, Ptr{UInt8}, Ptr{UInt8}, Ptr{UInt8}) s cs(name) opt(vector) opt(frame) opt(direction)
    return nothing
end

"""
    set_reference_values!(study, name, values)

Says what a quantity, or every component of a vector, was made with: the names of constants, of
quantities with one value per row or of vectors of them, by words such as `"area"`, as a Dict or a
named tuple. They replace those that it had, and none clears them.
"""
function set_reference_values!(s::Study, name, values)
    values isa Union{AbstractDict,NamedTuple} ||
        throw(GamutError("", "$name reference values: a Dict or a named tuple is required, not $(typeof(values))"))
    words, w = ordered([string(k) for k in keys(values)], "$name reference values")
    names, n = ordered(collect(Any, Base.values(values)), "$name reference values")
    GC.@preserve words names begin
        @call gamut_exchange_set_reference_values (Ptr{Cvoid}, Cstring, Ptr{Ptr{UInt8}}, Ptr{Ptr{UInt8}}, Int64) s cs(name) w n length(w)
    end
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
    Exchange.create(study, path; compression=nothing)

Publishes the study at a new path. `compression` is the gzip level 0 to 9, 4
unless given. For a receiver with Gamut 3.0, write the file and then `repack` it with
`for_reader="3.0"`. Returns the core's notice after
publication ("" when it has none); a failure raises and publishes nothing.
"""
function create(s::Study, path::AbstractString; compression=nothing)
    err = with_options(; compression) do o
        @call gamut_exchange_create_with (Ptr{Cvoid}, Cstring, Ptr{Cvoid}) s cs(path) o
    end
    return notice(err)
end

"""
    Exchange.create_revision(base, batch, revision, path; title=nothing, license=nothing, references=nothing,
                             source=nothing, notes=nothing, compression=nothing, marking=nothing, marking_from=nothing,
                             fill_missing_results=false, strict=false, remarks=nothing)

Publishes revision `revision` of `base` at a new path: its rows, then the
rows of `batch`, a study with matching declarations. If the markings differ,
give `marking` or take one with `marking_from="base"` or `"batch"`.
To fill absent floating-point result columns with NaN (unspecified),
give `fill_missing_results=true`.
Returns `(appended, notice)`, the rows `batch` added and the core's notice
after publication; a failure raises and publishes nothing. Neither study
changes.

`strict=true` refuses unresolved comparisons before writing.
To keep the comparisons and choices, pass a `Vector{String}` as `remarks`.
The call empties it, and it holds the remarks once the file is published.
They are separate from the notice. The default `nothing` opts out.

The new file has one title, license, references and source. Where `batch` says another
than `base`, give the text that holds for all rows, such as
`source="solver A for runs 1 to 40, solver B for 41 to 60"`. `notes` are added to those of
`base`, and one with the key of an old one takes its place; a note of `batch` that `base`
lacks, or has with another text, must be among them.
"""
function create_revision(base::Study, batch::Study, revision, path::AbstractString; title=nothing, license=nothing,
                         references=nothing, source=nothing, notes=nothing, compression=nothing,
                         marking=nothing, marking_from=nothing, fill_missing_results::Bool=false, strict::Bool=false,
                         remarks=nothing)
    appended = Ref{Int64}(-1)
    err = with_remarks(remarks) do r
        with_options(; title, license, references, source, notes, compression, marking, marking_from,
                     fill_missing_results, strict) do o
            @call gamut_exchange_create_revision_with (Ptr{Cvoid}, Ptr{Cvoid}, Int64, Cstring, Ptr{Cvoid}, Ref{Int64}, Ptr{Ptr{Cvoid}}) base batch int64(revision, "revision") cs(path) o appended r
        end
    end
    return (appended=appended[], notice=notice(err))
end

"""
    Exchange.add_results(base, results, revision, path; assume_same_study=false, missing=nothing, status=Dict(),
                         title=nothing, license=nothing, references=nothing, source=nothing, notes=nothing,
                         compression=nothing, marking=nothing, marking_from=nothing, strict=false, remarks=nothing)

Publishes revision `revision` of `base` at a new path with the results that
another study, `results`, holds for some of its rows: quantities
`base` lacks, and values it is missing. Nothing it holds changes. `results`
names the study it was computed from in "computed_from_version_id".
If that version is a contributor, unknown or absent, verify the rows and
give `assume_same_study=true`. A known contradiction is still refused.
`missing`, a reason code such
as `NOT_OBSERVED`, says why a new quantity misses the rows `results` lacks.
`status` gives rows of `results` another category of the status label. The texts and `notes` are those of
the new file, as in [`create_revision`](@ref). For `marking_from` use `"base"` or `"results"`.
`strict` and `remarks` work as they do there.

Returns `(values, repeated, compared, status, notice)`: how many values `base` did
not have, how many it had and was given again, how many inputs and row labels both
hold, which agree (with none, only the row IDs say that a result is in its row),
and the category of the status label for each row of `results`, or `nothing` without such a label. A row
that was filled in can still say that it failed.
"""
function add_results(base::Study, results::Study, revision, path::AbstractString; assume_same_study=false, missing=nothing,
                     status=Dict{Int64,String}(), title=nothing, license=nothing, references=nothing, source=nothing,
                     notes=nothing, compression=nothing, marking=nothing, marking_from=nothing, strict::Bool=false,
                     remarks=nothing)
    added, repeated, compared = Ref{Int64}(0), Ref{Int64}(0), Ref{Int64}(0)
    err = with_remarks(remarks) do r
        changed = collect(Int64, keys(status))
        strs, ptrs = ordered([status[row] for row in changed], "status categories")
        with_options(; title, license, references, source, notes, compression, marking, marking_from, strict) do o
            GC.@preserve strs begin
                @call gamut_exchange_add_results (Ptr{Cvoid}, Ptr{Cvoid}, Int64, Cstring, Cint, Cint, Ptr{Int64}, Ptr{Ptr{UInt8}}, Int64, Ptr{Cvoid}, Ref{Int64}, Ref{Int64}, Ref{Int64}, Ptr{Ptr{Cvoid}}) base results int64(revision, "revision") cs(path) assume_same_study something(missing, 0) changed ptrs length(changed) o added repeated compared r
            end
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
    create_contract(layout, model_id, revision, operations, path; parent=nothing, compression=nothing)

Publishes a model contract at a new path. The study `layout`, without rows
or identity, declares the quantities, and each `Operation` binds
them by name. Returns the core's notice after publication.
"""
function create_contract(layout::Study, model_id, revision, operations, path::AbstractString; parent=nothing,
                         compression=nothing)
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
        err = @held layout GC.@preserve keep ops id begin
            spec = Ref(CContractSpec(handle(layout), pointer(id), int64(revision, "revision"),
                                     parent === nothing ? 0 : 1, parent === nothing ? 0 : int64(parent, "parent"),
                                     pointer(ops), length(ops)))
            with_options(; compression) do o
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

"""    text(study, key)    "file_id", "marking", "title", ..., "format_version", "version_id", "created" or "written_with"; `nothing` when absent."""
function text(s::Study, key)
    buf, n, present = zeros(UInt8, TEXT_SIZE), Ref{Csize_t}(0), Ref{Cint}(0)
    @call gamut_exchange_get_text (Ptr{Cvoid}, Cstring, Ptr{UInt8}, Csize_t, Ref{Csize_t}, Ref{Cint}) s cs(key) buf TEXT_SIZE n present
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

"""    names(study, what)    The names of the SUPPORTS, QUANTITIES, CORRESPONDENCES, AXES, ROW_LABELS, MESH_LABELS or FRAMES."""
function names(s::Study, what::Integer)
    what in (SUPPORTS, QUANTITIES, CORRESPONDENCES, AXES, ROW_LABELS, MESH_LABELS, FRAMES) ||
        throw(GamutError("", "names lists SUPPORTS, QUANTITIES, CORRESPONDENCES, AXES, ROW_LABELS, " *
                             "MESH_LABELS or FRAMES, not $what"))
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
        elseif what == FRAMES
            @call gamut_exchange_frame (Ptr{Cvoid}, Int64, Ptr{UInt8}, Csize_t, Ptr{UInt8}, Csize_t, Ptr{UInt8}, Csize_t, Ptr{UInt8}, Csize_t, Ptr{UInt8}, Csize_t, Ptr{UInt8}, Csize_t, Ptr{UInt8}, Csize_t) s i buf NAME_SIZE C_NULL 0 C_NULL 0 C_NULL 0 C_NULL 0 C_NULL 0 C_NULL 0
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
    method = zeros(UInt8, LONG_NAME_SIZE)
    @call gamut_exchange_quantity_relation (Ptr{Cvoid}, Int64, Ref{Cint}, Ptr{UInt8}, Csize_t, Ptr{UInt8}, Csize_t, Ptr{UInt8}, Csize_t, Ref{Cint}, Ref{Cdouble}, Ptr{UInt8}, Csize_t) s find(s, QUANTITIES, name) present of NAME_SIZE statistic NAME_SIZE method LONG_NAME_SIZE has_q q wrt NAME_SIZE
    present[] == 0 && return nothing
    return (of=from_buffer(of), statistic=stated(statistic), q=has_q[] == 0 ? nothing : q[], method=stated(method),
            with_respect_to=stated(wrt))
end

# C writes "" for a part not declared; the core never holds an empty one.
stated(buf) = (t = from_buffer(buf); isempty(t) ? nothing : t)

"""    component(study, name)    `(vector, axis)` of a field's vector component, or `nothing`. Refused for a direction of a frame, which `frame_component` gives."""
function component(s::Study, name)
    present, vector, axis = Ref{Cint}(0), zeros(UInt8, NAME_SIZE), zeros(UInt8, NAME_SIZE)
    @call gamut_exchange_quantity_component (Ptr{Cvoid}, Int64, Ref{Cint}, Ptr{UInt8}, Csize_t, Ptr{UInt8}, Csize_t) s find(s, QUANTITIES, name) present vector NAME_SIZE axis NAME_SIZE
    return present[] == 0 ? nothing : (vector=from_buffer(vector), axis=from_buffer(axis))
end

"""
    frame(study, name)

`(parent, origin, x_axis, y_axis, z_axis, cylindrical_axis)` of a frame, each `nothing` when not
stated. The origin and each axis are the name of a vector, or "same" for that of the parent.
"""
function frame(s::Study, name)
    parent, origin, x, y, z, about = (zeros(UInt8, NAME_SIZE) for _ in 1:6)
    @call gamut_exchange_frame (Ptr{Cvoid}, Int64, Ptr{UInt8}, Csize_t, Ptr{UInt8}, Csize_t, Ptr{UInt8}, Csize_t, Ptr{UInt8}, Csize_t, Ptr{UInt8}, Csize_t, Ptr{UInt8}, Csize_t, Ptr{UInt8}, Csize_t) s find(s, FRAMES, name) C_NULL 0 parent NAME_SIZE origin NAME_SIZE x NAME_SIZE y NAME_SIZE z NAME_SIZE about NAME_SIZE
    part(buf) = (t = stated(buf); t == SAME ? "same" : t)
    return (parent=stated(parent), origin=part(origin), x_axis=part(x), y_axis=part(y), z_axis=part(z), cylindrical_axis=stated(about))
end

"""    support_frame(study, name)    `(frame, coordinates)` of a support, or `nothing`."""
function support_frame(s::Study, name)
    present, frame, coordinates = Ref{Cint}(0), zeros(UInt8, NAME_SIZE), zeros(UInt8, NAME_SIZE)
    @call gamut_exchange_support_frame (Ptr{Cvoid}, Int64, Ref{Cint}, Ptr{UInt8}, Csize_t, Ptr{UInt8}, Csize_t) s find(s, SUPPORTS, name) present frame NAME_SIZE coordinates NAME_SIZE
    return present[] == 0 ? nothing : (frame=from_buffer(frame), coordinates=String.(split(from_buffer(coordinates), "/")))
end

"""
    frame_component(study, name)

`(vector, frame, direction)` of any component, or `nothing` for a quantity that is none. The vector is
`nothing` for one by itself, and the frame where the direction is a coordinate of its support.
"""
function frame_component(s::Study, name)
    present, vector, frame, direction = Ref{Cint}(0), zeros(UInt8, NAME_SIZE), zeros(UInt8, NAME_SIZE), zeros(UInt8, NAME_SIZE)
    @call gamut_exchange_quantity_frame_component (Ptr{Cvoid}, Int64, Ref{Cint}, Ptr{UInt8}, Csize_t, Ptr{UInt8}, Csize_t, Ptr{UInt8}, Csize_t) s find(s, QUANTITIES, name) present vector NAME_SIZE frame NAME_SIZE direction NAME_SIZE
    return present[] == 0 ? nothing : (vector=stated(vector), frame=stated(frame), direction=from_buffer(direction))
end

"""    reference_values(study, name)    What a quantity was made with, the names by the producer's words."""
function reference_values(s::Study, name)
    i, n, out = find(s, QUANTITIES, name), Ref{Int64}(0), Dict{String,String}()
    @call gamut_exchange_reference_value_count (Ptr{Cvoid}, Int64, Ref{Int64}) s i n
    for k in 0:n[]-1
        word, of = zeros(UInt8, NAME_SIZE), zeros(UInt8, NAME_SIZE)
        @call gamut_exchange_reference_value (Ptr{Cvoid}, Int64, Int64, Ptr{UInt8}, Csize_t, Ptr{UInt8}, Csize_t) s i k word NAME_SIZE of NAME_SIZE
        out[from_buffer(word)] = from_buffer(of)
    end
    return out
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
It leaves out the cells of a mesh: `GamutFile.mesh(GamutFile.OpenStudy(study), name)`
gives points and cells together, for a support of any kind.
`support_info` names the kind of any support: read a moving one with
`moving_support` and a changing one with `catalog`.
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
    claim = @held s begin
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
identity(c::Contract) = @held c (v = load(c); (unsafe_string(v.file_id), v.revision))

parent_revision(c::Contract) = @held c (v = load(c); v.has_parent == 0 ? nothing : v.parent_revision)

"""    layout(contract)    A view of the declarations, with the model's marking and notes."""
layout(c::Contract) = @held c Study(load(c).layout, c)

"""    operations(contract)    Each operation's binding in name order, numbers `nothing`."""
operations(c::Contract) =
    @held c (v = load(c); Operation[operation(unsafe_load(v.operations, k)) for k in 1:v.n_operations])

"""    numbers(contract, operation)    A copy of the operation's data, which only the application interprets."""
function numbers(c::Contract, operation_name)
    want = cs(operation_name)
    found = @held c begin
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

"""    copy(contract, path; compression=nothing)    Publishes the whole contract unchanged at a new path; returns the core's notice."""
function copy(c::Contract, path::AbstractString; compression=nothing)
    err = with_options(; compression) do o
        @held c begin
            live(c)
            @call gamut_exchange_create_contract_with (Ptr{CContractSpec}, Cstring, Ptr{Cvoid}) c.view cs(path) o
        end
    end
    return notice(err)
end

"""
    prepare_request(contract, query, rows, result_id, result_revision; use_model_constants=false, strict=false, marking=nothing, marking_from=nothing)

Checks a request to apply every operation to the rows of `query` whose
Int64 IDs `rows` holds, in that order, for a result identified as
`(result_id, result_revision)`. Nothing is computed. With a function,
the request is released after it. A query that states another value of a constant
than the contract, or another support or axis of a result, is refused;
`use_model_constants=true` asks for the contract's. `remarks` says what else to look at,
such as inputs outside the contract's bounds. All but the status of the rows is
also shown as a warning when the request is made, and `strict=true` refuses it.
For differing markings, give `marking` or set `marking_from` to `"model"` or `"query"`.
"""
function prepare_request(c::Contract, query::Study, rows, result_id, result_revision; use_model_constants=false, strict=false, marking=nothing, marking_from=nothing)
    r = ids_of(rows, "row IDs")
    out = Ref{Ptr{Cvoid}}(C_NULL)
    with_options(; strict, use_model_constants, marking, marking_from) do o
        @call gamut_exchange_prepare_request_with (Ptr{Cvoid}, Ptr{Cvoid}, Ptr{Int64}, Int64, Cstring, Int64, Ptr{Cvoid}, Ref{Ptr{Cvoid}}) c query r length(r) cs(result_id) int64(result_revision, "result_revision") o out
    end
    return Request(out[])
end
prepare_request(f::Function, c::Contract, query::Study, rows, result_id, result_revision; use_model_constants=false, strict=false, marking=nothing, marking_from=nothing) =
    with(f, prepare_request(c, query, rows, result_id, result_revision; use_model_constants, strict, marking, marking_from))

# --- requests -----------------------------------------------------------------------------

"""
    inputs(request)

A view of the selected study: the requested rows in order, each input with
the contract's declaration and the query's values, the supports, axes and
labels they use, and the contract's constants. Read-only, without identity.
"""
inputs(r::Request) = @held r Study(load(r).inputs, r)

"""
    remarks(request)

What to look at, a sentence each. First what `use_model_constants` accepted: a constant,
or a support or axis of a result, that is another in the query. Then inputs
outside the contract's bounds, and descriptions and reference shapes that differ.
Last, how many of the requested rows have each category of the query's status label.
"""
function remarks(r::Request)
    out = String[]
    while true
        remark = @held r begin
            p = ccall(GamutFile.sym(:gamut_exchange_request_remark), Ptr{UInt8}, (Ptr{Cvoid}, Int64), live(r), length(out))
            p == C_NULL ? nothing : unsafe_string(p)
        end
        remark === nothing && return out
        push!(out, remark)
    end
end

"""    rows(request)    The requested row IDs in the requested order."""
rows(r::Request) = @held r (v = load(r); copied(v.rows, v.n_rows))

model(r::Request) = @held r (v = load(r); (unsafe_string(v.model_id), v.model_revision))
query(r::Request) = @held r (v = load(r); (unsafe_string(v.query_id), v.query_revision))
result(r::Request) = @held r (v = load(r); (unsafe_string(v.result_id), v.result_revision))

"""    expected(request)    Each result in the contract layout's order, as an answer declares it."""
function expected(r::Request)
    out = @held r begin
        v = load(r)
        map(1:v.n_answers) do k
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
    publish(request, rows, answers, path; compression=nothing)

Publishes one `Answer` per result, in any order, for the request's
rows in its order, with an attribution naming both sources and every
binding. Returns the core's notice after publication. A refusal publishes
nothing and leaves the request as it was, to answer again.
"""
function publish(r::Request, rows, answers, path::AbstractString; compression=nothing)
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
    err = with_options(; compression) do o
        GC.@preserve keep given begin
            @call gamut_exchange_publish_prediction_with (Ptr{Cvoid}, Ptr{Int64}, Int64, Ptr{CAnswer}, Int64, Cstring, Ptr{Cvoid}) r ids length(ids) given length(given) cs(path) o
        end
    end
    return notice(err)
end

end # module
