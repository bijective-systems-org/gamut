# One set of calls for a study of either format, gamut/1 or gamut/2: what it
# holds, the values of a quantity, the mesh of a row, and writing one run by run
# or a column at a time (gamut/study.h). Rows, nodes, cells and the points of
# cells are positions from 1, as Julia counts, and so are they in messages; what
# is called an id is the producer's own number.

# --- what is given, as the core takes it ----------------------------------------------------

# Names and what belongs to them. "a" and :a are two keys of a Dict and one name. A Dict
# has no order, so its names go by the alphabet and a program writes the same file each time.
function named(what, d)
    d === nothing && return Pair{String,Any}[]
    d isa Union{AbstractDict,NamedTuple} ||
        throw(GamutError("", "$what gives each by its name, as (alpha=..., cl=...) or Dict(\"alpha\" => ...), not $(typeof(d)). " *
                             "A named tuple of one name ends in a comma, (alpha=...,)"))
    out = Pair{String,Any}[cs(k) => v for (k, v) in pairs(d)]
    d isa Dict && sort!(out; by=first)
    seen = Set{String}()
    for (name, _) in out
        name in seen && throw(GamutError("", "$what: $name is given twice", name))
        push!(seen, name)
    end
    return out
end

is_word(x) = x isa Union{AbstractString,Symbol}

# One number as a Float64, or refused where that would be another number.
function as_float64(x, name)
    y = try
        Float64(x)
    catch
        nothing                                   # a number that has no such conversion
    end
    y !== nothing && (y == x || isnan(y) && isnan(x)) && return y
    throw(GamutError("", x isa Integer ? "$name: $x is not exact as a float64, which holds every whole number only to 2^53" :
                         "$name: $x is not exact as a float64. If the nearest one is meant, give Float64 of it"))
end

function as_int64(x, name)
    x isa Real && !(x isa Bool) && isinteger(x) || throw(GamutError("", "$name takes whole numbers, not $(repr(x))"))
    typemin(Int64) <= x <= typemax(Int64) && x != 2.0^63 || throw(GamutError("", "$name: $x is outside int64's range"))
    return Int64(x)
end

# Numbers as Float64, Float32 or Int64, each the number that was given.
function exactly(a::AbstractArray, name)
    T = eltype(a)
    T in (Float64, Float32, Int64) && return a
    for x in a
        x isa Real && !(x isa Bool) && continue
        x isa Bool && throw(GamutError("", "$name takes numbers, not true or false; those are the categories of a label"))
        x isa AbstractArray && throw(GamutError("", "$name takes one array of numbers, not an array of arrays"))
        throw(GamutError("", "$name takes numbers, not $(repr(x))"))
    end
    T <: Union{Float16,Float32} && return Float32.(a)
    isempty(a) && return zeros(size(a))
    all(x -> x isa Integer, a) && return map(x -> as_int64(x, name), a)
    all(x -> x isa Union{Float16,Float32}, a) && return Float32.(a)
    return map(x -> as_float64(x, name), a)
end
floats(a, name) = eltype(a) === Float64 ? a : map(x -> as_float64(x, name), exactly(a, name))

# One list, never a table read as one, nor a text read as its letters.
function one_axis(v, what)
    v isa AbstractArray && ndims(v) != 1 && throw(GamutError("", "$what is one list, not an array of size $(size(v))"))
    v isa Union{AbstractString,Symbol,Number,Nothing,Missing,AbstractDict,NamedTuple} &&
        throw(GamutError("", "$what is one list, not $(repr(v))"))
    return collect(v)
end
one_list(v, what) = Int64[as_int64(x, what) for x in one_axis(v, what)]

# In C order. An array that does not count from 1 is copied to one that does.
c_order_of(a::AbstractArray{<:Any,0}) = [a[]]
c_order_of(a::AbstractArray) = c_order(all(r -> first(r) == 1, axes(a)) ? a : collect(a))

# --- the mesh -----------------------------------------------------------------------------

# Of the values on a mesh that are along directions in the study it came from: the array, its frame
# and those directions.
const Along = Dict{String,Tuple{Any,Union{Nothing,String},Vector{String}}}

"""
    GamutFile.Mesh(points, cells=nothing; point_data, cell_data, point_ids, cell_ids)

Points (points × 1 to 3 coordinates), the cells that join them, and values on
either. `cells` is `(celltypes, cell_offsets, cell_connectivity)`: a VTK type per
cell, where each cell starts in the connectivity and last where the last one ends,
and the points of the cells one after the other, all as positions from 1. Two
triangles are `([5, 5], [1, 4, 7], [1, 2, 3, 2, 4, 3])`.

`point_data` and `cell_data` hold arrays by name, a value per point or cell first.
`point_ids` and `cell_ids` are your own numbers for them, counted from 0 unless
given. A mesh from a study also has the `units` of its points, its `name` there,
and the `shape_id` of the stored shape it is, where the study gives one; and the
`frame` that its points are in, with `coordinates`, the names of theirs in that
frame, where the study says so. A study whose mesh is declared in other units or
another frame refuses it. `copy(mesh)` is a mesh of its own.
"""
mutable struct Mesh
    points::Matrix{<:Union{Float32,Float64}}
    celltypes::Vector{UInt8}
    cell_offsets::Vector{Int64}
    cell_connectivity::Vector{Int64}
    point_data::Dict{String,Any}
    cell_data::Dict{String,Any}
    point_ids::Union{Nothing,Vector{Int64}}      # nothing where they are counted from 0
    cell_ids::Union{Nothing,Vector{Int64}}
    units::Union{Nothing,String}
    name::Union{Nothing,String}
    shape_id::Union{Nothing,Int64}
    frame::Union{Nothing,String}
    coordinates::Union{Nothing,Vector{String}}
    from::Along
    function Mesh(points, cells=nothing; point_data=nothing, cell_data=nothing, point_ids=nothing, cell_ids=nothing)
        m = new()
        m.points = points
        cells = something(cells, (UInt8[], [1], Int64[]))
        (cells isa Union{Tuple,AbstractVector} && length(cells) == 3 && !(cells isa AbstractArray{<:Number})) ||
            throw(GamutError("", "cells are (celltypes, cell_offsets, cell_connectivity): a VTK type per cell; where " *
                                 "each cell starts, with the end of the last; and the points of the cells, from 1"))
        m.celltypes, m.cell_offsets, m.cell_connectivity = cells
        m.point_data, m.cell_data = point_data, cell_data
        m.point_ids, m.cell_ids = point_ids, cell_ids
        m.units = m.name = m.shape_id = m.frame = m.coordinates = nothing
        setfield!(m, :from, Along())
        return m
    end
end

function mesh_points(p)
    p isa AbstractMatrix && 1 <= size(p, 2) <= 3 ||
        throw(GamutError("", "points are a matrix, points × 1 to 3 coordinates, not " *
                             (p isa AbstractArray ? "an array of size $(size(p))" : "$(typeof(p))")))
    a = exactly(collect(p), "points")             # its own, whatever becomes of p
    return eltype(a) === Float32 ? a : floats(a, "points")
end

function mesh_ids(given, n, what)
    given === nothing && return nothing
    ids = one_list(given, what)
    length(ids) == n || throw(GamutError("", "$what: $(length(ids)) given for $n"))
    return ids
end

# What is set later is checked as what is given to make one.
function Base.setproperty!(m::Mesh, name::Symbol, v)
    set(x) = setfield!(m, name, x)
    name === :points && return set(mesh_points(v))
    name === :cell_offsets && return set(one_list(v, "cell_offsets"))
    name === :cell_connectivity && return set(one_list(v, "cell_connectivity"))
    name === :point_ids && return set(mesh_ids(v, m.n_points, "point_ids"))
    name === :cell_ids && return set(mesh_ids(v, m.n_cells, "cell_ids"))
    name in (:point_data, :cell_data) && return set(Dict{String,Any}(named(name, v)))
    name in (:units, :name, :frame) && return set(v === nothing ? nothing : cs(v))
    name === :coordinates && return set(v === nothing ? nothing : String[cs(c) for c in (is_word(v) ? [v] : one_axis(v, "coordinates"))])
    name === :shape_id && return set(v === nothing ? nothing : as_int64(v, "shape_id"))
    name === :celltypes || throw(GamutError("", "a mesh has no $name to set; it has $(join(MESH_FIELDS, ", "))"))
    types = one_list(v, "celltypes")
    all(t -> 0 <= t <= 255, types) || throw(GamutError("", "a cell type is a VTK type from 0 to 255"))
    return set(UInt8.(types))
end

function Base.getproperty(m::Mesh, name::Symbol)
    name === :n_points && return size(getfield(m, :points), 1)
    name === :n_cells && return length(getfield(m, :celltypes))
    name === :point_ids && return something(getfield(m, name), 0:m.n_points-1)
    name === :cell_ids && return something(getfield(m, name), 0:m.n_cells-1)
    return getfield(m, name)
end
const MESH_FIELDS = filter(!=(:from), fieldnames(Mesh))
Base.propertynames(::Mesh) = (MESH_FIELDS..., :n_points, :n_cells)
Base.copy(m::Mesh) = deepcopy(m)

