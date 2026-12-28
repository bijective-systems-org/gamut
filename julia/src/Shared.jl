# One set of calls for a study of either format, gamut/1 or gamut/2: what it
# holds, the values of a quantity, the mesh of a row, and writing one run by run
# or a column at a time (gamut/study.h). Rows, nodes, cells and the points of
# cells are positions from 1, as Julia counts, and so are they in messages; what
# is called an id is the producer's own number.

# --- the mesh -----------------------------------------------------------------------------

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
and the `shape_id` of the stored shape it is, where the study gives one.
"""
mutable struct Mesh
    points::Matrix{<:Union{Float32,Float64}}
    celltypes::Vector{UInt8}
    cell_offsets::Vector{Int64}
    cell_connectivity::Vector{Int64}
    point_data::Dict{String,Any}
    cell_data::Dict{String,Any}
    point_ids::Vector{Int64}
    cell_ids::Vector{Int64}
    units::Union{Nothing,String}
    name::Union{Nothing,String}
    shape_id::Union{Nothing,Int64}
    function Mesh(points, cells=nothing; point_data=nothing, cell_data=nothing, point_ids=nothing, cell_ids=nothing)
        points isa AbstractMatrix && 1 <= size(points, 2) <= 3 ||
            throw(GamutError("", "points are a matrix, points × 1 to 3 coordinates"))
        p = eltype(points) === Float32 ? Matrix(points) : float64_exactly(Matrix(points), "points")
        cells = something(cells, (UInt8[], [1], Int64[]))
        (cells isa AbstractArray{<:Number} || length(cells) != 3) &&
            throw(GamutError("", "cells are (celltypes, cell_offsets, cell_connectivity): a VTK type per cell; where " *
                                 "each cell starts, with the end of the last; and the points of the cells, from 1"))
        types = int64_exactly(cells[1], "cell types")
        all(t -> 0 <= t <= 255, types) || throw(GamutError("", "a cell type is a VTK type from 0 to 255"))
        ids(given, n, what) = given === nothing ? collect(Int64, 0:n-1) :
            length(given) == n ? int64_exactly(given, what) : throw(GamutError("", "$what: $(length(given)) given for $n"))
        data(d) = Dict{String,Any}(pairs_of(d))
        return new(p, UInt8.(types), int64_exactly(cells[2], "cell offsets"), int64_exactly(cells[3], "cell connectivity"),
                   data(point_data), data(cell_data), ids(point_ids, size(p, 1), "point_ids"),
                   ids(cell_ids, length(types), "cell_ids"), nothing, nothing, nothing)
    end
end

function Base.getproperty(m::Mesh, name::Symbol)
    name === :n_points && return size(getfield(m, :points), 1)
    name === :n_cells && return length(getfield(m, :celltypes))
    return getfield(m, name)
end
Base.propertynames(::Mesh) = (fieldnames(Mesh)..., :n_points, :n_cells)

function Base.show(io::IO, m::Mesh)
    list(d) = isempty(d) ? "none" : join(sort!(collect(keys(d))), ", ")
    print(io, "Mesh", m.name === nothing ? "" : " $(repr(m.name))",
          "\n  points      $(m.n_points), $(size(m.points, 2)) coordinates each", m.units === nothing ? "" : " in $(m.units)",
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

# The two kinds of study that these calls read.
const Readable = Union{Study,OpenStudy,Exchange.Study}

function Base.close(s::OpenStudy)
    @lock s.turn begin
        h, s.handle = s.handle, C_NULL
        h == C_NULL || ccall(sym(:gamut_study_close), Cvoid, (Ptr{Cvoid},), h)
        s.source = nothing
    end
    return nothing
end
Base.isopen(s::OpenStudy) = s.handle != C_NULL
Base.deepcopy_internal(s::OpenStudy, ::IdDict) =
    throw(GamutError("", "an open study cannot be copied, nor what holds it; open $(s.path) again"))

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
    @lock s.turn begin
        s.handle == C_NULL && throw(GamutError("", "$(s.path) is closed"))
        s.source === nothing || Exchange.handle(s.source)          # refused once that study is released
        return GC.@preserve s f(s.handle)
    end
end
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

function core(f, s::Exchange.Study)
    view = OpenStudy(s)
    try
        return core(f, view)
    finally
        close(view)
    end
end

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
neither), "labels", "constants", "meshes", "mesh_labels", "axes", "vectors"
(fields that are the components of one) or "correspondences". A `gamut/1` study also
takes "parameters", "arrays", "scalars", "node_fields" and its other groups.
"""
names(s::OpenStudy, kind) = core(h -> core_names(h, kind), s)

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
    entries = filter(((k, v),) -> v !== nothing && !(v isa AbstractVector && isempty(v)), clean)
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

