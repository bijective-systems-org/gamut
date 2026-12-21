"""
    GamutFile.Exchange

The opt-in gamut-draft/2 coupled-study exchange
(`experimental/exchange/SPEC.md`), over the core the rest of the package
uses. Its functions need a core built with `-DGAMUT_EXPERIMENTAL_EXCHANGE=ON`;
the first one called on another core says so. The `gamut/1` functions work
with either core. The draft and these functions may change without notice.

It converts types and positions, nothing more: every rule is the core's.
Values keep the element type they are given, `Float64`, `Float32` or
`Int64`; nothing is converted. Arrays have the logical axes in order, as
`describe` reports them: rows, then sites or cells, then fixed
axes, so `values[row, site, k]`. They cross to the core in C order. An
array of another size is refused, never reshaped or transposed. Row, site
and cell IDs are `Int64`. Label codes are an `Int32` or `Int64` vector,
stored and read back in that width. Reason codes are a `UInt8` array of the values'
size. Points are `sites × dimensions` `Float64`. A span selects 1-based
positions of a named dimension, `"band" => 2:3`. Cell offsets keep the
stored 0-based convention, as everywhere in the package.

A study, contract or request is released by `release`, at the end of its
do-block, or when the GC finalizes it. A view, such as a contract's
`layout` or a request's `inputs`, keeps its owner alive and is refused once
the owner is released.
"""
module Exchange

using Libdl
import ..GamutFile
using ..GamutFile: GamutError

const CError = GamutFile.CError
const DTYPE = GamutFile.DTYPE
# A missing category and the literal category "missing" have different meanings.
cs(value::AbstractString) = GamutFile.cs(value)
cs(value) = throw(GamutError("", "text is required, not $(typeof(value))"))

const NAME_SIZE = 256        # GAMUT_EXCHANGE_NAME_SIZE
const TEXT_SIZE = 65536      # GAMUT_EXCHANGE_TEXT_SIZE
# The collections names lists: GAMUT_EXCHANGE_SUPPORTS, _QUANTITIES, _AXES,
# _ROW_LABELS, _MESH_LABELS
const SUPPORTS, QUANTITIES, AXES, ROW_LABELS, MESH_LABELS = 1, 2, 4, 5, 6
# Why a value is missing: GAMUT_EXCHANGE_PRESENT, _NOT_OBSERVED, _FAILED,
# _WITHHELD, _UNSPECIFIED
const PRESENT, NOT_OBSERVED, FAILED, WITHHELD, UNSPECIFIED = 0x00, 0x01, 0x02, 0x03, 0x04
# The readers identify names: GAMUT_EXCHANGE_V1_DATA, _V1_MODEL, _STUDY, _CONTRACT
const V1_DATA, V1_MODEL, STUDY, CONTRACT = 1, 2, 3, 5

const ROLES = Dict(1 => "row", 2 => "sites", 3 => "axis", 4 => "samples", 5 => "cells",
                   6 => "cell_samples")
const ROLE_CODES = Dict(v => k for (k, v) in ROLES)
const AXIS_KINDS = Dict(1 => "coordinates", 2 => "labels", 3 => "index")
const TYPES = Dict(4 => Int64, 5 => Float32, 6 => Float64)
const CODE_TYPES = Dict(3 => Int32, 4 => Int64)      # a label's code width: GAMUT_INT32, GAMUT_INT64
const ROW_VALUES, SITE_VALUES, CELL_VALUES = 1, 2, 3
const NOTE_TEXT, NOTE_INT64, NOTE_FLOAT64 = 1, 2, 3

# --- the draft in the core ----------------------------------------------------------------

# The draft is a build option: a core without it lacks every gamut_exchange_*
# function, so the first draft call says how to get one.
function check_draft(h::Ptr{Cvoid}, path)
    Libdl.dlsym(h, :gamut_exchange_format; throw_error=false) === nothing &&
        throw(GamutError("", "$path was built without the gamut-draft/2 exchange. Build the " *
                             "core with -DGAMUT_EXPERIMENTAL_EXCHANGE=ON, set GAMUT_LIBRARY " *
                             "to it and restart Julia"))
    return nothing
end

const READY = Ref(false)

function xsym(name::Symbol)
    if !READY[]
        GamutFile.sym(:gamut_version)       # loads the core and checks its major version
        check_draft(GamutFile.HANDLE[], GamutFile.library_path())
        READY[] = true
    end
    return GamutFile.sym(name)