function Base.show(io::IO, m::Mesh)
    list(d) = isempty(d) ? "none" : join(sort!(collect(keys(d))), ", ")
    print(io, "Mesh", m.name === nothing ? "" : " $(repr(m.name))",
          "\n  points      $(m.n_points), $(size(m.points, 2)) coordinates each", m.units === nothing ? "" : " in $(m.units)",
          m.frame === nothing ? "" : ", $(join(something(m.coordinates, String[]), ", ")) of $(m.frame)",
          "\n  cells       $(m.n_cells)", "\n  point data  ", list(m.point_data), "\n  cell data   ", list(m.cell_data))
end

# --- reading --------------------------------------------------------------------------------

"""
A study of `gamut/2` open to read, from `GamutFile.open`. Close it with `close`, or
use the do-block form. `println(study)` says what it holds.

`GamutFile.OpenStudy(study)` gives these calls to a study of `GamutFile.Exchange`, such as
the inputs of a request, which stays open.
"""
mutable struct OpenStudy
    handle::Ptr{Cvoid}
    path::String
    source::Any                  # the study of Exchange that this one reads, kept from the GC
    turn::ReentrantLock
    function OpenStudy(handle::Ptr{Cvoid}, path, source)
        s = new(handle, path, source, ReentrantLock())
        free = sym(:gamut_study_close)
        return finalizer(s) do x
            h = getfield(x, :handle)
            h == C_NULL || ccall(free, Cvoid, (Ptr{Cvoid},), h)
            setfield!(x, :handle, C_NULL)
        end
    end
end

# The two kinds of study that these calls read by position.
const Readable = Union{Study,OpenStudy}

function Base.close(s::OpenStudy)
    @lock Exchange.TURN @lock s.turn begin        # views of it are read in the turn of Exchange
        h, s.handle = s.handle, C_NULL
        h == C_NULL || ccall(sym(:gamut_study_close), Cvoid, (Ptr{Cvoid},), h)
        s.source = nothing
    end
    return nothing
end
Base.isopen(s::OpenStudy) = s.handle != C_NULL
Base.deepcopy_internal(s::OpenStudy, ::IdDict) =
    throw(GamutError("", "an open study cannot be copied, nor what holds it; open $(s.path) again"))
Base.copy(s::OpenStudy) = throw(GamutError("", "an open study cannot be copied; open $(s.path) again"))

function with_study(f, s::OpenStudy)
    try
        return f(s)
    finally
        close(s)
    end
end

# The core's handle for these calls, counting from 1.
function counted(h::Ptr{Cvoid})
    @mes gamut_study_count_from (Ptr{Cvoid}, Cint) h 1
    return h
end

# Runs f with that handle.
function core(f, s::OpenStudy)
    from = s.source
    from === nothing && return @lock s.turn GC.@preserve s f(live(s))
    return @lock Exchange.TURN @lock s.turn GC.@preserve s begin
        Exchange.handle(from)                     # refused once that study is released
        f(live(s))
    end
end
live(s::OpenStudy) = s.handle == C_NULL ? throw(GamutError("", "$(s.path) is closed")) : s.handle
function core(f, s::Study)
    need_reader(s)
    out = Ref{Ptr{Cvoid}}(C_NULL)
    @reading s begin
        @mes gamut_study_of (Ptr{Cvoid}, Ptr{Cvoid}, Cstring, Ref{Ptr{Cvoid}}) handle(s) C_NULL cs(s.path) out
        try
            f(counted(out[]))
        finally
            ccall(sym(:gamut_study_close), Cvoid, (Ptr{Cvoid},), out[])
        end
    end
end

core(f, s::Exchange.Study) = with_study(view -> core(f, view), OpenStudy(s))

row_total(h) = (n = Ref{Int64}(0); @mes(gamut_study_row_ids, (Ptr{Cvoid}, Ptr{Int64}, Int64, Ref{Int64}), h, C_NULL, 0, n); n[])
function row_numbers(h)
    ids, n = Vector{Int64}(undef, row_total(h)), Ref{Int64}(0)
    @mes gamut_study_row_ids (Ptr{Cvoid}, Ptr{Int64}, Int64, Ref{Int64}) h ids length(ids) n
    return ids
end
function core_strings(f)
    out = Ref{Ptr{Cvoid}}(C_NULL)
    f(out)
    return take_strings(out[])
end
function core_tree(f)
    out = Ref{Ptr{Cvoid}}(C_NULL)
    f(out)
    try
        return from_tree(out[])
    finally
        ccall(sym(:gamut_tree_free), Cvoid, (Ptr{Cvoid},), out[])
    end
end
core_names(h, kind) = core_strings(out -> @mes gamut_study_names (Ptr{Cvoid}, Cstring, Ref{Ptr{Cvoid}}) h cs(kind) out)
facts(h, name) = core_tree(out -> @mes gamut_study_describe (Ptr{Cvoid}, Cstring, Ref{Ptr{Cvoid}}) h cs(name) out)

function Base.getproperty(s::OpenStudy, name::Symbol)
    name === :format && return core(h -> unsafe_string(ccall(sym(:gamut_study_format), Cstring, (Ptr{Cvoid},), h)), s)
    name === :n_rows && return Int(core(row_total, s))
    name === :row_ids && return core(row_numbers, s)
    name === :notes && return core(h -> core_tree(out -> @mes gamut_study_notes (Ptr{Cvoid}, Ref{Ptr{Cvoid}}) h out), s)
    return getfield(s, name)
end
Base.propertynames(::OpenStudy) = (:path, :format, :n_rows, :row_ids, :notes)

"""
    names(study, kind)

The names of one kind: "inputs", "results", "other" (quantities whose producer said
neither), "labels" (including input labels), "constants", "meshes", "mesh_labels", "axes", "vectors"
(quantities that are the components of one), "correspondences" or "frames".
In a `gamut/2` model or prediction, the operations identify inputs even when a field has
no role or a label is categorical. The inputs of a `gamut/1` model come in
the order in which it reads them, and of a file with several models in that of the first. A `gamut/1` study also
takes "parameters", "arrays", "scalars", "node_fields" and its other groups, each by alphabet.
"""
names(s::Union{OpenStudy,Exchange.Study}, kind) = core(h -> core_names(h, kind), s)

"""
What `describe` gives: a Dict of what applies to the name, whose entries also read
as properties, so `d["units"]` and `d.units` are the same. A property that does not
apply is `nothing`.
"""
struct Info <: AbstractDict{String,Any}
    entries::Dict{String,Any}
    all::Dict{String,Any}
end
function Info(all::Dict{String,Any}, older=Dict{String,String}())
    clean = Dict{String,Any}(k => k == "bounds" && v !== nothing ? (v[1], v[2]) :
                                  k == "relation" && v isa AbstractDict ? Info(v) : v for (k, v) in all)
    entries = filter(((k, v),) -> v !== nothing && (k == "without_rows" || !(v isa AbstractVector && isempty(v))), clean)
    return Info(merge(entries, older), clean)        # an entry that gamut/1 had stays what it was
end
Base.length(d::Info) = length(getfield(d, :entries))
Base.iterate(d::Info, state...) = iterate(getfield(d, :entries), state...)
Base.get(d::Info, key, default) = get(getfield(d, :entries), key, default)
function Base.getproperty(d::Info, name::Symbol)
    all, key = getfield(d, :all), String(name)
    haskey(all, key) && return all[key]
    haskey(d, key) && return d[key]
    throw(GamutError("", "$(get(d, "name", "this")) has no $key; it has $(join(sort!(collect(keys(all))), ", "))"))
end
Base.propertynames(d::Info) = Tuple(Symbol.(sort!(collect(keys(getfield(d, :all))))))

"""
    describe(study, name=nothing)

What one name is, or without a name the file itself, by entries that also read as
properties.

For a revision, `ancestor_row_counts` gives the number of leading rows inherited
from each version in `ancestor_version_ids`.

A quantity or label has `units`; `at`, "row", "node" or "cell", `nothing` for a
constant; `mesh`; `role`, of an input or label or "result"; `dtype`; `bounds`; `axes`;
`categories`; `without_rows`, the categories of a gamut/2 group used by no row;
`relation`, what it is the standard deviation, quantile or derivative
of; `vector` and `component`; `frame`, whose direction the component is; `reference_values`,
the names of what it was made with; `run_group`; `long_name` and `description`. A vector has
`components`, and `directions`, those of its columns. A mesh has `units`, `dimensions`,
`varies` (`nothing` where it is the same in every row, "points" or "mesh"), `n_shapes`,
`n_points`, `n_cells`, and `positions`, the vector whose components are its points, if any;
and `frame` and `coordinates`, which of the coordinates of that frame they are. A frame has `parent`, `origin`, `axes` and
`cylindrical_axis`: the names of the vectors that hold its origin and its axes, or "same"
for that of the parent. A property that does not apply is `nothing`, and is no entry. The
entries that `gamut/1` stores as text stay text.
"""
describe(s::Union{OpenStudy,Exchange.Study}, name=nothing) = core(h -> Info(facts(h, name === nothing ? "" : string(name))), s)

summary_text(s) = core(h -> join(core_strings(out -> @mes gamut_study_summary (Ptr{Cvoid}, Ref{Ptr{Cvoid}}) h out), "\n"), s)
Base.show(io::IO, s::OpenStudy) = print(io, isopen(s) ? summary_text(s) : "GamutFile.OpenStudy($(repr(s.path)), closed)")