A quantity or label has `units`; `at`, "row", "node" or "cell", `nothing` for a
constant; `mesh`; `role`, of an input or label or "result"; `dtype`; `bounds`; `axes`;
`categories`; `relation`, what it is the standard deviation, quantile or derivative
of; `vector` and `component`; `run_group`; `long_name` and `description`. A vector has
`components`. A mesh has `units`, `dimensions`, `varies` (`nothing` where it is the same
in every row, "points" or "mesh"), `n_shapes`, `n_points`, `n_cells`, and `positions`, the
vector whose components are its points, if any. A property that does not apply is
`nothing`, and is no entry. The entries that `gamut/1` stores as text stay text.
"""
describe(s::OpenStudy, name=nothing) = core(h -> Info(facts(h, name === nothing ? "" : string(name))), s)

summary_text(s) = core(h -> join(core_strings(out -> @mes gamut_study_summary (Ptr{Cvoid}, Ref{Ptr{Cvoid}}) h out), "\n"), s)
Base.show(io::IO, s::OpenStudy) = print(io, isopen(s) ? summary_text(s) : "GamutFile.OpenStudy($(repr(s.path)), closed)")

# Positions that a caller chose of n, as the core takes them: a pointer's array, or
# nothing for all of them; and whether it was a single one.
chosen(::Union{Nothing,Colon}, n, what) = nothing, false
function chosen(x::Integer, n, what)
    x isa Bool && throw(GamutError("", "$what: a position, a list of them, a range, or one true or false for each"))
    return Int64[x], true
end
function chosen(v::AbstractVector, n, what)
    if eltype(v) <: Bool && !isempty(v)
        length(v) == n() || throw(GamutError("", "$what: $(length(v)) true or false given for $(n())"))
        return collect(Int64, findall(v)), false
    end
    eltype(v) <: Integer || isempty(v) ||
        throw(GamutError("", "$what: a position, a list of them, a range, or one true or false for each; got $(eltype(v)) values"))
    return Int64[i for i in v], false
end
chosen(x, n, what) = throw(GamutError("", "$what: a position, a list of them, a range, or one true or false for each; got $(typeof(x))"))

function chosen_rows(h, rows, row_ids)
    row_ids === nothing && return chosen(rows, () -> row_total(h), "rows")
    rows === nothing || throw(GamutError("", "give rows, which are positions, or row_ids, not both"))
    ids = row_ids isa AbstractArray ? one_list(row_ids, "row_ids") : int64_exactly([row_ids], "row_ids")
    out = similar(ids)
    @mes gamut_study_find_rows (Ptr{Cvoid}, Ptr{Int64}, Int64, Ptr{Int64}) h ids length(ids) out
    return out, !(row_ids isa AbstractArray)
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

const REASON_WORDS = ["", "not observed", "failed", "withheld", "unspecified"]

"""
    reasons(study, name; rows=nothing, row_ids=nothing, nodes=nothing, cells=nothing)

Why values are missing, in words and in the shape `values` gives: "" where one is
there, or "not observed", "failed", "withheld" or "unspecified". `gamut/1` stores no
reason, so there it is "unspecified".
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
        of = which == 1 ? chosen_rows(h, row, row_id)[1][1] : which == 2 ? int64_exactly([shape_id], "shape_id")[1] : 0
        given = name === nothing ? "" : string(name)
        n, cells, corners, id = (Ref{Int64}(0) for _ in 1:4)
        width, has = Ref{Cint}(0), Ref{Cint}(0)
        @mes gamut_study_mesh_size (Ptr{Cvoid}, Cstring, Cint, Int64, Ref{Int64}, Ref{Cint}, Ref{Int64}, Ref{Int64}, Ref{Cint}, Ref{Int64}) h cs(given) which of n width cells corners has id
        points, ids, cell_ids = Vector{Float64}(undef, n[] * width[]), Vector{Int64}(undef, n[]), Vector{Int64}(undef, cells[])
        types, offsets, corner = Vector{UInt8}(undef, cells[]), Vector{Int64}(undef, cells[] + 1), Vector{Int64}(undef, corners[])
        @mes gamut_study_mesh (Ptr{Cvoid}, Cstring, Cint, Int64, Int64, Cint, Int64, Int64, Ptr{Cdouble}, Ptr{Int64}, Ptr{UInt8}, Ptr{Int64}, Ptr{Int64}, Ptr{Int64}) h cs(given) which of n[] width[] cells[] corners[] points ids types offsets corner cell_ids
        m = Mesh(permutedims(reshape(points, Int(width[]), :)), (types, offsets, corner); point_ids=ids, cell_ids=cell_ids)
        m.name = isempty(given) ? core_names(h, "meshes")[1] : given
        m.units = facts(h, m.name)["units"]
        m.shape_id = has[] == 0 ? nothing : id[]
        on(place) = which == 1 && data ? core_strings(out -> @mes gamut_study_mesh_data (Ptr{Cvoid}, Cstring, Cstring, Ref{Ptr{Cvoid}}) h m.name place out) : String[]
        m, ((m.point_data, of, on("node")), (m.cell_data, of, on("cell")))
    end
    for (to, of, fields) in on, field in fields
        to[field] = values(s, field; rows=of)
    end
    return m