end

# A status-returning draft call: @call name (argument types...) arguments...
# Returns the error structure, whose message may carry a notice on success.
macro call(name, types, args...)
    quote
        local err = Ref{CError}()
        local status = ccall(xsym($(QuoteNode(name))), Cint, ($(types.args...), Ref{CError}),
                             $(map(esc, args)...), err)
        GamutFile.check(status, err)
        err
    end
end

notice(err) = GamutFile.text(err[].message)

format() = unsafe_string(ccall(xsym(:gamut_exchange_format), Cstring, ()))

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
    free = xsym(free_symbol(x))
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
    h == C_NULL || view || ccall(xsym(free_symbol(x)), Cvoid, (Ptr{Cvoid},), h)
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
        throw(GamutError("", "unknown code width $code; use a core from the same checkout"))
    return CODE_TYPES[Int(code)]
end

# A label's ordered dictionary, one entry per call of entry_at(position, buffer, length).
function dictionary(entry_at, n)
    buf, len = zeros(UInt8, NAME_SIZE), Ref{Csize_t}(0)
    return String[(entry_at(p, buf, len); String(buf[1:len[]])) for p in 0:n-1]
end

function reason_codes(reasons, values, what)
    reasons isa AbstractArray{UInt8} ||
        throw(GamutError("", "$what reasons: an array of UInt8 codes is required, not $(typeof(reasons))"))
    size(reasons) == size(values) ||
        throw(GamutError("", "$what reasons: size $(size(reasons)) given, the values' $(size(values)) required"))
    return GamutFile.c_order(reasons)
end

function spans_of(spans)
    keep, out = String[], CSpan[]
    spans === nothing && return keep, out
    for (d, r) in (spans isa NamedTuple ? pairs(spans) : spans)
        r isa AbstractUnitRange{<:Integer} ||
            throw(GamutError("", "span $(repr(d)): a range of 1-based positions is required, not $(repr(r))"))
        name = cs(d isa Symbol ? String(d) : d)   # NamedTuple keys are symbols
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

# --- opening ------------------------------------------------------------------------------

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
    Exchange.open_study(path)

A study or prediction file, checked against the draft, as a study the
builders refuse. With a function, released after it.
"""
function open_study(path::AbstractString)
    out = Ref{Ptr{Cvoid}}(C_NULL)
    @call gamut_exchange_open (Cstring, Ref{Ptr{Cvoid}}) cs(path) out
    return Study(out[])
end
open_study(f::Function, path::AbstractString) = with(f, open_study(path))

"""    Exchange.open_contract(path)    A model contract file, checked against the draft. Opening it runs nothing."""
function open_contract(path::AbstractString)
    out = Ref{Ptr{Cvoid}}(C_NULL)
    @call gamut_exchange_open_contract (Cstring, Ref{Ptr{Cvoid}}) cs(path) out
    return Contract(out[])
end
open_contract(f::Function, path::AbstractString) = with(f, open_contract(path))

# --- building -----------------------------------------------------------------------------

"""    set_text!(study, key, value)    "file_id", "title", "marking", ...; `nothing` removes it."""
set_text!(s::Study, key, value) =
    (@call gamut_exchange_set_text (Ptr{Cvoid}, Cstring, Ptr{UInt8}) s cs(key) opt(value); nothing)

"""    set_notes!(study, entries)    Replaces all public notes: text, Int64 or Float64 values."""
function set_notes!(s::Study, entries::AbstractDict)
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
        @call gamut_exchange_set_notes (Ptr{Cvoid}, Ptr{CNote}, Int64) s notes length(notes)
    end
    return nothing
end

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

"""    add_support!(study, name, units, site_ids, points)    A fixed support; points are sites × dimensions."""
function add_support!(s::Study, name, units, site_ids, points)
    ids = ids_of(site_ids, "$name site IDs")
    points isa AbstractMatrix{Float64} ||
        throw(GamutError("", "$name points: a Float64 matrix, sites × dimensions, is required, not $(typeof(points))"))
    size(points, 1) == length(ids) ||
        throw(GamutError("", "$name points: size $(size(points)) given, one row per site ($(length(ids))) required"))
    p = GamutFile.c_order(points)
    @call gamut_exchange_add_support_nd (Ptr{Cvoid}, Cstring, Cstring, Int64, Ptr{Int64}, Int64, Ptr{Float64}, Int64) s cs(name) cs(units) size(points, 2) ids length(ids) p length(p)
    return nothing
end

"""
    set_cells!(study, support, ids, types, offsets, node_ids)