# Positions that a caller chose of n, as the core takes them: a pointer's array, or
# nothing for all of them; and whether it was a single one.
chosen(::Union{Nothing,Colon}, n, what) = nothing, false
function chosen(x, n, what)
    choice(why) = throw(GamutError("", "$what: a position, a list of them, a range, or one true or false for each; got $why"))
    x isa Integer && !(x isa Bool) && return [as_int64(x, what)], true
    x isa AbstractVector || choice(repr(x))
    if eltype(x) <: Bool
        length(x) == n() || throw(GamutError("", "$what: $(length(x)) true or false given for $(n())"))
        return findall(collect(x)), false
    end
    # Of a range that goes past the end, one position is enough for the core to name.
    x isa AbstractRange{<:Integer} && !isempty(x) &&
        for end_ in (first(x), last(x))
            1 <= end_ <= n() || return [as_int64(end_, what)], false
        end
    all(i -> i isa Integer && !(i isa Bool), x) || choice("$(eltype(x)) values")
    return Int64[as_int64(i, what) for i in collect(x)], false
end

function chosen_rows(h, rows, row_ids)
    row_ids === nothing && return chosen(rows, () -> row_total(h), "rows")
    rows === nothing || throw(GamutError("", "give rows, which are positions, or row_ids, not both"))
    single = row_ids isa Number
    ids = single ? [as_int64(row_ids, "row_ids")] : one_list(row_ids, "row_ids")
    out = similar(ids)
    @mes gamut_study_find_rows (Ptr{Cvoid}, Ptr{Int64}, Int64, Ptr{Int64}) h ids length(ids) out
    return out, single
end

# A part of one name, as the C calls take it.
struct Asked
    name::String
    rows::Union{Nothing,Vector{Int64}}
    place::Union{Nothing,String}
    sites::Union{Nothing,Vector{Int64}}
    dtype::Cint
    dims::Vector{Int64}
    kept::Vector{Int64}          # dims without those of a single row, node or cell
end

orn(x) = x === nothing ? C_NULL : x
orn(x::Vector{Int64}) = isempty(x) ? Int64[0] : x          # NULL is every one, and an empty choice none
len(x) = x === nothing ? 0 : length(x)

function part_shape(h, name, rows, place, sites)
    dtype, rank, dims = Ref{Cint}(0), Ref{Cint}(0), zeros(Int64, 16)
    where_ = place === nothing ? C_NULL : pointer(place)
    GC.@preserve place begin
        @mes gamut_study_shape (Ptr{Cvoid}, Cstring, Ptr{Int64}, Int64, Ptr{UInt8}, Ptr{Int64}, Int64, Ref{Cint}, Ref{Cint}, Ptr{Int64}, Cint) h cs(name) orn(rows) len(rows) where_ orn(sites) len(sites) dtype rank dims length(dims)
    end
    return dtype[], dims[1:rank[]]
end

function asked(h, name, rows, row_ids, nodes, cells)
    nodes === nothing || cells === nothing || throw(GamutError("", "$name: give nodes or cells, not both"))
    name = string(name)
    at, one_row = chosen_rows(h, rows, row_ids)
    place = cells !== nothing ? "cell" : nodes !== nothing ? "node" : nothing
    # The values of a mesh label have no rows.
    first_site = (place !== nothing || one_row) && name in core_names(h, "mesh_labels") ? 1 : 2
    sites, one_site = nothing, false
    if place !== nothing
        part_shape(h, name, at, place, Int64[])            # it must be there
        total() = part_shape(h, name, at, nothing, nothing)[2][first_site]
        sites, one_site = chosen(something(cells, nodes), total, place * "s")
    end
    dtype, dims = part_shape(h, name, at, place, sites)
    drop = [i for (i, gone) in ((1, one_row && first_site == 2), (first_site, one_site)) if gone]
    return Asked(name, at, place, sites, dtype, dims, dims[setdiff(1:length(dims), drop)])
end

function part(a::Asked, h, out, codes)
    n = length(something(out, codes))
    GC.@preserve a out codes begin
        @mes gamut_study_values (Ptr{Cvoid}, Cstring, Ptr{Int64}, Int64, Ptr{UInt8}, Ptr{Int64}, Int64, Cint, Ptr{Cvoid}, Ptr{UInt8}, Int64) h a.name orn(a.rows) len(a.rows) (a.place === nothing ? C_NULL : pointer(a.place)) orn(a.sites) len(a.sites) (out === nothing ? 0 : a.dtype) (out === nothing ? C_NULL : pointer(out)) (codes === nothing ? C_NULL : pointer(codes)) n
    end
end

"""
    values(study, name; rows=nothing, row_ids=nothing, nodes=nothing, cells=nothing)

The values of a quantity, label, axis or mesh label, as stored.

One value per row, or per row and node or cell of its mesh; then its own axes; and
for a vector one column per direction. A single row has no dimension for the rows,
and so for a single node or cell. A label gives its categories as text. A missing
value is NaN, and `reasons` says why.

`rows` are positions from 1 and `row_ids` the producer's numbers; `nodes` or `cells`
choose a part of a field. Each is one, a vector, a range, or true or false for each.
Where each row has a mesh of its own, read one row at a time.

A study of `GamutFile.Exchange` has its rows by ID, as in the calls there: `values`, `reasons`
and `mesh` take `row_ids` or `row_id` of it and no position.
"""
function Base.values(s::Readable, name; rows=nothing, row_ids=nothing, nodes=nothing, cells=nothing)
    return core(s) do h
        a = asked(h, name, rows, row_ids, nodes, cells)
        if a.dtype == 0
            texts = GC.@preserve a core_strings(out -> @mes gamut_study_texts (Ptr{Cvoid}, Cstring, Ptr{Int64}, Int64, Ptr{UInt8}, Ptr{Int64}, Int64, Ref{Ptr{Cvoid}}) h a.name orn(a.rows) len(a.rows) (a.place === nothing ? C_NULL : pointer(a.place)) orn(a.sites) len(a.sites) out)
            return from_c_order(texts, a.kept)
        end
        out = Vector{a.dtype == 5 ? Float32 : a.dtype == 4 ? Int64 : Float64}(undef, prod(a.dims; init=1))
        part(a, h, out, nothing)
        return from_c_order(out, a.kept)
    end
end

const REASON_WORDS = ["", "not observed", "failed", "withheld", "unspecified", "not applicable"]

"""
    reasons(study, name; rows=nothing, row_ids=nothing, nodes=nothing, cells=nothing)

Why values are missing, in words and in the shape `values` gives: "" where one is
there, or "not observed", "failed", "withheld", "unspecified" or "not applicable".
`gamut/1` stores no reason, so there it is "unspecified". For a changing mesh,
give its name for one reason per row. For positions stored as fields, give the
position vector's name for one reason per coordinate.
"""
function reasons(s::Readable, name; rows=nothing, row_ids=nothing, nodes=nothing, cells=nothing)
    return core(s) do h
        a = asked(h, name, rows, row_ids, nodes, cells)
        codes = Vector{UInt8}(undef, prod(a.dims; init=1))
        part(a, h, nothing, codes)
        return from_c_order([REASON_WORDS[c+1] for c in codes], a.kept)
    end
end

"""
    mesh(study, name=nothing; row=nothing, row_id=nothing, shape_id=nothing, reference=false, data=true)

The mesh of one row, a `GamutFile.Mesh`, with the values on it in `point_data` and
`cell_data`. The name can be left out where the study has one mesh.

`row` is a position from 1 and `row_id` the producer's number. A mesh that is the same
in every row needs neither, and then has no data. `shape_id` gives a stored shape
alone. `reference` gives the shape that a mesh with predicted or measured points is
compared with. `data=false` reads the points and cells alone.
"""
function mesh(s::Readable, name=nothing; row=nothing, row_id=nothing, shape_id=nothing, reference::Bool=false, data::Bool=true)
    count(!isnothing, (row, row_id, shape_id)) + reference <= 1 ||
        throw(GamutError("", "say which mesh by one of row, row_id, shape_id and reference"))
    row isa Union{Nothing,Integer} && row_id isa Union{Nothing,Integer} ||
        throw(GamutError("", "a mesh is that of one row; give one position or one ID"))
    which = reference ? 3 : shape_id !== nothing ? 2 : row === nothing && row_id === nothing ? 0 : 1
    m, on = core(s) do h
        of = which == 1 ? chosen_rows(h, row, row_id)[1][1] : which == 2 ? as_int64(shape_id, "shape_id") : 0
        given = name === nothing ? "" : string(name)
        n, cells, corners, id = (Ref{Int64}(0) for _ in 1:4)
        width, has = Ref{Cint}(0), Ref{Cint}(0)
        @mes gamut_study_mesh_size (Ptr{Cvoid}, Cstring, Cint, Int64, Ref{Int64}, Ref{Cint}, Ref{Int64}, Ref{Int64}, Ref{Cint}, Ref{Int64}) h cs(given) which of n width cells corners has id
        points, ids, cell_ids = Vector{Float64}(undef, n[] * width[]), Vector{Int64}(undef, n[]), Vector{Int64}(undef, cells[])
        types, offsets, corner = Vector{UInt8}(undef, cells[]), Vector{Int64}(undef, cells[] + 1), Vector{Int64}(undef, corners[])
        @mes gamut_study_mesh (Ptr{Cvoid}, Cstring, Cint, Int64, Int64, Cint, Int64, Int64, Ptr{Cdouble}, Ptr{Int64}, Ptr{UInt8}, Ptr{Int64}, Ptr{Int64}, Ptr{Int64}) h cs(given) which of n[] width[] cells[] corners[] points ids types offsets corner cell_ids
        m = Mesh(permutedims(reshape(points, Int(width[]), :)), (types, offsets, corner); point_ids=ids, cell_ids=cell_ids)
        m.name = isempty(given) ? core_names(h, "meshes")[1] : given
        of_mesh = facts(h, m.name)
        m.units, m.frame, m.coordinates = of_mesh["units"], of_mesh["frame"], of_mesh["coordinates"]
        m.shape_id = has[] == 0 ? nothing : id[]
        on(place) = which == 1 && data ? core_strings(out -> @mes gamut_study_mesh_data (Ptr{Cvoid}, Cstring, Cstring, Ref{Ptr{Cvoid}}) h m.name place out) : String[]
        m, [(to, of, [(field, facts(h, field)) for field in on(place)]) for (to, place) in ((m.point_data, "node"), (m.cell_data, "cell"))]
    end
    for (to, of, fields) in on, (field, d) in fields
        to[field] = values(s, field; rows=of)
        along = something(get(d, "directions", nothing), get(d, "component", nothing), Some(nothing))
        along === nothing || (m.from[field] = (to[field], d["frame"], along isa String ? [along] : along))
    end
    return m