end

"""
    GamutFile.OpenStudy(study)

The reading calls of `GamutFile` for a study of `GamutFile.Exchange`, which stays open.
"""
function OpenStudy(study::Exchange.Study)
    out = Ref{Ptr{Cvoid}}(C_NULL)
    @mes gamut_study_of (Ptr{Cvoid}, Ptr{Cvoid}, Cstring, Ref{Ptr{Cvoid}}) C_NULL study "the study" out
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

Exchange.create_revision(base::OpenStudy, batch, args...; kw...) = Exchange.create_revision(exchange(base), exchange(batch), args...; kw...)
Exchange.create_revision(base::Exchange.Study, batch::OpenStudy, args...; kw...) = Exchange.create_revision(base, exchange(batch), args...; kw...)
Exchange.add_results(base::OpenStudy, results, args...; kw...) = Exchange.add_results(exchange(base), exchange(results), args...; kw...)
Exchange.add_results(base::Exchange.Study, results::OpenStudy, args...; kw...) = Exchange.add_results(base, exchange(results), args...; kw...)
Exchange.prepare_request(model::Exchange.Contract, query::OpenStudy, args...; kw...) = Exchange.prepare_request(model, exchange(query), args...; kw...)
Base.show(io::IO, s::Exchange.Study) = print(io, getfield(s, :handle) == C_NULL ? "GamutFile.Exchange.Study, released" : summary_text(s))

# --- writing ------------------------------------------------------------------------------------

"""
A study being written, of either format, from `GamutFile.create`. Use the do-block
form, or call `close`, which finishes the file.

`gamut/1` has each run in its file at once, and keeps those it has when an error ends
the block. `gamut/2` holds the runs in memory until the study is closed, and an error
in the block writes no file.
"""
mutable struct NewStudy
    handle::Ptr{Cvoid}
    path::String
    format::String
    columns::Bool
    rows::Int                    # of a study written by column
    building::Any                # the study of Exchange that columns are added to
    runs::Int                    # added and not in a file yet
    turn::ReentrantLock
    function NewStudy(handle::Ptr{Cvoid}, path, format, building=nothing)
        s = new(handle, path, format, building !== nothing, building === nothing ? 0 : Exchange.row_count(building),
                building, 0, ReentrantLock())
        stop, free = sym(:gamut_writer_stop), sym(:gamut_writer_free)
        return finalizer(s) do x
            h = getfield(x, :handle)
            h == C_NULL && return
            getfield(x, :runs) > 0 && print_at_once("Warning: $(lost(x)) It was never closed.\n")
            ccall(stop, Cint, (Ptr{Cvoid}, Cint, Ptr{Cvoid}), h, 1, C_NULL)
            ccall(free, Cvoid, (Ptr{Cvoid},), h)
            setfield!(x, :handle, C_NULL)
        end
    end
end

lost(s) = "$(getfield(s, :path)) was not written, and the $(getfield(s, :runs)) runs added so far are lost. gamut/2 writes them " *
          "when the study is closed; gamut/1 has each on the disk at once."

Base.isopen(s::NewStudy) = s.handle != C_NULL
Base.show(io::IO, s::NewStudy) = print(io, "GamutFile.NewStudy(", repr(s.path), ", ", s.format, isopen(s) ? "" : ", closed", ")")
Base.deepcopy_internal(s::NewStudy, ::IdDict) = throw(GamutError("", "a study being written cannot be copied"))

function writer(s::NewStudy)
    s.handle == C_NULL && throw(GamutError("", "$(s.path) is closed"))
    return s.handle
end

# What a call remarks on although it succeeds, such as arrays that are left out.
function remarked(s, status, err)
    check(status, err)
    remark = text(err[].message)
    isempty(remark) || @warn "$(s.path): $remark"
    return nothing
end

"""
    close(study, path=nothing)

Finishes a study being written. A refusal keeps what was added, so that it can be called
again, for `gamut/2` also with another `path`, as when the first was taken meanwhile.
"""
function Base.close(s::NewStudy, path=nothing)
    @lock s.turn begin
        s.handle == C_NULL && return nothing
        if path !== nothing
            @mes gamut_writer_move (Ptr{Cvoid}, Cstring) s.handle cs(path)
            s.path = String(path)
        end
        err = Ref{CError}()
        remarked(s, ccall(sym(:gamut_writer_finish), Cint, (Ptr{Cvoid}, Ref{CError}), s.handle, err), err)
        release(s)
    end
    return nothing