Cells on a fixed support: Int64 cell IDs, UInt8 VTK types, 0-based offsets
into `node_ids` (one more than cells), and the ordered site IDs of each cell.
"""
function set_cells!(s::Study, support, ids, types, offsets, node_ids)
    cells = ids_of(ids, "$support cell IDs")
    types isa AbstractVector{UInt8} ||
        throw(GamutError("", "$support cell types: a vector of UInt8 VTK types is required, not $(typeof(types))"))
    t = Vector{UInt8}(types)
    o, n = ids_of(offsets, "$support cell offsets"), ids_of(node_ids, "$support node IDs")
    @call gamut_exchange_set_cells (Ptr{Cvoid}, Cstring, Ptr{Int64}, Int64, Ptr{UInt8}, Int64, Ptr{Int64}, Int64, Ptr{Int64}, Int64) s cs(support) cells length(cells) t length(t) o length(o) n length(n)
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
(`[row, site, axes...]`), of size the core plans for the declaration.
`reasons`, when given, holds a `UInt8` code per value; a missing value is
`NaN` beside its nonzero code.
"""
add_typed_quantity!(s::Study, name, units, values; axes=(), support=nothing, reasons=nothing) =
    add_values!(s, name, units, values, axes, support, reasons, false)

"""    add_cell_quantity!(study, name, units, values, support; axes=(), reasons=nothing)    Values `[row, cell, axes...]`."""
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

"""
    add_row_label!(study, name, role, categories, codes)

One category per row, after the rows: `codes[r]` is the 0-based position
of row `r`'s entry in the ordered vector or tuple `categories`. Role
"group", "categorical", "split" or "status". The codes are an `Int32` or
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

One code per site (`dimension` "sites") or cell ("cells") of a fixed
support, in its order, an `Int32` or `Int64` vector, the width stored.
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

# --- new files ----------------------------------------------------------------------------

"""
    Exchange.create(study, path)

Publishes the study at a new path. Returns the core's notice after
publication ("" when it has none); a failure raises and publishes nothing.
"""
create(s::Study, path::AbstractString) =
    notice(@call gamut_exchange_create (Ptr{Cvoid}, Cstring) s cs(path))

# An operation's numbers: named arrays kept in their type and packed in C
# order with their size. An empty dictionary is C_NULL.
function tree(numbers::AbstractDict, what)
    isempty(numbers) && return C_NULL
    out = Ref{Ptr{Cvoid}}(C_NULL)
    @call gamut_tree_new (Ref{Ptr{Cvoid}},) out
    t = out[]
    try
        for (key, a) in numbers
            a isa AbstractArray && ndims(a) >= 1 && eltype(a) in (UInt8, Int32, Int64, Float64) ||
                throw(GamutError("", "$what numbers $(repr(key)): an array of UInt8, Int32, Int64 or " *
                                     "Float64 is required, not $(typeof(a)); nothing is converted"))
            buf = GamutFile.c_order(a)
            shape = Int64[size(a)...]
            @call gamut_tree_set_array (Ptr{Cvoid}, Cstring, Cint, Ptr{Cvoid}, Int64, Cint, Ptr{Int64}) t cs(key) DTYPE[eltype(a)] buf length(buf) ndims(a) shape
        end
    catch
        ccall(xsym(:gamut_tree_free), Cvoid, (Ptr{Cvoid},), t)
        rethrow()
    end
    return t
end

"""
    create_contract(layout, model_id, revision, operations, path; parent=nothing)