end

# In the calls of Exchange `rows` are IDs, so a position would pass for one.
function by_id(f, s::Exchange.Study, position, given, id)
    given === nothing ||
        throw(GamutError("", "a study of GamutFile.Exchange has its rows by their IDs: give $id, or read the file with " *
                             "GamutFile.open, where $position counts from 1"))
    return with_study(f, OpenStudy(s))
end
Base.values(s::Exchange.Study, name; rows=nothing, part...) = by_id(view -> values(view, name; part...), s, "rows", rows, "row_ids")
reasons(s::Exchange.Study, name; rows=nothing, part...) = by_id(view -> reasons(view, name; part...), s, "rows", rows, "row_ids")
mesh(s::Exchange.Study, name=nothing; row=nothing, which...) = by_id(view -> mesh(view, name; which...), s, "row", row, "row_id")

"""
    GamutFile.OpenStudy(study)

The reading calls of `GamutFile` for a study of `GamutFile.Exchange`, which stays open.
"""
function OpenStudy(study::Exchange.Study)
    out = Ref{Ptr{Cvoid}}(C_NULL)
    @lock Exchange.TURN @mes gamut_study_of (Ptr{Cvoid}, Ptr{Cvoid}, Cstring, Ref{Ptr{Cvoid}}) C_NULL study "the study" out
    s = OpenStudy(out[], "the study", study)
    counted(out[])
    return s
end

# A study of gamut/2 from GamutFile.open for the calls of GamutFile.Exchange, open while it is.
function exchange(s::OpenStudy)
    s.source === nothing || return s.source
    return Exchange.Study(core(h -> ccall(sym(:gamut_study_exchange), Ptr{Cvoid}, (Ptr{Cvoid},), h), s), s)
end
exchange(s) = s
Exchange.live(s::OpenStudy) = core(identity, s)

function join_open(f, base, other, args...; remarks=nothing, kw...)
    # Opening the exchange view can fail before the join takes the report.
    remarks isa Vector{String} && empty!(remarks)
    return f(exchange(base), exchange(other), args...; remarks, kw...)
end
Exchange.create_revision(base::OpenStudy, batch, args...; kw...) = join_open(Exchange.create_revision, base, batch, args...; kw...)
Exchange.create_revision(base::Exchange.Study, batch::OpenStudy, args...; kw...) = join_open(Exchange.create_revision, base, batch, args...; kw...)
Exchange.add_results(base::OpenStudy, results, args...; kw...) = join_open(Exchange.add_results, base, results, args...; kw...)
Exchange.add_results(base::Exchange.Study, results::OpenStudy, args...; kw...) = join_open(Exchange.add_results, base, results, args...; kw...)
Exchange.prepare_request(model::Exchange.Contract, query::OpenStudy, args...; kw...) = Exchange.prepare_request(model, exchange(query), args...; kw...)
Base.show(io::IO, s::Exchange.Study) = print(io, getfield(s, :handle) == C_NULL ? "GamutFile.Exchange.Study, released" : summary_text(s))

# --- writing ------------------------------------------------------------------------------------

"""
A study being written, of either format, from `GamutFile.create`. Use the do-block
form, or call `close`, which finishes the file.

If an error ends the block, Gamut tries to save the runs already accepted.
For a study written by column, only a successful `close` saves the columns.
"""
mutable struct NewStudy
    handle::Ptr{Cvoid}
    path::String
    format::String
    columns::Bool
    rows::Int                    # of a study written by column
    building::Any                # the study of Exchange that columns are added to
    refused::Bool                # its caller was told why there is no file
    declared::Dict{String,String}      # what each name was declared as
    turn::ReentrantLock
    function NewStudy(handle::Ptr{Cvoid}, path, format, building=nothing)
        s = new(handle, path, format, building !== nothing, building === nothing ? 0 : Exchange.row_count(building),
                building, false, Dict{String,String}(), ReentrantLock())
        stop, free = sym(:gamut_writer_stop), sym(:gamut_writer_free)
        return finalizer(s) do x
            h = getfield(x, :handle)
            h == C_NULL && return
            getfield(x, :building) === nothing && !getfield(x, :refused) && getfield(x, :columns) &&
                print_at_once("Warning: $(x.path) was not written, and the columns added so far are lost. " *
                              "It was never closed: use the do-block form of create, or call close.\n")
            ccall(stop, Cint, (Ptr{Cvoid}, Cint, Ptr{Cvoid}), h, 1, C_NULL)
            ccall(free, Cvoid, (Ptr{Cvoid},), h)
            setfield!(x, :handle, C_NULL)
        end
    end
end

Base.isopen(s::NewStudy) = s.handle != C_NULL
Base.show(io::IO, s::NewStudy) = print(io, "GamutFile.NewStudy(", repr(s.path), ", ", s.format, isopen(s) ? "" : ", closed", ")")
Base.deepcopy_internal(s::NewStudy, ::IdDict) = throw(GamutError("", "a study being written cannot be copied"))
Base.copy(::NewStudy) = throw(GamutError("", "a study being written cannot be copied"))

# The runs of a gamut/1 study that open(path; mode="a") opened, given with the same call.
struct More
    study::Study
end

# The core's handle for what writes. It is asked for in each call, so that a study that is
# closed or released in the middle of a column refuses the rest.
function writer(s::NewStudy)
    s.building === nothing || Exchange.handle(s.building)
    s.handle == C_NULL && throw(GamutError("", "$(s.path) is closed"))
    return s.handle
end
function writer(m::More)
    s = m.study
    need_writer(s)
    f = handle(s)
    if s.more == C_NULL
        out = Ref{Ptr{Cvoid}}(C_NULL)
        @mes gamut_writer_add_to (Ptr{Cvoid}, Cstring, Ref{Ptr{Cvoid}}) f cs(s.path) out
        s.more = out[]
        @mes gamut_writer_count_from (Ptr{Cvoid}, Cint) s.more 1
    end
    return s.more
end
const Writer = Union{NewStudy,More}
Base.unsafe_convert(::Type{Ptr{Cvoid}}, w::Writer) = writer(w)
turn_of(s::NewStudy) = s.building === nothing ? s.turn : Exchange.TURN
turn_of(m::More) = m.study.turn

# A status-returning call on what writes: @put w name (types of the rest...) the rest...
macro put(w, name, types, args...)
    return esc(:(@lock turn_of($w) @mes $name (Ptr{Cvoid}, $(types.args...)) $w $(args...)))
end

# Takes back the run or column that was begun, unless its study is gone.
function drop(w::Writer)
    @lock turn_of(w) begin
        h = try
            writer(w)
        catch
            return nothing
        end
        ccall(sym(:gamut_writer_drop), Cint, (Ptr{Cvoid}, Ptr{Cvoid}), h, C_NULL)
    end
    return nothing
end

# What a call remarks on although it succeeds, such as arrays that are left out.
function remarked(path, status, err)
    check(status, err)
    remark = text(err[].message)
    isempty(remark) || @warn "$path: $remark"
    return nothing
end

"""
    close(study, path=nothing)

Finishes a study. If the path of a new `gamut/2` study was taken, close it
with another `path`. If an open reader blocks replacement, close the reader
and retry. If an append ends with a separate copy, the error names it and
the session is over.
"""
function Base.close(s::NewStudy, path=nothing)
    @lock s.turn begin
        s.handle == C_NULL && return nothing
        if path !== nothing
            @put s gamut_writer_move (Cstring,) cs(path)
            s.path = String(path)
        end
        err = Ref{CError}()
        status = ccall(sym(:gamut_writer_finish), Cint, (Ptr{Cvoid}, Ref{CError}), s, err)
        status == 0 ? release(s) : (s.refused = true)
        remarked(s.path, status, err)
    end
    return nothing