end
function release(s::NewStudy)
    h, s.handle, s.runs = s.handle, C_NULL, 0
    h == C_NULL || ccall(sym(:gamut_writer_free), Cvoid, (Ptr{Cvoid},), h)
    return nothing
end
# Ends it without the rest: gamut/1 keeps the runs it has, gamut/2 writes no file.
function give_up(s::NewStudy)
    @lock s.turn begin
        s.handle == C_NULL && return nothing
        ccall(sym(:gamut_writer_stop), Cint, (Ptr{Cvoid}, Cint, Ptr{Cvoid}), s.handle, 1, C_NULL)
        release(s)
    end
    return nothing
end

function with_study(f, s::NewStudy)
    r = try
        f(s)
    catch
        s.runs > 0 && @warn lost(s)
        give_up(s)
        rethrow()
    end
    try
        close(s)
    catch
        s.format == "gamut/1" ? release(s) : give_up(s)     # a file that cannot be finished is removed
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

type_name(v) = v isa Type ? lowercase(string(v)) : string(v)

# A declaration by its entries: units alone, or a Dict or NamedTuple.
function entries_of(name, v)
    d = v isa AbstractString ? Dict{String,Any}("units" => v) :
        v isa Union{AbstractDict,NamedTuple} ? spec(v, "units") :
        throw(GamutError("", "$name: give its units, or a Dict or NamedTuple with units"))
    haskey(d, "dtype") && (d["dtype"] = type_name(d["dtype"]))
    return Dict{String,Any}(k => x isa Tuple ? collect(x) : x isa Symbol ? String(x) : x for (k, x) in d)
end
label_entries(name, v) = v === Bool ? Dict{String,Any}("role" => "categorical", "categories" => ["false", "true"]) :
    v isa AbstractString ? Dict{String,Any}("role" => v) : entries_of(name, v)
function constant_entries(name, v)
    d = v isa Tuple && length(v) == 2 ? Dict{String,Any}("value" => v[1], "units" => v[2]) :
        v isa Union{AbstractDict,NamedTuple} ? entries_of(name, v) :
        throw(GamutError("", "$name: a constant is its value and its units, as (12.5, \"m2\")"))
    get(d, "value", 0) isa Float32 && get!(d, "dtype", "float32")
    get(d, "units", "") == 1 && (d["units"] = "1")          # a number without units
    return d
end
function axis_entries(name, v)
    v isa Integer && !(v isa Bool) && return Dict{String,Any}("length" => v)
    v isa Tuple && length(v) == 2 && v[2] isa AbstractString && !(v[1] isa AbstractString) &&
        return Dict{String,Any}("coordinates" => float64_exactly(one_axis(v[1], name), name), "units" => v[2])
    v isa Union{AbstractDict,NamedTuple} || return Dict{String,Any}("labels" => String[cs(x) for x in v])
    d = entries_of(name, v)
    haskey(d, "coordinates") && (d["coordinates"] = float64_exactly(one_axis(d["coordinates"], name), name))
    return d
end

const ORIGIN = (:file_id, :revision, :parent_revision, :computed_from_version_id, :derived_from_version_ids)
const NEW_TEXTS = (ORIGIN..., :writer, :title, :license, :references, :source, :portion_marking, :generalisation_group, :for_reader)
const NEW_KINDS = (:axes => ("axis", axis_entries), :meshes => ("mesh", entries_of), :labels => ("label", label_entries),
                   :mesh_labels => ("mesh_label", entries_of), :inputs => ("input", entries_of),
                   :results => ("result", entries_of), :constants => ("constant", constant_entries))