Publishes a model contract at a new path. The study `layout`, without rows
or identity, declares the quantities, and each `Operation` binds
them by name. Returns the core's notice after publication.
"""
function create_contract(layout::Study, model_id, revision, operations, path::AbstractString; parent=nothing)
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
            t = tree(something(op.numbers, Dict{String,Any}()), op.name)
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
            @call gamut_exchange_create_contract (Ref{CContractSpec}, Cstring) spec cs(path)
        end
        return notice(err)
    finally
        for t in trees
            ccall(xsym(:gamut_tree_free), Cvoid, (Ptr{Cvoid},), t)
        end
    end
end

# --- inspecting ---------------------------------------------------------------------------

"""    text(study, key)    "file_id", "marking", "title", ...; `nothing` when absent."""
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
                                throw(GamutError("", "unknown public note kind $(kind[]); use a core " *
                                                     "from the same checkout"))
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

"""    names(study, what)    The names of the SUPPORTS, QUANTITIES, AXES, ROW_LABELS or MESH_LABELS."""
function names(s::Study, what::Integer)
    what in (SUPPORTS, QUANTITIES, AXES, ROW_LABELS, MESH_LABELS) ||
        throw(GamutError("", "names lists SUPPORTS, QUANTITIES, AXES, ROW_LABELS or MESH_LABELS, not $what"))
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
        throw(GamutError("", "unknown element type $(code[]); use a core from the same checkout"))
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

"""    constant(study, name)    A constant's one value in its stored type."""
function constant(s::Study, name)
    i = find(s, QUANTITIES, name)
    rank_of(s, i) == 0 || throw(GamutError("", "$name has dimensions; read it with block"))
    T = type_at(s, i)
    v = Vector{T}(undef, 1)
    @call gamut_exchange_quantity_typed_values (Ptr{Cvoid}, Int64, Cint, Ptr{Cvoid}, Int64, Ptr{UInt8}, Int64, Ptr{Int64}, Ptr{Int64}) s i DTYPE[T] v 1 C_NULL 0 C_NULL C_NULL
    return v[1]
end

"""    support(study, name)    `(units, site_ids, points)` of a fixed support, points sites × dimensions."""
function support(s::Study, name)
    i = find(s, SUPPORTS, name)
    units, n, dims = zeros(UInt8, NAME_SIZE), Ref{Int64}(0), Ref{Int64}(0)
    @call gamut_exchange_support (Ptr{Cvoid}, Int64, Ptr{UInt8}, Csize_t, Ptr{UInt8}, Csize_t, Ref{Int64}) s i C_NULL 0 units NAME_SIZE n
    @call gamut_exchange_support_dimensions (Ptr{Cvoid}, Int64, Ref{Int64}) s i dims
    ids, points = Vector{Int64}(undef, n[]), Vector{Float64}(undef, dims[] * n[])
    @call gamut_exchange_support_sites_nd (Ptr{Cvoid}, Int64, Int64, Ptr{Int64}, Int64, Ptr{Float64}, Int64) s i dims[] ids length(ids) points length(points)
    return (units=from_buffer(units), site_ids=ids, points=GamutFile.from_c_order(points, [n[], dims[]]))
end

"""    cells(study, support)    `(ids, types, offsets, node_ids)` of a fixed support's cells, or `nothing`."""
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
        label, len = zeros(UInt8, NAME_SIZE), Ref{Csize_t}(0)
        positions = map(0:n[]-1) do p
            @call gamut_exchange_axis_label (Ptr{Cvoid}, Int64, Int64, Ptr{UInt8}, Csize_t, Ref{Csize_t}) s i p label NAME_SIZE len
            String(label[1:len[]])
        end
    elseif k == "index"
        positions = collect(Int64, 1:n[])
    else
        throw(GamutError("", "unknown axis kind $(kind[]); use a core from the same checkout"))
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
        @call gamut_exchange_row_label_category (Ptr{Cvoid}, Int64, Int64, Ptr{UInt8}, Csize_t, Ref{Csize_t}) s i p buf NAME_SIZE len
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
        @call gamut_exchange_mesh_label_category (Ptr{Cvoid}, Int64, Int64, Ptr{UInt8}, Csize_t, Ref{Csize_t}) s i p buf NAME_SIZE len
    end
    codes = Vector{code_type(dtype[])}(undef, count[])
    @call gamut_exchange_mesh_label_codes (Ptr{Cvoid}, Int64, Ptr{UInt8}, Cint, Cint, Ptr{Cvoid}, Int64, Ptr{Int64}) s i on role[] dtype[] codes length(codes) C_NULL
    return (support=from_buffer(on), dimension=ROLES[Int(role[])],
            categories=isempty(categories) ? nothing : categories, codes=codes)
end

"""
    block(study, name, rows; spans=nothing)

The values and reason codes of a row quantity or a node field on fixed
sites, for the rows whose IDs `rows` holds, in that order. Each span
selects 1-based positions of one named dimension, `"band" => 2:3`. The
block keeps the quantity's rank and element type.
"""
block(s::Study, name, rows; spans=nothing) = read_block(s, name, nothing, rows, spans)