end
function release(s::NewStudy)
    h, s.handle = s.handle, C_NULL
    h == C_NULL || ccall(sym(:gamut_writer_free), Cvoid, (Ptr{Cvoid},), h)
    return nothing
end
# Preserve the error that ended the block, even if saving the runs also fails.
function give_up(s::NewStudy)
    @lock s.turn begin
        s.handle == C_NULL && return nothing
        try
            @put s gamut_writer_stop (Cint,) 1
        catch err
            @warn "$(s.path) could not be finished" exception=err
        finally
            release(s)
        end
    end
    return nothing
end

function with_study(f, s::NewStudy)
    r = try
        f(s)
    catch
        give_up(s)
        rethrow()
    end
    try
        close(s)
    catch
        s.format == "gamut/1" ? release(s) : give_up(s)
        rethrow()
    end
    return r
end

# Runs f with a dictionary as the core takes it.
function with_tree(f, entries)
    t = to_tree(entries)
    try
        return f(t)
    finally
        ccall(sym(:gamut_tree_free), Cvoid, (Ptr{Cvoid},), t)
    end
end

# --- declarations ---

# One entry of a declaration as the core takes it, the same value or refused.
function plain(name, key, x)
    x isa Type && return lowercase(string(x))                 # a dtype
    is_word(x) && return cs(x)
    x isa Bool && return x
    x isa Integer && return as_int64(x, "$name: $key")
    x isa Real && return as_float64(x, "$name: $key")
    x isa Union{AbstractArray,Tuple} ||
        throw(GamutError("", "$name: $key is text, a number or a list of them, not $(repr(x))"))
    list = one_axis(x, "$name: $key")
    all(is_word, list) && return String[cs(i) for i in list]
    key in ("categories", "labels", "axes", "vector") &&
        throw(GamutError("", "$name: $key are texts, not $(repr(list[findfirst(!is_word, list)]))"))
    key == "value" && return (a = exactly(list, "$name: value"); eltype(a) === Float32 ? Float64.(a) : a)
    return floats(list, "$name: $key")
end
# Names by the caller's words, such as those of reference values.
plain(name, key, x::Union{AbstractDict,NamedTuple}) = plain_entries("$name: $key", named("$name: $key", x))
plain_entries(name, d) = Dict{String,Any}(k => plain(name, k, v) for (k, v) in d if v !== nothing)

# A declaration by its entries: units alone, or a Dict or NamedTuple.
entries_of(name, v) =
    is_word(v) ? Dict{String,Any}("units" => cs(v)) :
    v isa Union{AbstractDict,NamedTuple} ? plain_entries(name, named(name, v)) :
    throw(GamutError("", "$name: give its units, or a named tuple or Dict with units, as (units=\"Pa\", at=\"node\")"))

label_entries(name, v) =
    v === Bool ? Dict{String,Any}("role" => "categorical", "categories" => ["false", "true"]) :
    is_word(v) ? Dict{String,Any}("role" => cs(v)) :
    v isa Union{AbstractDict,NamedTuple} ? entries_of(name, v) :
    throw(GamutError("", "$name: give the role of the label, or a named tuple or Dict, as (categories=[\"a\", \"b\"],)"))

mesh_label_entries(name, v) = v isa Union{AbstractDict,NamedTuple} ? entries_of(name, v) :
    throw(GamutError("", "$name: give a named tuple or Dict, as (at=\"cell\", categories=[\"wall\", \"inlet\"])"))

function constant_entries(name, v)
    d = v isa Tuple && length(v) == 2 ? ["value" => v[1], "units" => v[2]] :
        v isa Union{AbstractDict,NamedTuple} ? named(name, v) :
        throw(GamutError("", "$name: a constant is its value and its units, as (12.5, \"m2\")"))
    given = Dict{String,Any}(d)
    out = plain_entries(name, d)
    get(given, "value", 0) isa Union{Float16,Float32,AbstractArray{<:Union{Float16,Float32}}} && get!(out, "dtype", "float32")
    get(given, "units", "") === 1 && (out["units"] = "1")          # a number without units
    return out
end

# A frame by its description alone or by its entries. Numbers go to the core as they are given, which
# says what is wrong with them.
function frame_entries(name, v)
    is_word(v) && return Dict{String,Any}("description" => cs(v))
    v isa Union{AbstractDict,NamedTuple} ||
        throw(GamutError("", "$name: give the description of the frame, or a named tuple or Dict, as (parent=\"body\", origin=\"same\")"))
    return Dict{String,Any}(k => frame_part(name, k, x) for (k, x) in named(name, v) if x !== nothing)
end
function frame_part(name, key, x)
    x isa Tuple && length(x) == 2 && is_word(x[2]) && !is_word(x[1]) && (x = (value=x[1], units=x[2]))
    x isa Union{AbstractDict,NamedTuple} &&
        return Dict{String,Any}(k => frame_part(name, k, y) for (k, y) in named("$name: $key", x) if y !== nothing)
    x isa Union{AbstractArray,Tuple} && !any(is_word, x) || return plain(name, key, x)
    return floats(x isa Tuple ? collect(x) : x, "$name: $key")
end

function axis_entries(name, v)
    v isa Integer && !(v isa Bool) && return Dict{String,Any}("length" => as_int64(v, name))
    if v isa Tuple && length(v) == 2 && is_word(v[2]) && !is_word(v[1])
        v = (coordinates=v[1], units=v[2])
    elseif v isa Union{AbstractArray,Tuple}
        all(is_word, v) || throw(GamutError("", "$name: an axis of numbers has units, as ([10.0, 20.0], \"Hz\")", string(name)))
        v = (labels=v,)
    elseif !(v isa Union{AbstractDict,NamedTuple})
        throw(GamutError("", "$name: an axis is its values and units, as ([10.0, 20.0], \"Hz\"), its labels, as " *
                             "[\"real\", \"imaginary\"], or a length, not $(repr(v))"))
    end
    d = named(name, v)
    at = findfirst(p -> p[1] == "coordinates" && p[2] !== nothing, d)
    at === nothing && return plain_entries(name, d)
    out = plain_entries(name, deleteat!(copy(d), at))
    out["coordinates"] = floats(one_axis(d[at][2], "$name: coordinates"), "$name: coordinates")
    return out
end

const ORIGIN = (:file_id, :revision, :parent_revision, :computed_from_version_id, :derived_from_version_ids)
const NEW_TEXTS = (ORIGIN..., :writer, :title, :license, :references, :source, :portion_marking, :generalisation_group)
# Axes, frames and meshes first: quantities name them.
const NEW_KINDS = (:axes => ("axis", axis_entries), :frames => ("frame", frame_entries), :meshes => ("mesh", entries_of),
                   :labels => ("label", label_entries), :mesh_labels => ("mesh_label", mesh_label_entries),
                   :inputs => ("input", entries_of), :results => ("result", entries_of), :constants => ("constant", constant_entries))
# What only the older form of create takes, and what only this one does.
const OLDER_WORDS = (:parameters, :arrays, :scalars, :fields, :mesh, :per, :coordinates, :precision, :round_bits)
const NEWER_WORDS = (:format, :inputs, :results, :meshes, :axes, :frames, :notes, :n_rows, :row_ids, ORIGIN...)

function add_to_two(path)
    out = Ref{Ptr{Cvoid}}(C_NULL)
    @mes gamut_writer_add_to (Ptr{Cvoid}, Cstring, Ref{Ptr{Cvoid}}) C_NULL cs(path) out
    s = NewStudy(out[], String(path), "gamut/2")
    try
        @put s gamut_writer_count_from (Cint,) 1
        for (_, (kind, _)) in NEW_KINDS
            names = core_strings(out -> @put s gamut_writer_names (Cstring, Ref{Ptr{Cvoid}}) kind out)
            for name in names
                s.declared[name] = kind
            end
        end
    catch
        release(s)
        rethrow()
    end
    return s
end

function Base.getproperty(s::NewStudy, name::Symbol)
    name === :row_ids || return getfield(s, name)
    @lock turn_of(s) begin
        n = Ref{Int64}(0)
        @put s gamut_writer_row_ids (Ptr{Int64}, Int64, Ref{Int64}) C_NULL 0 n
        ids = Vector{Int64}(undef, n[])
        @put s gamut_writer_row_ids (Ptr{Int64}, Int64, Ref{Int64}) ids length(ids) n
        return ids
    end
end
Base.propertynames(::NewStudy) = (fieldnames(NewStudy)..., :row_ids)