# What only the older form of create takes, and what only this one does.
const OLDER_WORDS = (:parameters, :arrays, :scalars, :fields, :mesh, :per, :coordinates, :precision, :round_bits)
const NEWER_WORDS = (:format, :inputs, :results, :meshes, :axes, :notes, :n_rows, :row_ids, :for_reader, ORIGIN...)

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
        h = s.handle
        @mes gamut_writer_count_from (Ptr{Cvoid}, Cint) h 1
        set(key, value) = @mes gamut_writer_set (Ptr{Cvoid}, Cstring, Cstring) h key cs(value)
        for key in NEW_TEXTS
            v = get(kw, key, nothing)
            v === nothing || set(String(key), v isa AbstractVector ? join(cs.(v), "/") : v isa Integer ? string(v) : v)
        end
        level = get(kw, :compression, true)
        level === true || set("compression", string(level === false ? 0 : level))
        for (key, (kind, entries)) in NEW_KINDS, (name, v) in pairs_of(get(kw, key, nothing))
            with_tree(entries(name, v)) do t
                @mes gamut_writer_declare (Ptr{Cvoid}, Cstring, Cstring, Ptr{Cvoid}) h kind cs(name) t
            end
        end
        for (key, v) in pairs_of(get(kw, :notes, nothing))
            set_note!(s, key, v)
        end
        n, ids = get(kw, :n_rows, nothing), get(kw, :row_ids, nothing)
        if n !== nothing || ids !== nothing
            given = ids === nothing ? nothing : one_list(ids, "row_ids")
            n === nothing || given === nothing || n == length(given) ||
                throw(GamutError("", "n_rows is $n and row_ids has $(length(given))"))
            n = given === nothing ? int64_exactly([n], "n_rows")[1] : length(given)
            @mes gamut_writer_rows (Ptr{Cvoid}, Ptr{Int64}, Int64) h orn(given) n
            s.columns, s.rows = true, n
        end
        @mes gamut_writer_start (Ptr{Cvoid},) h
    catch
        release(s)
        rethrow()
    end
    return s
end

function set_note!(s::NewStudy, key, value)
    value isa Union{Nothing,Missing} &&
        throw(GamutError("", "$key: a note is text, an integer or a float, not $(repr(value))"))
    @lock s.turn with_tree(t -> (@mes gamut_writer_note (Ptr{Cvoid}, Ptr{Cvoid}) writer(s) t), Dict{String,Any}(string(key) => value))
    return nothing
end

# The points of a mesh in C order, and the IDs of its points and cells where they
# are not counted from 0.
function mesh_arrays(m::Mesh)
    n = size(m.points, 1)
    own(ids, n) = length(ids) == n && all(i -> ids[i] == i - 1, 1:n) ? C_NULL :
        length(ids) == n ? ids : throw(GamutError("", "a mesh has an ID for every point and every cell"))
    length(m.cell_offsets) == m.n_cells + 1 ||
        throw(GamutError("", "cell_offsets has one more entry than there are cells"))
    return (points=c_order(m.points), point_ids=own(m.point_ids, n), cell_ids=own(m.cell_ids, m.n_cells))
end
as_mesh(m::Mesh, what) = m
as_mesh(m, what) = throw(GamutError("", "$what: a mesh is a GamutFile.Mesh, not $(typeof(m))"))

is_text(v) = v isa Union{AbstractString,Symbol,Bool} || v isa AbstractArray && holds_names(v) && !isempty(v)