"""    cell_block(study, name, support, rows; spans=nothing)    As `block`, for a field on the cells of a fixed support."""
cell_block(s::Study, name, support, rows; spans=nothing) = read_block(s, name, cs(support), rows, spans)

function read_block(s::Study, name, on, rows, spans)
    r = ids_of(rows, "row IDs")
    i = find(s, QUANTITIES, name)
    T = type_at(s, i)
    extents = zeros(Int64, rank_of(s, i))
    keep, chosen = spans_of(spans)
    function copy_block(values, n_values, reasons, n_reasons)
        if on === nothing
            @call gamut_exchange_typed_block (Ptr{Cvoid}, Int64, Ptr{UInt8}, Ptr{Int64}, Int64, Ptr{CSpan}, Int64, Ptr{Int64}, Int64, Cint, Ptr{Cvoid}, Int64, Ptr{UInt8}, Int64, Ptr{Int64}, Int64, Ptr{Int64}, Int64, Ptr{Int64}, Ptr{Int64}) s i C_NULL r length(r) chosen length(chosen) extents length(extents) DTYPE[T] values n_values reasons n_reasons C_NULL 0 C_NULL 0 C_NULL C_NULL
        else
            @call gamut_exchange_cell_block (Ptr{Cvoid}, Int64, Cstring, Ptr{Int64}, Int64, Ptr{CSpan}, Int64, Ptr{Int64}, Int64, Cint, Ptr{Cvoid}, Int64, Ptr{UInt8}, Int64, Ptr{Int64}, Ptr{Int64}) s i on r length(r) chosen length(chosen) extents length(extents) DTYPE[T] values n_values reasons n_reasons C_NULL C_NULL
        end
    end
    GC.@preserve keep begin
        copy_block(C_NULL, 0, C_NULL, 0)      # the extents, before allocating
        values = Vector{T}(undef, prod(extents; init=1))
        reasons = Vector{UInt8}(undef, length(values))
        copy_block(values, length(values), reasons, length(reasons))
    end
    return (values=GamutFile.from_c_order(values, extents), reasons=GamutFile.from_c_order(reasons, extents))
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

"""    copy(contract, path)    Publishes the whole contract unchanged at a new path; returns the core's notice."""
function copy(c::Contract, path::AbstractString)
    live(c)
    err = GC.@preserve c begin
        @call gamut_exchange_create_contract (Ptr{CContractSpec}, Cstring) c.view cs(path)
    end
    return notice(err)
end

"""
    prepare_request(contract, query, rows, result_id, result_revision)

Checks a request to apply every operation to the rows of `query` whose
Int64 IDs `rows` holds, in that order, for a result identified as
`(result_id, result_revision)`. Nothing is computed. With a function,
the request is released after it.
"""
function prepare_request(c::Contract, query::Study, rows, result_id, result_revision)
    r = ids_of(rows, "row IDs")
    out = Ref{Ptr{Cvoid}}(C_NULL)
    @call gamut_exchange_prepare_request (Ptr{Cvoid}, Ptr{Cvoid}, Ptr{Int64}, Int64, Cstring, Int64, Ref{Ptr{Cvoid}}) c query r length(r) cs(result_id) int64(result_revision, "result_revision") out
    return Request(out[])
end
prepare_request(f::Function, c::Contract, query::Study, rows, result_id, result_revision) =
    with(f, prepare_request(c, query, rows, result_id, result_revision))

# --- requests -----------------------------------------------------------------------------

"""
    inputs(request)

A view of the selected study: the requested rows in order, each input with
the contract's declaration and the query's values, the supports, axes and
labels they use, and the contract's constants. Read-only, without identity.
"""
inputs(r::Request) = Study(load(r).inputs, r)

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
    publish(request, rows, answers, path)

Publishes one `Answer` per result, in any order, for the request's
rows in its order, with an attribution naming both sources and every
binding. Returns the core's notice after publication. A refusal publishes
nothing and leaves the request as it was, to answer again.
"""
function publish(r::Request, rows, answers, path::AbstractString)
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
    err = GC.@preserve keep given begin
        @call gamut_exchange_publish_prediction (Ptr{Cvoid}, Ptr{Int64}, Int64, Ptr{CAnswer}, Int64, Cstring) r ids length(ids) given length(given) cs(path)
    end
    return notice(err)
end

end # module