function new_study(path, format, kw)
    mixed = intersect(keys(kw), OLDER_WORDS)
    isempty(mixed) || throw(GamutError("", "$(first(mixed)) belongs to the earlier form of create, which has none of " *
                                           "$(join(NEWER_WORDS, ", ")); use one form"))
    allowed = (NEW_TEXTS..., first.(NEW_KINDS)..., :notes, :n_rows, :row_ids, :compression)
    unknown = setdiff(keys(kw), allowed)
    isempty(unknown) || throw(GamutError("", "unknown keyword $(first(unknown)); the declarations are $(join(allowed, ", "))"))
    out = Ref{Ptr{Cvoid}}(C_NULL)
    @mes gamut_writer_new (Cstring, Cstring, Ref{Ptr{Cvoid}}) cs(path) cs(format) out
    s = NewStudy(out[], String(path), String(format))
    try
        @put s gamut_writer_count_from (Cint,) 1
        set(key, value) = @put s gamut_writer_set (Cstring, Cstring) key cs(value)
        for key in NEW_TEXTS
            v = get(kw, key, nothing)
            v === nothing && continue
            if key in (:revision, :parent_revision)
                v = as_int64(v, key)
            elseif key === :derived_from_version_ids && !is_word(v)
                v = join((cs(x) for x in one_axis(v, key)), "/")
            end
            set(String(key), v)
        end
        level = get(kw, :compression, true)
        level === true || set("compression", level === false ? 0 : as_int64(level, "compression"))
        for (key, (kind, entries)) in NEW_KINDS, (name, v) in named(key, get(kw, key, nothing))
            with_tree(t -> (@put s gamut_writer_declare (Cstring, Cstring, Ptr{Cvoid}) kind cs(name) t), entries(name, v))
            s.declared[name] = kind
        end
        notes = named("notes", get(kw, :notes, nothing))
        isempty(notes) || add_notes!(s, notes)
        n, ids = get(kw, :n_rows, nothing), get(kw, :row_ids, nothing)
        if n !== nothing || ids !== nothing
            given = ids === nothing ? nothing : one_list(ids, "row_ids")
            n = n === nothing ? length(given) : as_int64(n, "n_rows")
            given === nothing || n == length(given) || throw(GamutError("", "n_rows is $n and row_ids has $(length(given))"))
            @put s gamut_writer_rows (Ptr{Int64}, Int64) orn(given) n
            s.columns, s.rows = true, n
        end
        @put s gamut_writer_start ()
    catch
        release(s)
        rethrow()
    end
    return s
end

function add_notes!(s::NewStudy, notes)
    for (key, value) in notes
        value isa Union{Nothing,Missing} &&
            throw(GamutError("", "$key: a note is text, an integer or a float, not $(repr(value))"))
    end
    with_tree(t -> (@put s gamut_writer_note (Ptr{Cvoid},) t), plain_entries("notes", notes))
    return nothing
end
set_note!(s::NewStudy, key, value) = add_notes!(s, [cs(key) => value])

# --- run by run ---

# The points of a mesh in C order, and the IDs of its points and cells where they
# are not counted from 0.
function mesh_arrays(m::Mesh)
    function own(what, n)
        ids = getfield(m, what)
        ids === nothing && return C_NULL
        length(ids) == n || throw(GamutError("", "the mesh has $(length(ids)) $what for $n; give those of the new ones"))
        return all(i -> ids[i] == i - 1, 1:n) ? C_NULL : ids
    end
    length(m.cell_offsets) == m.n_cells + 1 ||
        throw(GamutError("", "the mesh has $(m.n_cells) celltypes and $(length(m.cell_offsets)) cell_offsets; there is one more of these"))
    return (units=m.units === nothing ? C_NULL : m.units, points=c_order(m.points), point_ids=own(:point_ids, m.n_points),
            cell_ids=own(:cell_ids, m.n_cells))
end
as_mesh(m::Union{Mesh,AbstractString,Symbol}, what) = m      # or the reason why there is none, which the core checks
as_mesh(m, what) = throw(GamutError("", "$what: a mesh is a GamutFile.Mesh, or the reason why there is none, not $(typeof(m))"))

# One text per value: a category, "true" or "false" for a Bool.
is_category(x) = is_word(x) || x isa Bool
function categories_of(v, name)
    for x in v
        is_category(x) || throw(GamutError("", x isa Union{Nothing,Missing} ?
            "$name: a label is never missing; name it, or leave the run out" : "$name: a category is text, not $(repr(x))"))
    end
    return String[cs(x) for x in vec(c_order_of(v))]
end

"""
    add_run!(study, values=nothing; mesh=nothing, meshes=nothing, reasons=nothing, row_id=nothing, shape_id=nothing)

Adds one run to a study from the form of `GamutFile.create` that declares `inputs` and
`results`, and returns its row ID.

`values` gives every input, result and label by name, in the units declared: a number,
an array for a result on a mesh or with axes, and text for a label. For a result that
the run does not have, give NaN; or in `gamut/2` the reason, "not observed", "failed",
"withheld", "unspecified", or "not applicable" where the run has nothing that could have
a value.

A field can miss some of its values, which are then NaN. In `gamut/2` `reasons` says why, by
name: an array of these words in the size of the values, "" where there is one; or one
word for all that are NaN, as `reasons=(cp="failed",)`. A NaN without a reason is stored
as "unspecified", and `close` logs how many there are of each result.

`mesh` is the mesh of the run, a `GamutFile.Mesh`, or `meshes` gives each by name where the
study has several. A declared result that is an array on it is taken from there; other
arrays are left out, with a warning the first time. A mesh that is the same in every
run is needed once. Where every run has a mesh of its own in `gamut/2`, a run without one
says why in its place, as `mesh="failed"`, and leaves out the results on it.

In `gamut/2`, `row_id` numbers the run, 0, 1, 2 and so on unless given,
and `shape_id` names the shape that several runs have, so that it is stored once: a
number, or one by mesh name. A run that is refused leaves nothing behind.

A study that `GamutFile.open(path; mode="a")` opened takes `values` and `mesh` in the
same way.
"""
function add_run!(s::NewStudy, values=nothing; mesh=nothing, meshes=nothing, reasons=nothing, row_id=nothing, shape_id=nothing)
    s.columns && throw(GamutError("", "this study is written by column; use add_quantity!, or create it without n_rows"))
    mesh === nothing || meshes === nothing || throw(GamutError("", "give mesh, or meshes by name, not both"))
    meshes isa Mesh && throw(GamutError("", "meshes gives each by its name; give one as mesh"))
    given = mesh !== nothing ? ["" => mesh] : named("meshes", meshes)
    ids = shape_id === nothing ? Dict{String,Any}() :
          shape_id isa Union{AbstractDict,NamedTuple} ? Dict{String,Any}(named("shape_id", shape_id)) : Dict{String,Any}("" => shape_id)
    for name in keys(ids)
        name in first.(given) || isempty(name) && length(given) == 1 ||
            throw(GamutError("", isempty(name) ? "a shape_id goes with a mesh of the run" :
                                 "shape_id names $name, which is not among the meshes of the run"))
    end
    @lock s.turn begin
        return give_run(s, s.format, s.declared, named("values", values), named("reasons", reasons), given, ids, row_id)
    end
end

# Whatever is refused on the way, here or by the core, takes the run back.
function give_run(w::Writer, format, declared, values, reasons, meshes, shape_ids, row_id)
    @put w gamut_writer_run ()
    got, err = Ref{Int64}(0), Ref{CError}()
    try
        for (name, v) in values
            give_value(w, format, declared, name, v)
        end
        for (name, why) in reasons
            give_reasons(w, name, why)
        end
        for (name, m) in meshes
            give_mesh(w, format, declared, name, as_mesh(m, isempty(name) ? "mesh" : name), get(shape_ids, name, get(shape_ids, "", nothing)))
        end
        id = row_id === nothing ? 0 : as_int64(row_id, "row_id")
        status = ccall(sym(:gamut_writer_add), Cint, (Ptr{Cvoid}, Cint, Int64, Ref{Int64}, Ref{CError}), w, row_id === nothing ? 0 : 1, id, got, err)
        check(status, err)
    catch
        drop(w)
        rethrow()
    end
    remarked(w isa More ? w.study.path : w.path, 0, err)
    return got[]
end

function give_value(w::Writer, format, declared, name, v)
    is_category(v) && return @put w gamut_writer_text (Cstring, Cstring) cs(name) cs(v)
    a = v isa AbstractArray ? v : fill(v)
    buf, wrong = try
        present_numbers(format, a, name), nothing
    catch e
        e isa GamutError || rethrow()
        # The core refuses a name that is not declared, and knows those that a frame declared.
        zeros(prod(size(a); init=1)), e
    end
    wrong !== nothing && get(declared, name, "") in ("input", "result", "field", "vector") && throw(wrong)
    @put w gamut_writer_value (Cstring, Cint, Cint, Ptr{Int64}, Ptr{Cvoid}) cs(name) DTYPE[eltype(buf)] ndims(a) Int64[size(a)..., 0] buf
    wrong === nothing || throw(wrong)
    return nothing
end

function give_reasons(w::Writer, name, why)
    is_word(why) && return @put w gamut_writer_reason (Cstring, Cstring) cs(name) cs(why)
    codes, dims = reason_codes(name, why)
    @put w gamut_writer_reasons (Cstring, Cint, Ptr{Int64}, Ptr{UInt8}) cs(name) length(dims) Int64[dims..., 0] codes
end

# Has the core compare the frame and the directions that a mesh, or a value on it, came with and those declared.
function in_frame(w::Writer, name, place, field, frame, along)
    strs, ptrs = cstrings(along)
    GC.@preserve strs @put w gamut_writer_mesh_frame (Cstring, Ptr{UInt8}, Ptr{UInt8}, Ptr{UInt8}, Ptr{Ptr{UInt8}}, Int64) cs(name) place field frame ptrs length(ptrs)
end
in_frame(w::Writer, name, m::Mesh) =
    m.frame === nothing || in_frame(w, name, C_NULL, C_NULL, m.frame, something(m.coordinates, String[]))