"""
    add_run!(study, values=nothing; mesh=nothing, meshes=nothing, row_id=nothing, shape_id=nothing)

Adds one run to a study from the form of `GamutFile.create` that declares `inputs` and
`results`, and returns its row ID.

`values` gives every input, result and label by name, in the units declared: a number,
an array for a result on a mesh or with axes, and text for a label. For a result that
the run does not have, give the reason: "not observed", "failed", "withheld" or
"unspecified".

`mesh` is the mesh of the run, a `GamutFile.Mesh`, or `meshes` gives each by name where the
study has several. A declared result that is an array on it is taken from there; other
arrays are left out, with a warning the first time. A mesh that is the same in every
run is needed once. In `gamut/2`, `row_id` numbers the run, 0, 1, 2 and so on unless given,
and `shape_id` names the shape that several runs have, so that it is stored once: a
number, or one by mesh name. A run that is refused leaves nothing behind.
"""
function add_run!(s::NewStudy, values=nothing; mesh=nothing, meshes=nothing, row_id=nothing, shape_id=nothing)
    s.columns && throw(GamutError("", "this study is written by column; use add_quantity!, or create it without n_rows"))
    mesh === nothing || meshes === nothing || throw(GamutError("", "give mesh, or meshes by name, not both"))
    given = mesh !== nothing ? ["" => mesh] : pairs_of(meshes)
    ids = shape_id isa Union{AbstractDict,NamedTuple} ? Dict{String,Any}(pairs_of(shape_id)) :
          shape_id === nothing ? Dict{String,Any}() : Dict{String,Any}("" => shape_id)
    for name in keys(ids)
        name in first.(given) || isempty(name) && length(given) == 1 ||
            throw(GamutError("", isempty(name) ? "a shape_id goes with a mesh of the run" :
                                 "shape_id names $name, which is not among the meshes of the run"))
    end
    @lock s.turn begin
        h = writer(s)
        @mes gamut_writer_run (Ptr{Cvoid},) h
        for (name, v) in pairs_of(values)
            if is_text(v) && !(v isa AbstractArray)
                @mes gamut_writer_text (Ptr{Cvoid}, Cstring, Cstring) h cs(name) cs(v)
                continue
            end
            a = v isa AbstractArray ? v : fill(v)
            buf = present_numbers(s, a, name)
            @mes gamut_writer_value (Ptr{Cvoid}, Cstring, Cint, Cint, Ptr{Int64}, Ptr{Cvoid}) h cs(name) DTYPE[eltype(buf)] ndims(a) Int64[size(a)..., 0] buf
        end
        for (name, m) in given
            g = mesh_arrays(as_mesh(m, isempty(name) ? "mesh" : name))
            id = get(ids, name, get(ids, "", nothing))
            @mes gamut_writer_mesh (Ptr{Cvoid}, Cstring, Int64, Cint, Cint, Ptr{Cvoid}, Ptr{Int64}, Int64, Ptr{UInt8}, Ptr{Int64}, Int64, Ptr{Int64}, Ptr{Int64}, Cint, Int64) h cs(name) m.n_points size(m.points, 2) DTYPE[eltype(g.points)] g.points g.point_ids m.n_cells m.celltypes m.cell_offsets length(m.cell_connectivity) m.cell_connectivity g.cell_ids (id === nothing ? 0 : 1) (id === nothing ? 0 : int64_exactly([id], "shape_id")[1])
            for (place, data) in (("node", m.point_data), ("cell", m.cell_data)), (field, v) in data
                v isa AbstractArray || throw(GamutError("", "$field: an array on a mesh has a value per point or cell"))
                if is_text(v)
                    strs, ptrs = cstrings(label_names(v, field))
                    GC.@preserve strs begin
                        @mes gamut_writer_mesh_texts (Ptr{Cvoid}, Cstring, Cstring, Cstring, Ptr{Ptr{UInt8}}, Int64) h cs(name) place cs(field) ptrs length(ptrs)
                    end
                    continue
                end
                buf = present_numbers(s, v, field)
                @mes gamut_writer_mesh_data (Ptr{Cvoid}, Cstring, Cstring, Cstring, Cint, Cint, Ptr{Int64}, Ptr{Cvoid}) h cs(name) place cs(field) DTYPE[eltype(buf)] ndims(v) Int64[size(v)...] buf
            end
        end
        got, err = Ref{Int64}(0), Ref{CError}()
        status = ccall(sym(:gamut_writer_add), Cint, (Ptr{Cvoid}, Cint, Int64, Ref{Int64}, Ref{CError}), h, row_id === nothing ? 0 : 1,
                       row_id === nothing ? 0 : int64_exactly([row_id], "row_id")[1], got, err)
        s.format == "gamut/2" && status == 0 && (s.runs += 1)
        remarked(s, status, err)
        return got[]
    end
end

# One list, never a table read as one.
one_axis(v, what) = v isa AbstractArray && ndims(v) != 1 ?
    throw(GamutError("", "$what is one list, not an array of size $(size(v))")) : collect(v)
one_list(v, what) = int64_exactly(one_axis(v, what), what)

function present_numbers(s::NewStudy, v, name)
    any(ismissing, v) && throw(GamutError("", "$name holds a missing value. For a result that a run does not have, give " *
        (s.format == "gamut/1" ? "NaN" : "the reason, such as \"failed\"; for a field that misses some values, add it as a " *
                                         "column, with a reason for each")))
    return numbers(vec(c_order_of(v)), name)
end

c_order_of(a::AbstractArray{<:Any,0}) = [a[]]
c_order_of(a::AbstractArray) = c_order(a)

# What adds columns: a study whose rows were given to create, and one being built with
# GamutFile.Exchange.
function columns(f, s::NewStudy)
    s.columns || throw(GamutError("", "this study is written run by run; to add columns, tell create the rows with " *
                                      "n_rows or row_ids (gamut/2)"))
    return @lock s.turn f(writer(s), s)
end
function columns(f, study::Exchange.Study)
    out = Ref{Ptr{Cvoid}}(C_NULL)
    @mes gamut_writer_of (Ptr{Cvoid}, Ref{Ptr{Cvoid}}) study out
    s = NewStudy(out[], "the study", "gamut/2", study)
    try
        @mes gamut_writer_count_from (Ptr{Cvoid}, Cint) s.handle 1
        return GC.@preserve study f(s.handle, s)
    finally
        release(s)
    end
end
const Columned = Union{NewStudy,Exchange.Study}

given_words(; kw...) = Dict{String,Any}(string(k) => v isa Tuple ? collect(v) : v for (k, v) in kw if v !== nothing)

# Ends what f was given in parts, or drops it where that is refused.
function end_or_drop(f, h)
    try
        f()
        @mes gamut_writer_end (Ptr{Cvoid},) h
    catch
        ccall(sym(:gamut_writer_drop), Cint, (Ptr{Cvoid}, Ptr{Cvoid}), h, C_NULL)
        rethrow()
    end
    return nothing
end

"""
    add_mesh!(study, name, mesh; units, varies=nothing, shape_ids=nothing, shape_of_row=nothing, group=nothing,
              positions=nothing, reference=true, counts=nothing, long_name=nothing, description=nothing)

Adds a mesh to a study written by column, or to one being built with
`GamutFile.Exchange`.

`mesh` is one `GamutFile.Mesh`, the same in every row. With `varies`, "points" or "mesh", it
is a vector or an iterator of one for each row in order; or of one for each shape,
where `shape_of_row` says which shape each row has, as a position from 1. `shape_ids` are
your numbers for the shapes. Or `group` names a label of the rows, of the role "group",
and there is one shape for each of its categories, in their order.

Meshes that differ in their cells are stored one after the other, and their sizes must
be known first: `counts` gives the numbers of points, the numbers of cells and the length
of all their connectivity together. Without it they are all held in memory to be
counted.

`positions` is for a shape that a model predicts or that was measured with an
uncertainty: it names the vector that holds the points of each row, which is then
added as a quantity on this mesh. `mesh` gives the cells, and its own points are a shape
to compare with, unless `reference` is false.
"""
function add_mesh!(s::Columned, name, mesh; units, varies=nothing, shape_ids=nothing, shape_of_row=nothing, group=nothing,
                   positions=nothing, reference::Bool=true, counts=nothing, long_name=nothing, description=nothing)
    entries = given_words(; units, varies, positions, group, long_name, description, reference=reference ? nothing : false)
    if varies === nothing
        shapes = [as_mesh(mesh, name)]
        n = 1
    else
        mesh isa Mesh && throw(GamutError("", "$name: it varies, so give a mesh for each row, as a vector or an iterator"))
        shapes = mesh
        if string(varies) == "mesh" && counts === nothing
            shapes = Mesh[as_mesh(m, name) for m in mesh]
            counts = ([m.n_points for m in shapes], [m.n_cells for m in shapes], sum(m -> length(m.cell_connectivity), shapes; init=0))
        end
        n = nothing
    end
    counts === nothing || string(something(varies, "")) == "mesh" ||
        throw(GamutError("", "$name: counts are for a mesh that varies as \"mesh\"; leave them out"))
    rows = shape_of_row === nothing ? nothing : one_list(shape_of_row, "shape_of_row")
    ids = shape_ids === nothing ? nothing : one_list(shape_ids, "shape_ids")
    sizes = string(something(varies, "")) == "mesh" ? (one_list(counts[1], "counts"), one_list(counts[2], "counts"), Int64(counts[3])) : (nothing, nothing, 0)
    return columns(s) do h, w
        if n === nothing
            n = shapes isa AbstractVector && group === nothing ? length(shapes) : group !== nothing ? (sizes[1] === nothing ? -1 : length(sizes[1])) : ids !== nothing ? length(ids) :
                rows !== nothing ? maximum(rows; init=0) : sizes[1] !== nothing ? length(sizes[1]) : w.rows
        end
        sizes[1] === nothing || length(sizes[1]) == length(sizes[2]) == (n < 0 ? length(sizes[1]) : n) ||
            throw(GamutError("", "$name: counts has $(length(sizes[1])) numbers of points and $(length(sizes[2])) of cells for $n shapes"))
        first = iterate(shapes)
        width = first === nothing ? 3 : size(as_mesh(first[1], name).points, 2)
        with_tree(entries) do t
            @mes gamut_writer_begin_mesh (Ptr{Cvoid}, Cstring, Ptr{Cvoid}, Cint, Int64, Ptr{Int64}, Ptr{Int64}, Int64, Ptr{Int64}, Ptr{Int64}, Int64) h cs(name) t width n orn(ids) orn(rows) len(rows) orn(sizes[1]) orn(sizes[2]) sizes[3]
        end
        end_or_drop(h) do
            while first !== nothing
                m = as_mesh(first[1], name)
                g = mesh_arrays(m)
                @mes gamut_writer_shape (Ptr{Cvoid}, Int64, Cint, Cint, Ptr{Cvoid}, Ptr{Int64}, Int64, Ptr{UInt8}, Ptr{Int64}, Int64, Ptr{Int64}, Ptr{Int64}) h m.n_points size(m.points, 2) DTYPE[eltype(g.points)] g.points g.point_ids m.n_cells m.celltypes m.cell_offsets length(m.cell_connectivity) m.cell_connectivity g.cell_ids
                first = iterate(shapes, first[2])
            end
        end
    end
end