function give_mesh(w::Writer, format, declared, name, m, shape_id)
    numbered, number = shape_id === nothing ? (0, 0) : (1, as_int64(shape_id, "shape_id"))
    is_word(m) && return @put w gamut_writer_no_mesh (Cstring, Cstring, Cint, Int64) cs(name) cs(m) numbered number
    g = mesh_arrays(m)
    in_frame(w, name, m)
    @put w gamut_writer_mesh (Cstring, Ptr{UInt8}, Int64, Cint, Cint, Ptr{Cvoid}, Ptr{Int64}, Int64, Ptr{UInt8}, Ptr{Int64}, Int64, Ptr{Int64}, Ptr{Int64}, Cint, Int64) cs(name) g.units m.n_points size(m.points, 2) DTYPE[eltype(g.points)] g.points g.point_ids m.n_cells m.celltypes m.cell_offsets length(m.cell_connectivity) m.cell_connectivity g.cell_ids numbered number
    for (place, data) in (("node", m.point_data), ("cell", m.cell_data)), (field, v) in data
        array, frame, along = get(m.from, field, (nothing, nothing, String[]))
        array === v && in_frame(w, name, place, field, something(frame, C_NULL), along)       # of a new array nothing is known
        haskey(declared, field) || (v = [0.0])            # named, for the core to say that it is left out
        v isa AbstractArray && ndims(v) > 0 || throw(GamutError("", "$field: an array on a mesh has a value per point or cell, not $(repr(v))"))
        if !isempty(v) && all(is_category, v)
            strs, ptrs = cstrings(categories_of(v, field))
            GC.@preserve strs @put w gamut_writer_mesh_texts (Cstring, Cstring, Cstring, Ptr{Ptr{UInt8}}, Int64) cs(name) place cs(field) ptrs length(ptrs)
            continue
        end
        buf = present_numbers(format, v, field)
        @put w gamut_writer_mesh_data (Cstring, Cstring, Cstring, Ptr{Cvoid}, Cint, Cint, Ptr{Int64}, Ptr{Cvoid}) cs(name) place cs(field) C_NULL DTYPE[eltype(buf)] ndims(v) Int64[size(v)...] buf
    end
end

function present_numbers(format, v, name)
    any(ismissing, v) && throw(GamutError("", "$name holds a missing value; give NaN there" *
                                              (format == "gamut/1" ? "" : ", and its reason in reasons")))
    return exactly(c_order_of(v), name)
end

# What each name of a gamut/1 study is, for the runs that are added to it.
function declared_in(s::Study)
    s.kind == "data" || return nothing
    out = Dict{String,String}(name => what for (kind, what) in (("inputs", "input"), ("labels", "label"), ("mesh_labels", "mesh_label"),
                                                                ("results", "result"), ("vectors", "vector")) for name in names(s, kind))
    for (name, what) in out
        what == "result" && describe(s, name).at != "row" && (out[name] = "field")
    end
    return out
end

# Whether a run has a field, a vector or a reason among its values, which the earlier call
# has no place for.
as_new(s::Study, values) = s.declared !== nothing && values isa Union{AbstractDict,NamedTuple} &&
    any(((name, v),) -> (what = get(s.declared, string(name), ""); what in ("field", "vector") || what == "result" && is_word(v)), pairs(values))

function add_more!(s::Study, values, mesh)
    need_writer(s)
    s.declared === nothing && throw(GamutError("", "this study was declared by its parts, so give fields, points and cells; one " *
                                                   "declared with inputs, results and meshes takes a mesh"))
    given = mesh === nothing ? Pair{String,Any}[] : ["" => mesh]
    return @alone s give_run(More(s), "gamut/1", s.declared, named("values", values), [], given, Dict{String,Any}(), nothing)
end

# --- by column ---

# What adds columns: a study whose rows were given to create, and one being built with
# GamutFile.Exchange.
function columns(f, s::NewStudy)
    s.columns || throw(GamutError("", "this study is written run by run; to add columns, tell create the rows with " *
                                      "n_rows or row_ids (gamut/2)"))
    return @lock s.turn f(s)
end
function columns(f, study::Exchange.Study)
    @lock study.turn begin                        # another task waits for the whole column
        study.writer === nothing || throw(GamutError("", "a column is being added to this study; end it first"))
        s = @lock Exchange.TURN begin
            out = Ref{Ptr{Cvoid}}(C_NULL)
            @mes gamut_writer_of (Ptr{Cvoid}, Ref{Ptr{Cvoid}}) study out
            study.writer = NewStudy(out[], "the study", "gamut/2", study)
        end
        try
            @put s gamut_writer_count_from (Cint,) 1
            return f(s)
        finally
            @lock Exchange.TURN begin
                study.writer = nothing
                release(s)
            end
        end
    end
end
const Columned = Union{NewStudy,Exchange.Study}

given_words(name; kw...) = plain_entries(name, (string(k) => v for (k, v) in kw))

# Ends what f gives in parts, or drops it where that is refused.
function end_or_drop(f, s::NewStudy)
    try
        f()
        @put s gamut_writer_end ()
    catch
        drop(s)
        rethrow()
    end
    return nothing
end

"""
    add_mesh!(study, name, mesh; units, varies=nothing, shape_ids=nothing, shape_of_row=nothing, group=nothing,
              positions=nothing, reference=true, counts=nothing, frame=nothing, coordinates=nothing, long_name=nothing,
              description=nothing)

Adds a mesh to a study written by column, or to one being built with
`GamutFile.Exchange`.

`mesh` is one `GamutFile.Mesh`, the same in every row. With `varies`, "points" or "mesh", it
is a vector or an iterator of one for each row in order; or of one for each shape,
where `shape_of_row` says which shape each row has, as a position from 1. Where it varies
as "mesh", the reason in place of one, such as "failed", says why there is none.
`shape_ids` are your numbers for the shapes. Or `group` names a label of the rows, of the role "group",
and there is one shape for each of its categories, in their order.

Meshes that differ in their cells are stored one after the other, and their sizes must
be known first: `counts` gives the numbers of points, the numbers of cells and the length
of all their connectivity together. Without it they are all held in memory to be
counted.

`positions` is for a shape that a model predicts or that was measured with an
uncertainty: it names the vector that holds the points of each row, which is then
added as a quantity on this mesh. `mesh` gives the cells, and its own points are a shape
to compare with, unless `reference` is false.

`frame` names the frame that the points are in, and `coordinates` which of its coordinates
they have, as in `create`.
"""
function add_mesh!(s::Columned, name, mesh; units, varies=nothing, shape_ids=nothing, shape_of_row=nothing, group=nothing,
                   positions=nothing, reference::Bool=true, counts=nothing, frame=nothing, coordinates=nothing, long_name=nothing,
                   description=nothing)
    entries = given_words(name; units, varies, positions, group, frame, coordinates, long_name, description, reference=reference ? nothing : false)
    each_own = varies !== nothing && string(varies) == "mesh"
    counts === nothing || each_own || throw(GamutError("", "$name: counts are for a mesh that varies as \"mesh\"; leave them out"))
    counts === nothing || counts isa Union{Tuple,AbstractVector} && length(counts) == 3 ||
        throw(GamutError("", "$name: counts has three parts, the numbers of points, the numbers of cells and the length of all " *
                             "their connectivity together"))
    if varies === nothing
        mesh isa Union{AbstractVector,Tuple} && throw(GamutError("", "$name: one mesh is the same in every row. To give several, say what varies, \"points\" or \"mesh\""))
        is_word(mesh) && throw(GamutError("", "$name: without varies it is one mesh for every row, not $(repr(mesh))"))
        shapes = [as_mesh(mesh, name)]
    else
        mesh isa Union{Mesh,AbstractString,Symbol} && throw(GamutError("", "$name: it varies, so give a mesh for each row, as a vector or an iterator"))
        shapes = mesh
        if each_own && counts === nothing
            shapes = Any[is_word(as_mesh(m, name)) ? m : copy(m) for m in mesh]     # an iterator can give one mesh that it moves
            sizes(f) = Int64[is_word(m) ? 0 : f(m) for m in shapes]
            counts = (sizes(m -> m.n_points), sizes(m -> m.n_cells), sum(sizes(m -> length(m.cell_connectivity))))
        end
    end
    rows = shape_of_row === nothing ? nothing : one_list(shape_of_row, "shape_of_row")
    ids = shape_ids === nothing ? nothing : one_list(shape_ids, "shape_ids")
    points, cells, corners = each_own ? (one_list(counts[1], "counts"), one_list(counts[2], "counts"), as_int64(counts[3], "counts")) :
                             (nothing, nothing, 0)
    return columns(s) do w
        n = varies === nothing ? 1 : group !== nothing ? (points === nothing ? -1 : length(points)) :
            shapes isa Union{AbstractVector,Tuple} ? length(shapes) : ids !== nothing ? length(ids) :
            rows !== nothing ? maximum(rows; init=0) : w.rows
        points === nothing || length(points) == length(cells) == n ||
            throw(GamutError("", "$name: counts has $(length(points)) numbers of points and $(length(cells)) of cells for $n shapes"))
        # The first mesh that is there says how many coordinates a point has.
        next, before = iterate(shapes), String[]
        while next !== nothing && is_word(as_mesh(next[1], name))
            push!(before, cs(next[1]))
            next = iterate(shapes, next[2])
        end
        width, left = 3, String[]
        if next !== nothing
            first = next[1]
            width, left = size(first.points, 2), String[string(k) for d in (first.point_data, first.cell_data) for k in keys(d)]
        end
        with_tree(entries) do t
            @put w gamut_writer_begin_mesh (Cstring, Ptr{Cvoid}, Cint, Int64, Ptr{Int64}, Ptr{Int64}, Int64, Ptr{Int64}, Ptr{Int64}, Int64) cs(name) t width n orn(ids) orn(rows) len(rows) orn(points) orn(cells) corners
        end
        function shape(m)
            is_word(m) && return @put w gamut_writer_no_shape (Cstring,) cs(m)
            g = mesh_arrays(m)
            in_frame(w, name, m)
            @put w gamut_writer_shape (Ptr{UInt8}, Int64, Cint, Cint, Ptr{Cvoid}, Ptr{Int64}, Int64, Ptr{UInt8}, Ptr{Int64}, Int64, Ptr{Int64}, Ptr{Int64}) g.units m.n_points size(m.points, 2) DTYPE[eltype(g.points)] g.points g.point_ids m.n_cells m.celltypes m.cell_offsets length(m.cell_connectivity) m.cell_connectivity g.cell_ids
        end
        end_or_drop(w) do
            foreach(shape, before)
            while next !== nothing
                shape(as_mesh(next[1], name))
                next = iterate(shapes, next[2])
            end
        end
        isempty(left) || @warn "$name: add_mesh! stores the mesh and not the arrays on it, which are $(join(left, ", ")). " *
                               "Add those that you need with add_quantity! or add_label!"
        nothing
    end