"""
    add_quantity!(study, name, units, values; role=nothing, mesh=nothing, at=nothing, axes=nothing, dtype=nothing,
                  reasons=nothing, lower=nothing, upper=nothing, vector=nothing, of=nothing, statistic=nothing, q=nothing,
                  method=nothing, with_respect_to=nothing, run_group=nothing, long_name=nothing, description=nothing)

Adds a quantity for all rows to a study written by column, or to one being built with
`GamutFile.Exchange`.

`values` is one array: a value per row; or per row and node or cell of `mesh`, "node"
unless `at` says "cell"; then its `axes`, which `create` declares; and for a `vector` one
column per direction. Or it is an iterator of parts for one larger than memory: arrays
that follow each other, each some whole rows or one row. Where each row has a mesh of
its own, each part is one row.

`role` is "result", or for an input "design", "condition" or "time"; without it the study
does not say which it is. `dtype` is that of the values unless given. A missing value is NaN
with its reason beside it in `reasons`, an array of the same size: "" where there is one,
"not observed", "failed", "withheld" or "unspecified". Of parts, each is then a tuple,
`(values, reasons)`. The other words are those of a declaration in `create`.
"""
function add_quantity!(s::Columned, name, units, values; role=nothing, mesh=nothing, at=nothing, axes=nothing, dtype=nothing,
                       reasons=nothing, lower=nothing, upper=nothing, vector=nothing, of=nothing, statistic=nothing,
                       q=nothing, method=nothing, with_respect_to=nothing, run_group=nothing, long_name=nothing,
                       description=nothing)
    entries = given_words(; units, role, mesh, at, axes, dtype=dtype === nothing ? nothing : type_name(dtype), lower, upper,
                          vector, of, statistic, q, method, with_respect_to, run_group, long_name, description)
    whole = values isa AbstractArray && (eltype(values) <: Number || !any(v -> v isa Union{AbstractArray,Tuple}, values))
    whole || reasons === nothing ||
        throw(GamutError("", "$name: give the reasons of parts with each part, as (values, reasons)"))
    values isa AbstractVector{<:Tuple{Number,Vararg{Number}}} &&
        throw(GamutError("", "$name: give a table as a matrix, a row for each row"))
    each = whole ? [(values, reasons)] : (p isa Tuple{Any,Any} ? p : (p, nothing) for p in values)
    laid((v, why)) = quantity_part(name, v, why)
    return columns(s) do h, w
        next = dtype === nothing ? iterate(each) : nothing        # its type is that of the quantity
        ready = next === nothing ? nothing : laid(next[1])
        code = ready === nothing ? 6 : DTYPE[eltype(ready[1])]
        with_tree(entries) do t
            @mes gamut_writer_begin_quantity (Ptr{Cvoid}, Cstring, Ptr{Cvoid}, Cint) h cs(name) t code
        end
        give((buf, dims, codes)) = @mes gamut_writer_part (Ptr{Cvoid}, Cint, Cint, Ptr{Int64}, Ptr{Cvoid}, Ptr{UInt8}) h DTYPE[eltype(buf)] length(dims) Int64[dims..., 0] buf (codes === nothing ? C_NULL : codes)
        end_or_drop(h) do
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
    any(ismissing, a) && throw(GamutError("", "$name holds a missing value; give NaN there, and its reason in reasons"))
    buf = numbers(vec(c_order_of(a)), name)
    why = why isa AbstractString ? fill(why) : why
    why === nothing && return buf, size(a), nothing
    size(why) == size(a) || throw(GamutError("", "$name: reasons have the size $(size(why)) and the values $(size(a))"))
    codes = map(vec(c_order_of(why))) do w
        if w isa Integer && !(w isa Bool)                  # a code of Exchange
            0 <= w < length(REASON_WORDS) || throw(GamutError("", "$name: a reason code is 0 to $(length(REASON_WORDS) - 1), not $w"))
            return UInt8(w)
        end
        k = findfirst(==(string(w)), REASON_WORDS)
        k === nothing && throw(GamutError("", "$name: the reason $(repr(w)) is none of \"\", " *
                                              join(repr.(REASON_WORDS[2:end]), ", ")))
        UInt8(k - 1)
    end
    return buf, size(a), collect(UInt8, codes)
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
    entries = given_words(; role, categories=categories === nothing ? nothing : categories isa AbstractString ? [cs(categories)] : String[cs(c) for c in categories], mesh, at,
                          long_name, description)
    v = one_axis(values, name)
    whole = eltype(v) <: Integer && !(eltype(v) <: Bool)
    strs, ptrs = whole ? (String[], C_NULL) : cstrings(label_names(v, name))
    codes = whole ? int64_exactly(v, name) : C_NULL
    return columns(s) do h, w
        GC.@preserve strs with_tree(entries) do t
            @mes gamut_writer_label (Ptr{Cvoid}, Cstring, Ptr{Cvoid}, Ptr{Ptr{UInt8}}, Ptr{Int64}, Int64) h cs(name) t ptrs codes length(v)
        end
        nothing
    end
end