end

"""
    add_frame!(study, name, description=nothing; parent=nothing, origin=nothing, axes=nothing, cylindrical_axis=nothing,
               long_name=nothing)

Adds a frame to a study written by column, or to one being built with `GamutFile.Exchange`, by the
words of `frames` in `create`.

It comes after its parent, and before the meshes and quantities that name it. The vectors that
hold its origin and its axes can follow, with `add_quantity!`, and are needed when the study is
closed.
"""
function add_frame!(s::Columned, name, description=nothing; parent=nothing, origin=nothing, axes=nothing, cylindrical_axis=nothing,
                    long_name=nothing)
    entries = frame_entries(name, (; description, parent, origin, axes, cylindrical_axis, long_name))
    return columns(s) do w
        with_tree(t -> (@put w gamut_writer_declare (Cstring, Cstring, Ptr{Cvoid}) "frame" cs(name) t), entries)
        nothing
    end
end

"""
    add_quantity!(study, name, units, values; role=nothing, mesh=nothing, at=nothing, axes=nothing, dtype=nothing,
                  reasons=nothing, lower=nothing, upper=nothing, vector=nothing, frame=nothing, component=nothing,
                  reference_values=nothing, of=nothing, statistic=nothing, q=nothing, method=nothing,
                  with_respect_to=nothing, run_group=nothing, long_name=nothing, description=nothing)

Adds a quantity for all rows to a study written by column, or to one being built with
`GamutFile.Exchange`.

`values` is one array: a value per row; or per row and node or cell of `mesh`, "node"
unless `at` says "cell"; then its `axes`, which `create` declares; and for a `vector` one
column per direction. Or it is an iterator of parts for one larger than memory: arrays
that follow each other, each some whole rows or one row. Where each row has a mesh of
its own, each part is one row.

`role` is "result", or for an input "design", "condition" or "time"; without it the study
does not say which it is. `dtype` is that of the values unless given. The other words are
those of a declaration in `create`.

A missing value is NaN. `reasons` says why, for each in an array of the same size, "" where
there is a value: "not observed", "failed", "withheld", "unspecified" or "not applicable",
or the codes of `GamutFile.Exchange`; or one of these words, which all the values that are
NaN have. Of parts, each can be a tuple, `(values, reasons)`. A NaN without a reason is
stored as "unspecified", and the call logs how many there are.
"""
function add_quantity!(s::Columned, name, units, values; role=nothing, mesh=nothing, at=nothing, axes=nothing, dtype=nothing,
                       reasons=nothing, lower=nothing, upper=nothing, vector=nothing, frame=nothing, component=nothing,
                       reference_values=nothing, of=nothing, statistic=nothing, q=nothing, method=nothing,
                       with_respect_to=nothing, run_group=nothing, long_name=nothing, description=nothing)
    entries = given_words(name; units, role, mesh, at, axes, dtype, lower, upper, vector, frame, component, reference_values,
                          of, statistic, q, method, with_respect_to, run_group, long_name, description)
    values isa AbstractVector{<:Tuple{Number,Vararg{Number}}} &&
        throw(GamutError("", "$name: give a table as a matrix, a row for each row"))
    values isa Union{AbstractString,Symbol,Nothing,Missing,AbstractDict} &&
        throw(GamutError("", "$name takes an array of numbers, or an iterator of arrays, not $(repr(values))"))
    whole = values isa Number || values isa AbstractArray && (eltype(values) <: Number || !any(v -> v isa Union{AbstractArray,Tuple}, values))
    every = is_word(reasons)                   # one word for all that are NaN, in parts too
    whole || reasons === nothing || every ||
        throw(GamutError("", "$name: give the reasons of parts with each part, as (values, reasons)"))
    each = whole ? [(values, every ? nothing : reasons)] : (p isa Tuple{Any,Any} ? p : (p, nothing) for p in values)
    laid((v, why)) = quantity_part(name, v, why)
    return columns(s) do w
        next = dtype === nothing ? iterate(each) : nothing        # its type is that of the quantity
        ready = next === nothing ? nothing : laid(next[1])
        code = ready === nothing ? DTYPE[Float64] : DTYPE[eltype(ready[1])]
        with_tree(entries) do t
            @put w gamut_writer_begin_quantity (Cstring, Ptr{Cvoid}, Cint) cs(name) t code
        end
        give((buf, dims, codes)) = @put w gamut_writer_part (Cint, Cint, Ptr{Int64}, Ptr{Cvoid}, Ptr{UInt8}) DTYPE[eltype(buf)] length(dims) Int64[dims..., 0] buf codes
        end_or_drop(w) do
            every && @put w gamut_writer_reason (Cstring, Cstring) cs(name) cs(reasons)
            if dtype === nothing
                while next !== nothing
                    give(ready)
                    next = iterate(each, next[2])
                    next === nothing || (ready = laid(next[1]))
                end
            else
                foreach(p -> give(laid(p)), each)
            end
        end
    end
end

# One part in C order, its size, and its reasons as codes.
function quantity_part(name, v, why)
    a = v isa AbstractArray ? v : fill(v)
    buf = present_numbers("gamut/2", a, name)
    why === nothing && return buf, size(a), C_NULL
    codes, dims = reason_codes(name, why)
    is_word(why) && return buf, size(a), UInt8[isnan(x) ? codes[1] : 0 for x in buf]
    dims == size(a) || throw(GamutError("", "$name: reasons have the size $dims and the values $(size(a))"))
    return buf, dims, codes
end

# Why each value is missing, in words or codes: as codes in C order, and their size.
function reason_codes(name, given)
    why = given isa AbstractArray ? given : fill(given)
    codes = map(c_order_of(why)) do w
        if w isa Integer && !(w isa Bool)                  # a code of Exchange
            0 <= w < length(REASON_WORDS) || throw(GamutError("", "$name: a reason code is 0 to $(length(REASON_WORDS) - 1), not $w"))
            return UInt8(w)
        end
        k = is_word(w) ? findfirst(==(string(w)), REASON_WORDS) : nothing
        k === nothing && throw(GamutError("", "$name: the reason $(repr(w)) is none of \"\", " *
                                              join(repr.(REASON_WORDS[2:end]), ", ")))
        return UInt8(k - 1)
    end
    return collect(UInt8, codes), size(why)
end

"""
    add_label!(study, name, values; role=nothing, categories=nothing, mesh=nothing, at=nothing, long_name=nothing,
               description=nothing)

Adds a label to a study written by column, or to one being built with
`GamutFile.Exchange`: a category for each row, as text; or with `mesh` and `at`, "node" or
"cell", one for each node or cell of a mesh, as text or as whole numbers.

`role` of a label of the rows is "categorical" unless given; `categories` lists those that
come first, and others follow as they appear. One that `create` declared in `labels` needs
only its values.
"""
function add_label!(s::Columned, name, values; role=nothing, categories=nothing, mesh=nothing, at=nothing, long_name=nothing,
                    description=nothing)
    entries = given_words(name; role, categories, mesh, at, long_name, description)
    v = one_axis(values, name)
    whole = eltype(v) <: Integer && !(eltype(v) <: Bool) || !isempty(v) && all(x -> x isa Integer && !(x isa Bool), v)
    strs, ptrs = whole ? (String[], C_NULL) : cstrings(categories_of(v, name))
    codes = whole ? one_list(v, name) : C_NULL
    return columns(s) do w
        GC.@preserve strs with_tree(entries) do t
            @put w gamut_writer_label (Cstring, Ptr{Cvoid}, Ptr{Ptr{UInt8}}, Ptr{Int64}, Int64) cs(name) t ptrs codes length(v)
        end
        nothing
    end
end
