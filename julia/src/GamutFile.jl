"""
    GamutFile

Julia over the Gamut core library: the same calls as Python and MATLAB,
in Julia's spelling. Positions (rows, nodes, cells)
are 1-based; arrays come back with the logical axes in order, `p[run, node]`.
The cells of a `GamutFile.Mesh` name its points from 1 too. Those of the earlier
calls, `get_cells` and `set_mesh!`, hold the stored 0-based node numbers.

The core is found at `ENV["GAMUT_LIBRARY"]`, else beside this package in
`build/` at the top of a checkout, and is used only when its version is
3.x (its file is `libgamut3` or `gamut3.dll`). An application
registers the software for each type it evaluates with
`GamutFile.register_model_type`. `GamutFile.Exchange` reads and writes
`gamut/2` studies, model contracts and predictions with the same core.
"""
module GamutFile

using Libdl

export GamutError

# --- the library ----------------------------------------------------------------------

const HANDLE = Ref{Ptr{Cvoid}}(C_NULL)
const SYMBOLS = Dict{Symbol,Ptr{Cvoid}}()
# The cache is filled lazily from any task, so every look-up takes the lock;
# finalizers never look up (they use pointers taken when the study opened).
const SYMBOLS_LOCK = ReentrantLock()

# The core's major version this package calls. The library file is named for
# it, and the core's gamut_version starts with it.
const CORE_MAJOR = 3

library_name() = Sys.isapple() ? "libgamut$(CORE_MAJOR).dylib" :
                 Sys.iswindows() ? "gamut$(CORE_MAJOR).dll" : "libgamut$(CORE_MAJOR).so"

function library_path()
    p = get(ENV, "GAMUT_LIBRARY", "")
    isempty(p) || return p
    return normpath(joinpath(@__DIR__, "..", "..", "build", library_name()))
end

fix() = "Set GAMUT_LIBRARY to the $(library_name()) built with this package and restart Julia"

# A core of another major version: this package would call its functions
# with the wrong arguments or meaning.
function check_major(p, version)
    first(split(version, '.')) == string(CORE_MAJOR) ||
        throw(GamutError("", "$p is the Gamut $version core; this package needs a " *
                             "$(CORE_MAJOR).x core. $(fix())"))
    return nothing
end

# An older core of the same major version works, without what was fixed since.
function warn_older(p, version)
    core, package = tryparse(VersionNumber, version), pkgversion(@__MODULE__)
    isnothing(core) || isnothing(package) || core >= package ||
        @warn "$p is the Gamut $version core, older than this package, $package: what was " *
              "fixed since then is missing. $(fix())"
    return nothing
end

# The core at p, once its version names CORE_MAJOR: nothing else is called
# before that.
function open_core(p)
    isfile(p) || error("the Gamut core library ($p) was not found. " *
                       "Build it from the same checkout with cmake -S . -B build " *
                       "&& cmake --build build. " * fix())
    h = try
        Libdl.dlopen(p)
    catch e
        throw(GamutError("", "the Gamut core library $p could not be loaded " *
                             "($(sprint(showerror, e))). $(fix())"))
    end
    try
        f = Libdl.dlsym(h, :gamut_version; throw_error=false)
        isnothing(f) && throw(GamutError("", "$p is not a Gamut core library: it has no " *
                                             "gamut_version. $(fix())"))
        version = unsafe_string(ccall(f, Cstring, ()))
        check_major(p, version)
        warn_older(p, version)
    catch
        Libdl.dlclose(h)
        rethrow()
    end
    return h
end

# The notice on opening a marked file, which the library is given when it loads.
const NOTICE = Ref{Any}(true)

# The core's sink: the core composed and sanitised the text; nothing thrown
# here may unwind into it.
function show_notice(path::Cstring, text::Cstring, ::Ptr{Cvoid})::Cvoid
    try
        show = NOTICE[]
        # Turned off is the marking alone, never what a call has to say of its own work.
        marking = endswith(unsafe_string(text), "---- end of portion marking ----")
        if show === true || (show === false && !marking)
            @info unsafe_string(text) _group=(marking ? :marking : :remark)
        elseif show !== false
            show(unsafe_string(path), unsafe_string(text))
        end
    catch e
        # The logger itself may be what failed: then a line on stderr, and
        # if even that fails, nothing.
        try
            @error "the marking notice failed" exception=(e, catch_backtrace())
        catch
            try
                Core.println(Core.stderr, "gamut: the marking notice failed")
            catch
            end
        end
    end
    return nothing
end

function sym(name::Symbol)
    lock(SYMBOLS_LOCK) do
        get!(SYMBOLS, name) do
            if HANDLE[] == C_NULL
                HANDLE[] = open_core(library_path())
                # The notice on opening a marked file goes to the logger from the start.
                ccall(Libdl.dlsym(HANDLE[], :gamut_set_marking_notice), Cvoid, (Ptr{Cvoid}, Ptr{Cvoid}),
                      @cfunction(show_notice, Cvoid, (Cstring, Cstring, Ptr{Cvoid})), C_NULL)
            end
            ptr = Libdl.dlsym(HANDLE[], name; throw_error=false)
            isnothing(ptr) && throw(GamutError("", "the core lacks $name. Set GAMUT_LIBRARY to " *
                                                   "the core from this build and restart Julia"))
            ptr
        end
    end
end

struct CError
    rule::NTuple{8,UInt8}
    path::NTuple{512,UInt8}
    message::NTuple{2048,UInt8}
end

struct CSel
    kind::Cint
    start::Int64
    stop::Int64
    index::Ptr{Int64}
    count::Int64
end

"""
    GamutError(rule, message, path)

The one error: `rule` is the spec's rule id ("E7") or empty, `path` a
concept path (`node_fields/p`) or empty, `message` what went wrong.
"""
struct GamutError <: Exception
    rule::String
    message::String
    path::String
end
GamutError(rule, message) = GamutError(rule, message, "")
Base.showerror(io::IO, e::GamutError) =
    print(io, isempty(e.rule) ? e.message : "$(e.rule): $(e.message)")

function text(t::NTuple)
    n = something(findfirst(==(0x00), t), length(t) + 1) - 1
    return String(UInt8[t[i] for i in 1:n])
end

function check(status, err::Ref{CError})
    status == 0 && return nothing
    e = err[]
    throw(GamutError(text(e.rule), text(e.message), text(e.path)))
end

# A status-returning core call: @mes name (argument types...) arguments...
macro mes(name, types, args...)
    quote
        local err = Ref{CError}()
        local status = ccall(sym($(QuoteNode(name))), Cint, ($(types.args...), Ref{CError}),
                             $(map(esc, args)...), err)
        check(status, err)
    end
end

"""
A name or text for the C side; a NUL would end it early, so it is refused, and
so is what string would only spell out: a gap, or a list.
"""
function cs(s)
    s isa Union{Nothing,Missing,AbstractArray,Tuple,NamedTuple,AbstractDict} &&
        throw(GamutError("", "text is required, not $(repr(s))"))
    t = string(s)
    occursin('\0', t) && throw(GamutError("", "$(repr(t)) holds a NUL character, which no " *
                                                 "name or text may hold"))
    return t
end

# A list of strings as `const char* const*`; keep the returned vector alive.
function cstrings(items)
    items isa Union{AbstractString,Symbol} && (items = [items])     # one name, never its letters
    strs = String[cs(x) for x in items]
    return strs, Ptr{UInt8}[pointer(s) for s in strs]
end

function take_strings(h::Ptr{Cvoid})
    try
        n = ccall(sym(:gamut_strings_count), Int64, (Ptr{Cvoid},), h)
        return String[unsafe_string(ccall(sym(:gamut_strings_get), Cstring, (Ptr{Cvoid}, Int64),
                                          h, i)) for i in 0:n-1]
    finally
        ccall(sym(:gamut_strings_free), Cvoid, (Ptr{Cvoid},), h)
    end
end

# --- the notice on opening a marked file ------------------------------------------------

"""
    GamutFile.set_marking_notice(show=true)

Where the notice on opening a marked file goes: `true` (the default) logs
it with `@info` (group `:marking`), `false` turns it off, and a function of
`(path, text)` receives it. It comes once per file per process; setting it
again shows every file anew. What a gamut/2 call says of its own work, such as
an input outside a model's bounds, goes the same way (group `:remark`) and is
not turned off. A program that turns the notice off takes on any duty to show the marking: the file carries it whatever reads it.
"""
function set_marking_notice(show=true)
    show isa Bool || applicable(show, "", "") ||
        throw(GamutError("", "show is true, false or a function of (path, text), not $(repr(show))"))
    NOTICE[] = show
    ccall(sym(:gamut_set_marking_notice), Cvoid, (Ptr{Cvoid}, Ptr{Cvoid}),
          @cfunction(show_notice, Cvoid, (Cstring, Cstring, Ptr{Cvoid})), C_NULL)
    return nothing
end

version() = unsafe_string(ccall(sym(:gamut_version), Cstring, ()))
format() = unsafe_string(ccall(sym(:gamut_format), Cstring, ()))

const DTYPE = Dict(UInt8 => 1, Int8 => 2, Int32 => 3, Int64 => 4, Float32 => 5, Float64 => 6)
const AS_GIVEN = 0
# The most rows a selection scans (docs/security.md).
const MAX_ROWS_SCANNED = Int64(1) << 27

function precision_code(v)
    v === nothing && return AS_GIVEN
    t = Dict("float32" => 5, "float64" => 6, "int64" => 4)
    key = v isa Type ? lowercase(string(v)) : string(v)
    haskey(t, key) || throw(GamutError("E4", "precision $(repr(v)) is not float32, float64 " *
                                              "or int64"))
    return t[key]
end

# Arrays cross in C order. Julia is column-major: a logical (run, node)
# array is laid out as its transpose.
c_order(a::AbstractVector) = collect(a)
function c_order(a::AbstractArray)
    flat = vec(permutedims(a, ndims(a):-1:1))
    return flat isa Vector ? flat : collect(flat)      # a sparse or a diagonal matrix has no pointer
end
function from_c_order(buf::Vector{T}, dims) where {T}
    length(dims) <= 1 && return length(dims) == 0 ? buf[1] : buf
    return permutedims(reshape(buf, reverse(Tuple(dims))), length(dims):-1:1)
end

# --- selections ------------------------------------------------------------------------

struct Selection
    sel::CSel
    keep::Vector{Int64}
    single::Bool
end

selection(::Nothing, what) = Selection(CSel(0, 0, 0, C_NULL, 0), Int64[], false)
selection(::Colon, what) = selection(nothing, what)
function selection(x::Integer, what)
    x isa Bool && throw(GamutError("", "$what: positions are integers, ranges or nothing"))
    keep = Int64[x - 1]
    return Selection(CSel(2, 0, 0, pointer(keep), 1), keep, true)
end
function selection(r::AbstractUnitRange{<:Integer}, what)
    return Selection(CSel(1, first(r) - 1, max(first(r) - 1, last(r)), C_NULL, 0), Int64[], false)
end
function selection(v::AbstractVector, what)
    eltype(v) <: Integer && !(eltype(v) <: Bool) || isempty(v) ||
        throw(GamutError("", "$what: positions are integers, ranges or nothing; got " *
                              "$(eltype(v)) values"))
    keep = Int64[i - 1 for i in v]
    return Selection(CSel(2, 0, 0, pointer(keep), length(keep)), keep, false)
end
selection(x::AbstractString, what) = throw(GamutError("", "$what: positions are integers, ranges or nothing; " *
                                                          "select(study, $(repr(x))) gives those a condition matches"))
selection(x, what) = throw(GamutError("", "$what: positions are integers, ranges or " *
                                           "nothing; got $(typeof(x))"))

# --- the study ------------------------------------------------------------------------

"""
A study file open to write (`GamutFile.create`, `GamutFile.open(path; mode="a")`)
or to read (`GamutFile.open`). Close it with `close`, or use the do-block forms.
"""
mutable struct Study
    handle::Ptr{Cvoid}
    path::String
    writing::Bool
    mesh_kind::String
    per::String
    group::String
    axes::Int
    described::Dict{String,Dict{String,String}}
    # Held while a batch or a mesh, several calls on one handle, is staged,
    # and around `described`, so tasks that share a study take turns.
    turn::ReentrantLock
    # The reads that are using the handle, and what close waits on until there
    # are none; both change with `turn` held.
    @atomic reads::Int
    @atomic closing::Bool
    remove_on_close::Bool
    # Open to append, and no error of close has reached the caller.
    warns::Bool
    # Of a file open to add runs: what each name was declared as, and what adds a
    # run with its mesh (Shared.jl), which goes before the file does.
    declared::Union{Nothing,Dict{String,String}}
    more::Ptr{Cvoid}
    function Study(h, path, writing, mesh_kind="", per="")
        turn = ReentrantLock()
        s = new(h, path, writing, mesh_kind, per,
                startswith(per, "group:") ? per[7:end] : "", 3,
                Dict{String,Dict{String,String}}(), turn, 0, false, false, false, nothing, C_NULL)
        close_ptr, abandon_ptr, free_ptr = sym(:gamut_close), sym(:gamut_abandon), sym(:gamut_writer_free)
        finalizer(s) do x
            # A study left open is finished as close would, its temporary file
            # removed as close removes it. An error has no one to go to here:
            # that of an append is printed, as it can name the copy to look at.
            h = getfield(x, :handle)
            h == C_NULL && return
            more = getfield(x, :more)
            more == C_NULL || ccall(free_ptr, Cvoid, (Ptr{Cvoid},), more)
            err = Ref{CError}()
            if ccall(close_ptr, Cint, (Ptr{Cvoid}, Ref{CError}), h, err) != 0
                getfield(x, :warns) && print_at_once("Warning: " * text(err[].message) * "\n")
                ccall(abandon_ptr, Cvoid, (Ptr{Cvoid}, Cint), h, 0)
            end
            setfield!(x, :handle, C_NULL)
            p = getfield(x, :path)
            getfield(x, :remove_on_close) && try
                isfile(p) && rm(p)
            catch
            end
        end
        return s
    end
end

# On stderr from a finalizer, where a print that switches tasks is an error. The
# function called takes no more than 1000 bytes at a time.
function print_at_once(message::String)
    GC.@preserve message for i in 1:900:ncodeunits(message)
        @ccall jl_safe_printf("%.900s"::Cstring; pointer(message, i)::Ptr{UInt8})::Cvoid
    end
end

function handle(s::Study)
    s.handle == C_NULL && throw(GamutError("", "$(s.path) is closed"))
    return s.handle
end

# Runs `body`, which changes the study, in the study's turn.
macro alone(s, body)
    return quote
        local study = $(esc(s))
        GC.@preserve study @lock study.turn $(esc(body))
    end
end

# Runs `body`, calls to the core that read with the study's handle: `close`
# waits for it, and so does the finalizer, as the study is kept from the GC.
# Reads do not take turns here: the core sees to that, and tasks that wait for
# each other's turn read small parts at half the speed.
macro reading(s, body)
    return quote
        local study = $(esc(s))
        GC.@preserve study disable_sigint() do     # an interrupt would leave the count raised
            GC.disable_finalizers()    # one that closes this study would wait for this read
            @atomic study.reads += 1
            try
                (@atomic study.closing) && throw(GamutError("", "$(study.path) is closed"))
                $(esc(body))
            finally
                @atomic study.reads -= 1
                GC.enable_finalizers()
            end
        end
    end
end

# With the study's turn held: lets the reads that have begun end, and none begin.
function wait_for_reads(s::Study)
    @atomic s.closing = true
    try
        while (@atomic s.reads) > 0
            sleep(0.001)
        end
    catch
        @atomic s.closing = false
        rethrow()
    end
end

function end_more(s::Study)
    more, s.more = s.more, C_NULL
    more == C_NULL || ccall(sym(:gamut_writer_free), Cvoid, (Ptr{Cvoid},), more)
    return nothing
end

# A refused close (a shared mesh never set, a model file without a model)
# keeps the study open to fix and close again.
function Base.close(s::Study)
    @lock s.turn begin                  # after the runs another task is adding
        s.handle == C_NULL && return nothing
        wait_for_reads(s)
        end_more(s)
        try
            disable_sigint() do         # an interrupt after the call would free the handle again
                @mes gamut_close (Ptr{Cvoid},) s.handle
                s.handle = C_NULL
            end
        catch
            s.warns = false             # the caller is told now
            @atomic s.closing = false
            rethrow()
        end
    end
    s.remove_on_close && isfile(s.path) && rm(s.path)
    return nothing
end

# Releases the file without finishing it; with `remove`, deletes a file
# this handle created. For giving up after an error.
function abandon(s::Study, remove::Bool)
    @lock s.turn begin
        s.handle == C_NULL && return nothing
        wait_for_reads(s)
        end_more(s)
        h, s.handle = s.handle, C_NULL
        ccall(sym(:gamut_abandon), Cvoid, (Ptr{Cvoid}, Cint), h, remove ? 1 : 0)
    end
    return nothing
end

Base.isopen(s::Study) = s.handle != C_NULL

# A copy of an open study would hold the same handle after the study closed.
# A closed one holds none, and is copied with whatever it is part of.
function Base.deepcopy_internal(s::Study, seen::IdDict)
    isopen(s) && throw(GamutError("", "an open study cannot be copied, nor what holds it; open $(s.path) again"))
    return invoke(Base.deepcopy_internal, Tuple{Any,IdDict}, s, seen)
end

Base.show(io::IO, s::Study) = print(io, isopen(s) && !s.writing ? summary_text(s) :
    "GamutFile.Study($(repr(s.path))$(s.writing ? ", writing" : "")$(isopen(s) ? "" : ", closed"))")

function with_study(f, s::Study)
    r = try
        f(s)
    catch
        # Leaving on an error: finish the file if it can be finished, else
        # discard a file this study created; the first error stands.
        warns = s.warns
        try
            close(s)
        catch unfinished
            abandon(s, true)
            warns && @warn sprint(showerror, unfinished)
        end
        rethrow()
    end
    # Nothing can be fixed once the block has ended: a file that cannot be
    # finished is discarded, and the refusal raised.
    try
        close(s)
    catch
        abandon(s, true)
        rethrow()
    end
    return r
end

need_writer(s::Study) = s.writing || throw(GamutError("", "$(s.path) was opened to read"))
need_reader(s::Study) = !s.writing || throw(GamutError("", "$(s.path) is open to write; " *
                                                          "close it and open it to read"))

# --- creating ---------------------------------------------------------------------------

# An entry given as nothing is one not given.
spec(v::AbstractString, key) = Dict{String,Any}(key => String(v))
spec(v::NamedTuple, key) = Dict{String,Any}(string(k) => x for (k, x) in pairs(v) if x !== nothing)
spec(v::AbstractDict, key) = Dict{String,Any}(string(k) => x for (k, x) in v if x !== nothing)
spec(v, key) = throw(GamutError("", "a declaration is units text, a NamedTuple or a Dict"))

pairs_of(::Nothing) = Pair{String,Any}[]
pairs_of(d::AbstractDict) = [string(k) => v for (k, v) in d]
pairs_of(d::NamedTuple) = [string(k) => v for (k, v) in pairs(d)]
pairs_of(d) = throw(GamutError("", "names and what belongs to them are given as one Dict or NamedTuple, not " *
                                   "$(typeof(d)); many runs are one Dict of columns, never a Dict per run"))

# The words of a declaration of the older form of create.
const WORDS = Dict("parameter" => ("units", "role", "lower", "upper", "dtype", "run_group"),
                   "array" => ("units", "role", "length", "lower", "upper", "dtype"),
                   "label" => ("role", "categories"), "mesh label" => ("at", "categories"),
                   "scalar" => ("units", "of", "statistic", "q", "method", "with_respect_to", "axis", "precision", "round_bits",
                                "model", "output"),
                   "field" => ("units", "of", "statistic", "q", "method", "with_respect_to", "axis", "precision", "round_bits",
                               "model", "output", "at", "vector"),
                   "coordinates" => ("units", "axes", "precision", "model", "output"))

# Says which words of a declaration have no effect. Gamut 3.0 left them out without a word,
# so a program that has one goes on.
function known(d, name, kind)
    for word in sort!(collect(keys(d)))
        word in WORDS[kind] && continue
        other = Dict("dtype" => "precision", "precision" => "dtype")
        meant = get(other, word, "") in WORDS[kind] ? "; its type is its $(repr(other[word]))" : "; it has $(join(WORDS[kind], ", "))"
        @warn "$name: a $kind has no $(repr(word)), so it has no effect$meant"
    end
    return d
end

# A type or a rounding given beside the declarations is of a name among them.
function known_names(kw, what, groups...)
    all = [k for g in groups for (k, _) in pairs_of(get(kw, g, nothing))]
    for (name, _) in pairs_of(get(kw, what, nothing))
        name in all || name == "coordinates" && what === :precision && get(kw, :coordinates, nothing) !== nothing ||
            @warn "$what names $(repr(name)), which is not declared, so it has no effect"
    end
end

function getstr(d, k, default="")
    v = get(d, k, default)
    v === missing && throw(GamutError("", "$k is text, not missing; leave it out when there is none"))
    return cs(v)
end

function declare(h, kw)
    precision = Dict(pairs_of(get(kw, :precision, nothing)))
    round_bits = Dict(pairs_of(get(kw, :round_bits, nothing)))
    known_names(kw, :precision, :parameters, :arrays, :scalars, :fields)
    known_names(kw, :round_bits, :scalars, :fields)
    level = get(kw, :compression, true)
    if level !== true
        level = level === false ? 0 : level
        level isa Integer && 0 <= level <= 9 || throw(GamutError("", "compression is true, false or a level from 0 to 9, not $(repr(level))"))
        @mes gamut_set_compression (Ptr{Cvoid}, Cint, Cint) h level (level > 0 ? 1 : 0)
    end
    for key in (:title, :license, :references, :source, :portion_marking, :trained_on)
        v = get(kw, key, nothing)
        v === nothing && continue
        value = v isa Union{AbstractVector,Tuple} ? join(cs.(v), " ") : getstr(kw, key)
        @mes gamut_set_attribute (Ptr{Cvoid}, Cstring, Cstring) h cs(key) cs(value)
    end
    for (name, v) in pairs_of(get(kw, :labels, nothing))
        d = v === Bool ? Dict{String,Any}("role" => "categorical", "categories" => ["false", "true"]) :
            v isa AbstractString ? Dict{String,Any}("role" => v) : known(spec(v, "role"), name, "label")
        strs, ptrs = cstrings(get(d, "categories", String[]))
        GC.@preserve strs begin
            @mes gamut_declare_label (Ptr{Cvoid}, Cstring, Cstring, Ptr{Ptr{UInt8}}, Int64) h cs(name) cs(getstr(d, "role", "categorical")) ptrs length(ptrs)
        end
    end
    for (name, v) in pairs_of(get(kw, :parameters, nothing))
        d = known(spec(v, "units"), name, "parameter")
        has = haskey(d, "lower") || haskey(d, "upper")
        @mes gamut_declare_parameter (Ptr{Cvoid}, Cstring, Cstring, Cstring, Cint, Cint, Cdouble, Cdouble, Cstring) h cs(name) cs(getstr(d, "role", "design")) cs(getstr(d, "units")) precision_code(get(precision, name, get(d, "dtype", nothing))) (has ? 1 : 0) Float64(get(d, "lower", NaN)) Float64(get(d, "upper", NaN)) cs(getstr(d, "run_group"))
    end
    for (name, v) in pairs_of(get(kw, :arrays, nothing))
        d = known(spec(v, "units"), name, "array")
        has = haskey(d, "lower") || haskey(d, "upper")
        len = get(d, "length", 0)
        (len isa Integer && !(len isa Bool)) || throw(GamutError("", "$name: length is a whole number, not $(repr(len))"))
        @mes gamut_declare_array (Ptr{Cvoid}, Cstring, Cstring, Cstring, Int64, Cint, Cint, Cdouble, Cdouble) h cs(name) cs(getstr(d, "role", "design")) cs(getstr(d, "units")) Int64(len) precision_code(get(precision, name, get(d, "dtype", nothing))) (has ? 1 : 0) Float64(get(d, "lower", NaN)) Float64(get(d, "upper", NaN))
    end
    c = get(kw, :coordinates, nothing)
    if c !== nothing
        d = known(spec(c, "units"), "coordinates", "coordinates")
        @mes gamut_declare_coordinates (Ptr{Cvoid}, Cstring, Cint, Cint, Cstring, Cstring) h cs(getstr(d, "units")) precision_code(get(precision, "coordinates", get(d, "precision", nothing))) Int(get(d, "axes", 3)) cs(getstr(d, "model")) cs(getstr(d, "output"))
    end
    for (name, v) in pairs_of(get(kw, :mesh_labels, nothing))
        d = known(spec(v, "at"), name, "mesh label")
        strs, ptrs = cstrings(get(d, "categories", String[]))
        GC.@preserve strs begin
            @mes gamut_declare_mesh_label (Ptr{Cvoid}, Cstring, Cstring, Ptr{Ptr{UInt8}}, Int64) h cs(name) cs(getstr(d, "at", "cell")) ptrs length(ptrs)
        end
    end
    function result(name, d, where)
        q = get(d, "q", nothing)
        bits = get(round_bits, name, get(d, "round_bits", -1))
        bits isa Real && !(bits isa Bool) && isinteger(bits) && typemin(Cint) <= bits <= typemax(Cint) ||
            throw(GamutError("E4", "$name: round_bits must be one integer in C int range"))
        @mes gamut_declare_result (Ptr{Cvoid}, Cstring, Cstring, Cstring, Cint, Cstring, Cstring, Cint, Cdouble, Cstring, Cstring, Cstring, Cstring, Cint, Cstring, Cstring) h cs(name) cs(where) cs(getstr(d, "units")) precision_code(get(precision, name, get(d, "precision", nothing))) cs(getstr(d, "of")) cs(getstr(d, "statistic")) (q === nothing ? 0 : 1) Float64(something(q, 0.0)) cs(getstr(d, "method")) cs(getstr(d, "with_respect_to")) cs(getstr(d, "axis")) cs(getstr(d, "vector")) Cint(bits) cs(getstr(d, "model")) cs(getstr(d, "output"))
    end
    for (name, v) in pairs_of(get(kw, :scalars, nothing))
        result(name, known(spec(v, "units"), name, "scalar"), "scalar")
    end
    for (name, v) in pairs_of(get(kw, :fields, nothing))
        d = known(spec(v, "units"), name, "field")
        result(name, d, getstr(d, "at", "node"))
    end
    g = get(kw, :generalisation_group, nothing)
    if g !== nothing
        @mes gamut_set_generalisation_group (Ptr{Cvoid}, Cstring) h cs(g)
    end
    for (name, v) in pairs_of(get(kw, :constants, nothing))
        (v isa Union{Number,AbstractString,AbstractArray{<:Number}} || length(v) != 2) &&
            throw(GamutError("", "$name: a constant is its value and its units, (12.5, \"m2\")"))
        number, units = v
        units = something(units, "")           # the core refuses it, with the name
        units isa Integer && !(units isa Bool) && units == 1 && (units = "1")   # a number without units
        units isa Union{Number,AbstractArray,Tuple} && throw(GamutError("E7",
            "$name: a constant is its value and its units, (12.5, \"m2\"); $(repr(units)) is not units " *
            "(a number without units has \"1\")", string(name)))
        if number isa Float32
            @mes gamut_set_constant (Ptr{Cvoid}, Cstring, Cstring, Cint, Cdouble, Int64) h cs(name) cs(units) 5 Float64(number) 0
        elseif number isa Integer && !(number isa Bool)
            @mes gamut_set_constant (Ptr{Cvoid}, Cstring, Cstring, Cint, Cdouble, Int64) h cs(name) cs(units) 4 0.0 Int64(number)
        else
            @mes gamut_set_constant (Ptr{Cvoid}, Cstring, Cstring, Cint, Cdouble, Int64) h cs(name) cs(units) 6 Float64(number) 0
        end
    end
end

function axes_of(kw)
    c = get(kw, :coordinates, nothing)
    c === nothing && return 3
    v = get(spec(c, "units"), "axes", 3)
    (v isa Integer && !(v isa Bool)) || throw(GamutError("E24", "coordinates: axes is 1, 2 or 3, not $(repr(v))"))
    return Int(v)
end

"""
    GamutFile.create(path; inputs, results, labels, meshes, mesh_labels, constants, axes, frames, notes,
                     format="gamut/2", n_rows, row_ids, source, writer, title, license, references,
                     portion_marking, generalisation_group, compression, ...)

Creates a study to write, a `GamutFile.NewStudy`. Give its runs one at a time with
`add_run!`, and close it, or use the do-block form:

    GamutFile.create("polar.gamut"; source="my solver", inputs=(alpha=(units="degree", role="condition"),),
                     results=(cl="1", cd="1")) do study
        GamutFile.add_run!(study, (alpha=2.0, cl=0.22, cd=0.01))
    end

`format` is "gamut/1" or "gamut/2". If an error ends the block, Gamut tries to save the
runs already accepted. For a study written by column, only a successful `close` saves the columns.

Declarations are named tuples or Dicts from a name to its words, as `(units="Pa", at="node")`,
or for a result, a mesh or a label to its units or role alone. A named tuple keeps the order of its names; those of a Dict are
stored by the alphabet. A word that a declaration does not know is refused.

- `inputs`: `units`; `role`, "design" for what is built, "time", or "condition" for everything
  else that is set for the run, such as a speed, a mesh size or a seed; `lower` and `upper`. A time can name in `run_group` the label that says which run each row belongs to.
- `results`: `units`; `at`, "node" or "cell", for values on a mesh, and `mesh` where there are
  several. One that describes another names it in `of`, with `statistic`, "std" or
  "quantile" with `q`, and a `method`; or `with_respect_to` an input.
- Of both: `dtype`, "float32", "float64" or "int64". Without it numbers are stored as Float64,
  whole ones too, or as Float32 where all are given so; one that would be rounded is
  refused. `vector`, as `("x", "y", "z")`, for one column per direction; `frame`, whose
  directions these are, which a vector that is not on a mesh needs; or with a frame
  `component`, the one direction that a single value is along, "-z" for the opposite of z;
  `reference_values`, as `(area="sref",)`, the names of what the numbers were made with, by
  words of yours; `axes`, the names of others in `axes`; `long_name` and `description`. `gamut/1` has no axes, long names or
  descriptions, has whole numbers in inputs alone, and gives an input with several values
  a `length`.
- `meshes`: `units` of the points; `varies`, "points" where only they move from run to run,
  "mesh" where each run has a mesh of its own, left out where every run has the same; `frame`,
  that the points are in, and `coordinates`, which of its coordinates they have, as `("x", "z")`. Where
  runs share shapes, `group` names the label, of the role "group", that says which shape
  each has: every run brings its mesh, and each shape is stored once.
  `gamut/1` has one, called "mesh", which takes a `dtype` of its points.
- `labels`: names rather than numbers, by their role or as `(role="status",
  categories=["converged", "failed"])`; `Bool` declares a false/true label.
- `mesh_labels`: zones or patches, by `mesh` and `at`, with `categories` as text or without
  for whole numbers. They come with the arrays on the mesh.
- `constants`: one number for the whole study and its units, as `(area=(12.5, "m2"),)`, or in
  `gamut/2` a vector, as `(hinge=(value=[6.0, 0.0, 0.5], units="m", vector=("x", "y", "z"), frame="body"),)`.
- `axes` (`gamut/2`): `(frequency=(values, "Hz"), part=["real", "imaginary"], mode=3)`.
- `frames` (`gamut/2`): right-handed coordinate frames, each by a description alone, as
  `(body="x aft, y to starboard, z up",)`, or by its words. `parent` is the frame that `origin` and
  `axes` are given in, as `(parent="body", origin="same", axes=(x="drag_direction", z="lift_direction"))`.
  Each of these is the name of a vector, "same" for that of the parent, or numbers:
  `[1.0, 0.0, 0.0]` for an axis and `([6.0, 0.0, 0.5], "m")` for an origin. An axis is a direction of
  length 1. A vector that an axis names and nothing declares has one value per run, which
  `add_run!` takes. `cylindrical_axis`, "x", "y" or "z", is the one that the directions "r" and
  "theta" are about. `long_name` and `description`.
- `n_rows` or `row_ids` (`gamut/2`): the rows, to write the study a column at a time with
  `add_mesh!`, `add_quantity!`, `add_label!` and `add_frame!` in place of `add_run!`. Inputs, results and
  meshes are then not declared here.
- `source` is where the numbers come from, such as your program. `notes`, `title`, `license`,
  `references` and `portion_marking` are about the file. `file_id`, `revision`,
  `parent_revision`, `computed_from_version_id` and `derived_from_version_ids` (`gamut/2`) say
  where the study comes from. `compression` is true, false or a level from 0 to 9.

**The earlier form.** A `gamut/1` file can also be declared by its parts, with `writer`,
`parameters`, `arrays`, `labels`, `scalars`, `fields`, `mesh_labels`, `constants`, `mesh`, `per`,
`coordinates`, `precision` and `round_bits`, and `create` then returns a `GamutFile.Study`,
whose `add_run!` and `add_runs!` take `fields`, `points` and `cells`:
`parameters = Dict("mach" => "1")`, `arrays = Dict("wall" => (units = "K", length = 200))`,
`fields = Dict("p" => (units = "Pa", at = "node"))`.
"""
function create(path::AbstractString; writer=nothing, mesh=nothing, per=nothing, kw...)
    if !isempty(intersect(keys(kw), NEWER_WORDS))
        old = (k => v for (k, v) in (:mesh => mesh, :per => per) if v !== nothing)
        format = get(kw, :format) do
            unsafe_string(ccall(sym(:gamut_writer_default_format), Cstring, ()))
        end
        return new_study(path, format, Dict{Symbol,Any}(:writer => writer, old..., (k => v for (k, v) in kw if k !== :format)...))
    end
    writer === nothing && throw(GamutError("", "gamut/1 needs writer, the name of your program"))
    axes_of(kw)                      # before the file exists: a refusal leaves none
    out = Ref{Ptr{Cvoid}}(C_NULL)
    @mes gamut_create (Cstring, Cstring, Cstring, Cstring, Ref{Ptr{Cvoid}}) cs(path) cs(writer) cs(something(mesh, "")) cs(something(per, "")) out
    return started(Study(out[], String(path), true, something(mesh, ""), something(per, "")), kw)
end
create(f::Function, path::AbstractString; kw...) = with_study(f, create(path; kw...))

"""
    GamutFile.create_model(path; writer, parameters, arrays, labels, scalars, fields,
                        constants, mesh, per, coordinates, trained_on, title, license,
                        references, source, portion_marking)

Creates a model file (spec section 7): parameters and arrays with bounds, every result
naming the model and output that computes it; then `add_model!`.
"""
function create_model(path::AbstractString; writer::AbstractString, mesh=nothing, per="fixed", kw...)
    axes_of(kw)                      # before the file exists: a refusal leaves none
    out = Ref{Ptr{Cvoid}}(C_NULL)
    @mes gamut_create_model (Cstring, Cstring, Cstring, Cstring, Ref{Ptr{Cvoid}}) cs(path) cs(writer) cs(something(mesh, "")) cs(per) out
    return started(Study(out[], String(path), true, something(mesh, ""), mesh === nothing ? "" : per), kw)
end
create_model(f::Function, path::AbstractString; kw...) = with_study(f, create_model(path; kw...))

const DECLARATIONS = (:parameters, :arrays, :labels, :scalars, :fields, :mesh_labels, :constants,
                      :coordinates, :precision, :round_bits, :title, :license, :references,
                      :source, :portion_marking, :generalisation_group, :compression, :trained_on)

function started(s::Study, kw)
    unknown = setdiff(keys(kw), DECLARATIONS)
    if !isempty(unknown)
        abandon(s, true)
        throw(GamutError("", "unknown keyword $(first(unknown)); the declarations are " *
                              join(DECLARATIONS, ", ")))
    end
    s.axes = axes_of(kw)
    try
        declare(s.handle, kw)
    catch
        # A half-declared file is not wanted; the declaration error stands.
        abandon(s, true)
        rethrow()
    end
    return s
end

# Whether the file is of gamut/2. What cannot be told is left to gamut_open,
# which says what is wrong.
function is_exchange(path)
    try
        return Exchange.identify(path) in (Exchange.STUDY, Exchange.CONTRACT)
    catch e
        # What cannot be opened at all is told by the reader of gamut/1, and what the file is by
        # this one.
        e isa GamutError || rethrow()
        startswith(e.rule, "E") || e.rule == "X1" && !startswith(e.message, "the file ") ||
            throw(GamutError("E1", "$path is no file that Gamut reads: $(e.message)"))
        return false
    end
end

"""
    GamutFile.open(path; mode="r", threads=1, check=nothing, memory=nothing)

Opens a study of either format to read. A `gamut/1` file gives a `GamutFile.Study`, and a
`gamut/2` file a `GamutFile.OpenStudy`; both have `names`, `describe`, `values`, `reasons`,
`mesh`, `study.n_rows` and `study.row_ids`, and `println(study)` says what it holds. Models
of `gamut/2`, predictions, revisions and links between meshes are read with
`GamutFile.Exchange`.

For `gamut/1`, `threads` decompresses field reads in that many threads. For `gamut/2`,
`check="all"` checks every value of the file first, where otherwise each is checked before
it is returned, and `memory` bounds the bytes that values may take together, half of the
computer's memory unless given. An option that the file's format does not have is refused.

`mode="a"` adds runs to either format with `add_run!`. For `gamut/2` it also
resumes an interrupted writer. Check `study.row_ids` before continuing.
"""
function open(path::AbstractString; mode::AbstractString="r", threads::Integer=1, check=nothing, memory=nothing)
    mode in ("r", "a") || throw(GamutError("", "mode is \"r\" or \"a\", not $(repr(mode))"))
    out = Ref{Ptr{Cvoid}}(C_NULL)
    if (mode == "a" && !isfile(path)) || is_exchange(path)
        if mode == "a"
            threads == 1 && check === nothing && memory === nothing ||
                throw(GamutError("", "threads, check and memory are for reading; leave them out with mode \"a\""))
            return add_to_two(path)
        end
        Exchange.identify(path) == Exchange.CONTRACT &&
            throw(GamutError("E1", "$path is a model of gamut/2, not a study; open it with GamutFile.Exchange.open_contract"))
        threads == 1 || throw(GamutError("", "$path is a gamut/2 file, which is read in one thread; leave threads out"))
        Exchange.with_options(; check, memory) do o
            @mes gamut_study_open (Cstring, Ptr{Cvoid}, Ref{Ptr{Cvoid}}) cs(path) o out
        end
        s = OpenStudy(out[], String(path), nothing)
        counted(out[])
        return s
    end
    if mode == "r"
        @mes gamut_open (Cstring, Ref{Ptr{Cvoid}}) cs(path) out
        s = Study(out[], String(path), false)   # owns the handle, so a refusal closes it
        try
            check === nothing && memory === nothing ||
                throw(GamutError("", "$path is a gamut/1 file; check and memory are for gamut/2 files"))
            s.mesh_kind = info(s, "mesh_kind")
            s.per = info(s, "per")
            s.group = startswith(s.per, "group:") ? s.per[7:end] : ""
            threads != 1 && @mes gamut_set_threads (Ptr{Cvoid}, Cint) s.handle threads
        catch
            close(s)
            rethrow()
        end
        return s
    end
    threads == 1 || throw(GamutError("", "threads is for reading; leave it out with mode \"a\""))
    kind, per, axes, declared = open(path; check, memory) do r
        r.mesh_kind, r.per, isempty(r.mesh_kind) ? 3 : parse(Int, get(attributes(r, "coordinates"), "axes", "3")), declared_in(r)
    end
    @mes gamut_open_append (Cstring, Ref{Ptr{Cvoid}}) cs(path) out
    s = Study(out[], String(path), true, kind, per)
    s.axes = axes
    s.declared = declared
    s.warns = true
    return s
end
open(f::Function, path::AbstractString; kw...) = with_study(f, open(path; kw...))

# --- writing ----------------------------------------------------------------------------

# Whole numbers in int64's range, not a character's code or a rounded value.
function int64_exactly(v, name)
    for x in v
        x isa Real && isinteger(x) && typemin(Int64) <= x <= typemax(Int64) && x != 2.0^63 ||
            throw(GamutError("E4", "$name is int64 and takes whole numbers in its range, not $(repr(x))"))
    end
    return Vector{Int64}(v)
end

# Values as Float64, refusing an integer a Float64 would round (past 2^53), as
# the core does: for values computed with here before the core sees them.
function float64_exactly(v, name)
    for x in v
        x isa Real || throw(GamutError("E4", "$name takes numbers, not $(typeof(x))"))
        x isa Integer && !(x isa Bool) && Float64(x) != x &&
            throw(GamutError("E4", "$name: $x is not exact as a float64, which holds every integer only to 2^53"))
    end
    return Float64.(v)
end

function stage_geometry(s::Study, points, cells, labels)
    h = handle(s)
    if points !== nothing
        p = points isa AbstractMatrix ? points : reshape(points, :, 1)
        T = eltype(p) in (Float32, Float64) ? eltype(p) : Float64
        buf = c_order(T === eltype(p) ? p : float64_exactly(p, "coordinates"))
        GC.@preserve buf begin
            @mes gamut_geometry_points (Ptr{Cvoid}, Cint, Ptr{Cvoid}, Int64, Int64, Cint) h DTYPE[T] pointer(buf) length(buf) size(p, 1) size(p, 2)
        end
    end
    if cells !== nothing
        (cells isa AbstractArray{<:Number} || length(cells) != 3) &&
            throw(GamutError("", "cells are (types, offsets, connectivity) as VTK gives them: a type per " *
                                 "cell, where each cell starts with the total last, and node numbers from 0"))
        types = Vector{UInt8}(cells[1])
        offsets = Vector{Int64}(cells[2])
        conn = Vector{Int64}(cells[3])
        @mes gamut_geometry_cells (Ptr{Cvoid}, Ptr{UInt8}, Int64, Ptr{Int64}, Int64, Ptr{Int64}, Int64) h types length(types) offsets length(offsets) conn length(conn)
    end
    for (name, v) in pairs_of(labels)
        vals = Vector{Int64}(v)
        @mes gamut_geometry_label (Ptr{Cvoid}, Cstring, Ptr{Int64}, Int64) h cs(name) vals length(vals)
    end
end

"""
    set_mesh!(study; points=nothing, cells=nothing, labels=nothing, n_nodes=nothing)

A shared mesh: its cells `(types, offsets, connectivity)`, its fixed mesh
labels, and its points (nodes × axes) when the geometry is fixed; when the
coordinates come with the runs, `n_nodes` instead of points.
"""
function set_mesh!(s::Study; points=nothing, cells=nothing, labels=nothing, n_nodes=nothing)
    @alone s begin
    need_writer(s)
    h = handle(s)
    @mes gamut_geometry_begin (Ptr{Cvoid},) h
    if points === nothing
        n_nodes === nothing && throw(GamutError("", "give the points, or n_nodes when the " *
                                                     "coordinates come with the runs"))
        @mes gamut_geometry_points (Ptr{Cvoid}, Cint, Ptr{Cvoid}, Int64, Int64, Cint) h 6 C_NULL 0 n_nodes s.axes
    end
    stage_geometry(s, points, cells, labels)
    @mes gamut_set_mesh (Ptr{Cvoid},) h
    end
    return nothing
end

"""
    add_run!(study, values; fields=nothing, points=nothing, cells=nothing, mesh_labels=nothing)

Adds one run and returns its id. `values` maps each parameter, label (by
name, or a Bool for a yes/no label) and scalar to this run's value, and
each array to its values; `fields` each field to one value per node or cell.

    add_run!(study, values=nothing; mesh)

In a study that `GamutFile.open(path; mode="a")` opened, a run can be given as to a new
study: its fields among the values or as arrays on `mesh`, a `GamutFile.Mesh`.
"""
function add_run!(s::Study, values=nothing; fields=nothing, points=nothing, cells=nothing, mesh_labels=nothing, mesh=nothing)
    earlier = any(!isnothing, (fields, points, cells, mesh_labels))
    if mesh !== nothing || !earlier && as_new(s, values)
        earlier && throw(GamutError("", "give the mesh of the run as mesh, or its fields, points and cells, not both"))
        return add_more!(s, values, mesh)
    end
    # An array's values are one run of them: a 1 × length row.
    one_run(v) = v isa AbstractVector ? reshape(collect(v), 1, :) : [v]
    cols = Dict{String,Any}(k => one_run(v) for (k, v) in pairs_of(values))
    flds = Dict{String,Any}(k => (s.mesh_kind == "changing" ? collect(v) : reshape(collect(v), 1, :))
                            for (k, v) in pairs_of(fields))
    return commit!(s, 1, cols, flds, points === nothing ? nothing : [points],
                   cells === nothing ? nothing : [cells],
                   mesh_labels === nothing ? nothing : [mesh_labels])[1]
end

"""
    add_runs!(study, columns; fields=nothing, points=nothing, cells=nothing, mesh_labels=nothing)

Adds many runs at once: `columns` maps each name to one value per run, and
each array to runs × length; `fields` to runs × sites (a changing mesh: every run's values end to end),
where values on a grid, runs × nx × ny, are given as `reshape(p, size(p, 1), :)`
if nx varies fastest along the sites;
`points`, `cells`, `mesh_labels` one per run (`nothing` for the points of a
group member whose geometry is given already).
"""
function add_runs!(s::Study, columns; fields=nothing, points=nothing, cells=nothing, mesh_labels=nothing)
    cols = columns_of(columns)
    # Runs: a column's length, an array's rows.
    lengths = unique(runs_in(v) for v in values(cols))
    length(lengths) == 1 || throw(GamutError("E5", "every column needs the same number of runs; given " *
        (isempty(cols) ? "no columns" : join(("$k $(runs_in(v))" for (k, v) in sort!(collect(cols); by=first)), ", "))))
    return commit!(s, lengths[1], cols, Dict{String,Any}(pairs_of(fields)), points, cells, mesh_labels)
end

# The runs an array's or a field's values are given for: its rows, or one per value.
runs_in(v) = v isa AbstractArray && ndims(v) > 1 ? size(v, 1) : length(v)

# The values cross in C order, which gives a run's values on a grid, as
# add_run! takes them, in another order than vec does.
function one_row_each(v, name)
    ndims(v) > 2 && count(>(1), size(v)[2:end]) > 1 &&
        throw(GamutError("E5", "$name: the values are $(join(size(v), " × ")); give each run's in one row, " *
                               "in the order of the sites. Where a grid's first axis varies fastest along them, " *
                               "that is reshape(values, size(values, 1), :); where its last one does, " *
                               "reshape(permutedims(values, $((1, reverse(2:ndims(v))...))), size(values, 1), :)"))
    return v
end

# Columns by name; a number, a name or `missing` alone is a column of one,
# never the letters of the name.
columns_of(d) = Dict{String,Any}(k => v isa Union{Number,AbstractString,Missing} ? [v] : v for (k, v) in pairs_of(d))

commit!(s::Study, args...) = @alone s commit_alone!(s, args...)

function commit_alone!(s::Study, n, columns, fields, points, cells, mesh_labels)
    need_writer(s)
    h = handle(s)
    @mes gamut_batch_begin (Ptr{Cvoid}, Int64) h n
    keep = Any[]
    group_names = nothing
    for (name, vals) in columns
        v = collect(vals)
        if holds_names(v)
            names = label_names(v, name)
            strs, ptrs = cstrings(names)
            GC.@preserve strs begin
                @mes gamut_batch_names (Ptr{Cvoid}, Cstring, Ptr{Ptr{UInt8}}, Int64) h cs(name) ptrs length(ptrs)
            end
            name == s.group && (group_names = names)
            continue
        end
        buf = numbers(c_order(one_row_each(v, name)), name)      # an array, runs × length, in C order
        push!(keep, buf)
        first = ndims(v) > 1 ? size(v, 1) : 0
        @mes gamut_batch_values (Ptr{Cvoid}, Cstring, Cint, Ptr{Cvoid}, Int64, Int64) h cs(name) DTYPE[eltype(buf)] pointer(buf) first length(buf)
    end
    for (name, vals) in fields
        buf = numbers(c_order(one_row_each(vals, name)), name)
        push!(keep, buf)
        first = ndims(vals) > 1 ? size(vals, 1) : 0
        @mes gamut_batch_values (Ptr{Cvoid}, Cstring, Cint, Ptr{Cvoid}, Int64, Int64) h cs(name) DTYPE[eltype(buf)] pointer(buf) first length(buf)
    end
    given(x, i) = x !== nothing && i <= length(x) && x[i] !== nothing && !isempty(x[i])
    if any(i -> (points === nothing || i <= length(points) && points[i] === nothing) &&
                (given(cells, i) || given(mesh_labels, i)), 1:n)
        throw(GamutError("", "cells and mesh labels come with a run's points; give the points too, or " *
                             "leave them out when the run uses the mesh the file has"))
    end
    if points !== nothing
        pts = collect(points)
        cls = cells === nothing ? fill(nothing, length(pts)) : collect(cells)
        mls = mesh_labels === nothing ? fill(nothing, length(pts)) : collect(mesh_labels)
        for (what, given) in (("cells", cls), ("mesh_labels", mls))
            length(given) == length(pts) ||
                throw(GamutError("E5", "$what: $(length(given)) given for the points of $(length(pts)) runs; give one per run"))
        end
        if !isempty(s.group)
            group_names === nothing && throw(GamutError("E2", "give $(s.group) by name so " *
                                                               "geometry can be matched to members"))
            length(pts) == n || throw(GamutError("E5", "points: $(length(pts)) given for $n runs; give one per " *
                "run (nothing for a group member whose geometry is given already)"))
            for (i, member) in enumerate(group_names)
                pts[i] === nothing && continue
                @mes gamut_geometry_begin (Ptr{Cvoid},) h
                stage_geometry(s, pts[i], cls[i], mls[i])
                @mes gamut_batch_geometry_for_member (Ptr{Cvoid}, Cstring) h cs(member)
            end
        else
            for i in eachindex(pts)
                @mes gamut_geometry_begin (Ptr{Cvoid},) h
                stage_geometry(s, pts[i], cls[i], mls[i])
                @mes gamut_batch_geometry_for_row (Ptr{Cvoid},) h
            end
        end
    end
    first = Ref{Int64}(0)
    GC.@preserve keep begin
        @mes gamut_batch_commit (Ptr{Cvoid}, Ref{Int64}) h first
    end
    return collect(first[]:first[]+n-1)
end

# Whether a column holds names: text or Bools, and text as a table reader gives
# it, in a type that also admits `missing`.
holds_names(v) = eltype(v) <: Union{AbstractString,Bool,Missing} && eltype(v) !== Missing ||
    eltype(v) == Any && all(x -> x isa Union{AbstractString,Bool}, v)

# A label's names as text. string(missing) is the name "missing", so one
# without a name is refused.
function label_names(v, name)
    any(x -> x === missing || x === nothing, v) &&
        throw(GamutError("E5", "$name: a label is never missing; name it, or leave the run out"))
    return String[string(x) for x in v]
end

# Values as one of the core's dtypes, kept as given (precision is the
# core's to resolve).
function numbers(v::AbstractArray, name)
    T = eltype(v)
    if T !== Missing && Missing <: T && !any(ismissing, v)   # a table's column that has no gap
        T = nonmissingtype(T)
        v = convert(AbstractArray{T}, v)
    end
    T in (Float32, Float64, Int8, UInt8, Int32, Int64) && return collect(v)
    T <: Bool && throw(GamutError("E4", "$name: booleans are given as a label's names"))
    T <: Integer && return Vector{Int64}(vec(v))
    T <: Real && return float64_exactly(vec(v), name)
    all(x -> x isa Integer && !(x isa Bool), v) && return Int64[x for x in v]
    all(x -> x isa Real, v) && return float64_exactly(vec(v), name)
    any(ismissing, v) && throw(GamutError("E5", "$name: a value is missing; give NaN for a result a run " *
                                                "does not have. An input or a label is never missing"))
    throw(GamutError("E4", "$name: values are numbers; got $(T)"))
end

"""    set_note!(study, key, value)    Free-form public notes: text, integers, floats; `nothing` is refused."""
function set_note!(s::Study, key, value)
    value isa Union{Nothing,Missing} &&
        throw(GamutError("", "$key: a note is text, an integer or a float, not $(repr(value))"))
    if value isa Integer       # a Bool is the integer 1 or 0, as in Python
        @alone s @mes gamut_set_note_int (Ptr{Cvoid}, Cstring, Int64) handle(s) cs(key) Int64(value)
    elseif value isa Real
        @alone s @mes gamut_set_note_float (Ptr{Cvoid}, Cstring, Cdouble) handle(s) cs(key) Float64(value)
    else
        @alone s @mes gamut_set_note_text (Ptr{Cvoid}, Cstring, Cstring) handle(s) cs(key) cs(string(value))
    end
end

# --- reading ----------------------------------------------------------------------------

function info(s::Study, key)
    out = Ref{Ptr{Cvoid}}(C_NULL)
    @reading s @mes gamut_info (Ptr{Cvoid}, Cstring, Ref{Ptr{Cvoid}}) handle(s) cs(key) out
    v = take_strings(out[])
    return isempty(v) ? "" : v[1]
end

function Base.getproperty(s::Study, name::Symbol)
    name === :kind && return (need_reader(s); info(s, "kind"))
    name === :type && return (need_reader(s); info(s, "type"))
    name === :row_count && return (need_reader(s); parse(Int, info(s, "row_count")))
    name === :n_rows && return Int(core(row_total, s))
    name === :row_ids && return core(row_numbers, s)
    name === :format && return "gamut/1"
    name === :notes && return core(h -> core_tree(out -> @mes gamut_study_notes (Ptr{Cvoid}, Ref{Ptr{Cvoid}}) h out), s)
    name === :addons && return begin
        need_reader(s)
        out = Ref{Ptr{Cvoid}}(C_NULL)
        @reading s @mes gamut_info (Ptr{Cvoid}, Cstring, Ref{Ptr{Cvoid}}) handle(s) "addons" out
        take_strings(out[])
    end
    return getfield(s, name)
end
Base.propertynames(::Study) = (:path, :kind, :type, :row_count, :addons, :format, :n_rows, :row_ids, :notes)

# The groups of a gamut/1 file; its other kinds are those of a study of either format.
const GROUPS = ("parameters", "arrays", "labels", "scalars", "constants", "node_fields", "cell_fields", "node_labels",
                "cell_labels", "tables", "models")

function names(s::Study, group)
    need_reader(s)
    string(group) in GROUPS || return core(h -> core_names(h, group), s)
    out = Ref{Ptr{Cvoid}}(C_NULL)
    @reading s @mes gamut_names (Ptr{Cvoid}, Cstring, Ref{Ptr{Cvoid}}) handle(s) cs(group) out
    return take_strings(out[])
end

function describe(s::Study, name=nothing)
    key = name === nothing ? "" : string(name)
    all, shared = try
        core(h -> (facts(h, key), key in core_names(h, "meshes") || key in core_names(h, "vectors")), s)
    catch e
        e isa GamutError || rethrow()
        Dict{String,Any}(), false                 # coordinates or models/<id>, or nothing
    end
    return Info(all, shared ? Dict{String,String}() : attributes(s, name))
end

# A concept's attributes as the file has them, text; with no name the file's own.
function attributes(s::Study, name=nothing)
    need_reader(s)
    key = name === nothing ? "" : string(name)
    @alone s get!(s.described, key) do
        k, v = Ref{Ptr{Cvoid}}(C_NULL), Ref{Ptr{Cvoid}}(C_NULL)
        @mes gamut_describe (Ptr{Cvoid}, Cstring, Ref{Ptr{Cvoid}}, Ref{Ptr{Cvoid}}) handle(s) cs(key) k v
        Dict(zip(take_strings(k[]), take_strings(v[])))
    end |> copy
end

# A concept's attributes as a reader relies on them: an entry the file lacks
# is refused, rather than a missing key.
struct Declaration
    name::String
    entries::Dict{String,String}
end
declared(s::Study, name) = Declaration(string(name), attributes(s, name))
Base.get(d::Declaration, key, default) = get(d.entries, key, default)
Base.haskey(d::Declaration, key) = haskey(d.entries, key)
Base.getindex(d::Declaration, key) = haskey(d.entries, key) ? d.entries[key] :
    throw(GamutError("", "$(d.name) has no $key; gamut validate says what the file breaks", d.name))

"""
    model_numbers(study, id)

A model's stored numbers (spec section 12) as a Dict; its type need not be
registered. A file keeps no order of a Dict's keys, so look each up by its
name.
"""
function model_numbers(s::Study, id)
    need_reader(s)
    out = Ref{Ptr{Cvoid}}(C_NULL)
    @reading s @mes gamut_model_numbers (Ptr{Cvoid}, Cstring, Ref{Ptr{Cvoid}}) handle(s) cs(id) out
    try
        return from_tree(out[])
    finally
        ccall(sym(:gamut_tree_free), Cvoid, (Ptr{Cvoid},), out[])
    end
end

function read(s::Study, name, rows, sites, ::Type{T}; squeeze=true) where {T}
    need_reader(s)
    r, x = selection(rows, "rows"), selection(sites, "sites")
    shape = zeros(Int64, 4)
    rank = Ref{Cint}(0)
    rsel, ssel = Ref(r.sel), Ref(x.sel)
    rk, xk = r.keep, x.keep
    dims, buf = GC.@preserve rk xk @reading s begin
        @mes gamut_shape (Ptr{Cvoid}, Cstring, Ref{CSel}, Ref{CSel}, Ref{Cint}, Ptr{Int64}, Cint) handle(s) cs(name) rsel ssel rank shape length(shape)
        local dims = shape[1:rank[]]           # local, or Julia boxes the function's own
        local buf = Vector{T}(undef, prod(dims; init=1))
        @mes gamut_read (Ptr{Cvoid}, Cstring, Ref{CSel}, Ref{CSel}, Cint, Ptr{Cvoid}, Int64) handle(s) cs(name) rsel ssel DTYPE[T] pointer(buf) sizeof(buf)
        dims, buf
    end
    out = from_c_order(buf, dims)
    if squeeze && r.single && length(dims) >= 1 && dims[1] == 1
        out = length(dims) == 1 ? out[1] : selectdim(out, 1, 1) |> collect
    end
    return out
end

result_type(s, name) = get(attributes(s, name), "dtype", "") == "float32" ? Float32 : Float64

get_row_ids(s::Study; rows=nothing) = read(s, "row", rows, nothing, Int64)
get_parameter(s::Study, name; rows=nothing) =
    read(s, name, rows, nothing, get(attributes(s, name), "dtype", "") == "int64" ? Int64 : Float64)
# Read as integers, the values of any other name would be cut to them.
function get_label_codes(s::Study, name; rows=nothing)
    get(attributes(s, name), "kind", "") in ("label", "mesh_label") || throw(GamutError("", "no label $(repr(string(name)))"))
    return read(s, name, rows, nothing, Int64)
end
"""
    get_array(study, name; rows=nothing, values=nothing)

An array's values, runs × length (one row given as an integer: its values
alone); `values` selects among them.
"""
get_array(s::Study, name; rows=nothing, values=nothing) =
    read(s, name, rows, values, get(attributes(s, name), "dtype", "") == "int64" ? Int64 : Float64)
get_scalar(s::Study, name; rows=nothing) =
    get(attributes(s, name), "dtype", "") == "int64" ? float64_exactly(read(s, name, rows, nothing, Int64), name) :
        read(s, name, rows, nothing, result_type(s, name))

"""
    outside(study, name; rows=nothing)

How far each row's value of the parameter `name`, or each value of the
array `name` (runs × length), lies outside the bounds the file declares for
it, in its units: 0 inside or on a bound, `value - lower` (negative) below,
`value - upper` (positive) above, `NaN` where the value is missing. One
with no bounds is refused. The
answer of `evaluate` keeps the model's bounds, so this says which of its
rows lie outside the range the model was fitted on, and how far.
"""
function outside(s::Study, name; rows=nothing)
    need_reader(s)
    r = selection(rows, "rows")
    shape = zeros(Int64, 4)
    rank = Ref{Cint}(0)
    rsel = Ref(r.sel)
    rk = r.keep
    dims, out = GC.@preserve rk @reading s begin
        @mes gamut_shape (Ptr{Cvoid}, Cstring, Ref{CSel}, Ptr{CSel}, Ref{Cint}, Ptr{Int64}, Cint) handle(s) cs(name) rsel C_NULL rank shape length(shape)
        # Sized as a read of the parameter or array; for any other name the
        # core refuses.
        local dims = rank[] >= 1 ? shape[1:rank[]] : Int64[0]
        local out = Vector{Float64}(undef, prod(dims))
        @mes gamut_outside (Ptr{Cvoid}, Cstring, Ref{CSel}, Ptr{Float64}, Int64) handle(s) cs(name) rsel out sizeof(out)
        dims, out
    end
    length(dims) == 1 && return r.single ? out[1] : out
    a = from_c_order(out, dims)
    return r.single ? a[1, :] : a
end

function get_label(s::Study, name; rows=nothing)
    need_reader(s)
    r = selection(rows, "rows")
    out = Ref{Ptr{Cvoid}}(C_NULL)
    rsel = Ref(r.sel)
    rk = r.keep
    GC.@preserve rk @reading s begin
        @mes gamut_label_names (Ptr{Cvoid}, Cstring, Ref{CSel}, Ref{Ptr{Cvoid}}) handle(s) cs(name) rsel out
    end
    v = take_strings(out[])
    return r.single ? v[1] : v
end

"""    get_constant(study, name)    A constant's value. Any other name is refused."""
function get_constant(s::Study, name)
    kind = get(attributes(s, name), "kind", "")
    kind == "constant" || throw(GamutError("", "$name is not a constant" *
        (kind in ("parameter", "array", "label", "scalar", "field", "mesh_label") ? "; read it with get_$kind" : "")))
    get(attributes(s, name), "dtype", "") == "int64" ? read(s, name, nothing, nothing, Int64) :
        read(s, name, nothing, nothing, Float64)
end

function one_row(row)
    row === nothing && return nothing
    (row isa Integer && !(row isa Bool)) || throw(GamutError("", "row: one integer position; got $(repr(row))"))
    return [row]
end

"""    get_cells(study; row=nothing)    (types, offsets, connectivity); a changing mesh needs the row."""
function get_cells(s::Study; row=nothing)
    r = one_row(row)
    return (read(s, "cells/types", r, nothing, UInt8), read(s, "cells/offsets", r, nothing, Int64),
            read(s, "cells/connectivity", r, nothing, Int64))
end

"""    get_points(study; row=nothing)    nodes × axes; a row is needed unless per = fixed."""
function get_points(s::Study; row=nothing)
    row === nothing && s.per ∉ ("fixed", "") && throw(GamutError("", "this mesh's geometry changes; give the row"))
    T = get(attributes(s, "coordinates"), "dtype", "") == "float32" ? Float32 : Float64
    out = read(s, "coordinates", one_row(row), nothing, T; squeeze=false)
    return row !== nothing && s.mesh_kind == "shared" ? out[1, :, :] : out
end

"""    get_field(study, name; rows=nothing, nodes=nothing, cells=nothing)    runs × sites on a shared mesh."""
function get_field(s::Study, name; rows=nothing, nodes=nothing, cells=nothing)
    nodes !== nothing && cells !== nothing &&
        throw(GamutError("", "$name: give nodes or cells, not both"))
    sites = nodes !== nothing ? nodes : cells
    if sites !== nothing
        given = nodes !== nothing ? "nodes" : "cells"
        at = get(attributes(s, name), "location", "")
        at in ("node", "cell") && given != at * "s" &&
            throw(GamutError("", "$name is a $at field: choose its sites with $(at)s, not $given"))
    end
    if s.mesh_kind == "changing"
        rows isa Integer && !(rows isa Bool) || rows isa AbstractVector && length(rows) == 1 ||
            throw(GamutError("", "$name: a changing mesh is read one row at a time; reads " *
                                  "across rows need a shared mesh"))
        rows = rows isa Integer ? [rows] : collect(rows)
    end
    # A changing mesh's field has no row axis (one row at a time).
    return read(s, name, rows, sites, result_type(s, name); squeeze=s.mesh_kind != "changing")
end

function get_mesh_label(s::Study, name; row=nothing)
    get(attributes(s, name), "kind", "") == "mesh_label" || throw(GamutError("", "no mesh label $(repr(string(name)))"))
    out = read(s, name, one_row(row), nothing, Int64; squeeze=false)
    return row !== nothing && s.mesh_kind == "shared" ? out[1, :] : out
end

"""    categories(study, name)    The category table of a label or mesh label: code c names entry c + 1."""
function categories(s::Study, name)
    t = get(attributes(s, name), "category", "")
    isempty(t) && throw(GamutError("", "$name has no category table; its codes are its values"))
    out = Ref{Ptr{Cvoid}}(C_NULL)
    @reading s @mes gamut_table (Ptr{Cvoid}, Cstring, Ref{Ptr{Cvoid}}) handle(s) cs(t) out
    return take_strings(out[])
end

"""    table(study; names=nothing, rows=nothing)    the run table as columns; labels as names."""
function table(s::Study; names=nothing, rows=nothing)
    params = GamutFile.names(s, "parameters")
    labels = GamutFile.names(s, "labels")
    arrays = GamutFile.names(s, "arrays")
    names isa AbstractString && (names = [names])
    names = something(names, vcat(params, labels, GamutFile.names(s, "scalars")))
    out = Dict{String,Any}()
    for n in names
        out[n] = n in labels ? get_label(s, n; rows) : n in params ? get_parameter(s, n; rows) :
                 n in arrays ? get_array(s, n; rows) : get_scalar(s, n; rows)
    end
    return out
end

"""    select(study, where)    the 1-based row positions matching, e.g. "mach > 0.5 and status == converged"."""
function select(s::Study, where)
    need_reader(s)
    # The core refuses a larger file before it fills a buffer, so none
    # larger is allocated.
    out = Vector{Int64}(undef, 0 < s.row_count <= MAX_ROWS_SCANNED ? s.row_count : 1)
    n = Ref{Int64}(0)
    @reading s @mes gamut_select (Ptr{Cvoid}, Cstring, Ptr{Int64}, Int64, Ref{Int64}) handle(s) cs(where) out length(out) n
    return out[1:n[]] .+ 1
end

"""
    related(study, name)

The names of its std, quantiles, derivatives and vector parts (spec section
6). Of two results that are its std, or the same quantile or derivative, the
last is given, with a warning that names both.
"""
function related(s::Study, name)
    need_reader(s)
    t, k, n = Ref{Ptr{Cvoid}}(C_NULL), Ref{Ptr{Cvoid}}(C_NULL), Ref{Ptr{Cvoid}}(C_NULL)
    @reading s @mes gamut_related (Ptr{Cvoid}, Cstring, Ref{Ptr{Cvoid}}, Ref{Ptr{Cvoid}}, Ref{Ptr{Cvoid}}) handle(s) cs(name) t k n
    kinds, keys, names = take_strings(t[]), take_strings(k[]), take_strings(n[])
    out = Dict{String,Any}("std" => nothing, "quantiles" => Dict{Float64,String}(),
                           "derivatives" => Dict{String,String}(), "vector" => String[])
    function only_one(what, first, last)
        first === nothing || @warn "$name has two results that are its $what, $first and $last; related gives $last"
        return last
    end
    for (kind, key, other) in zip(kinds, keys, names)
        kind == "std" && (out["std"] = only_one("std", out["std"], other))
        if kind == "quantile"
            q = parse(Float64, key)
            out["quantiles"][q] = only_one("quantile $key", get(out["quantiles"], q, nothing), other)
        end
        kind == "derivative" &&
            (out["derivatives"][key] = only_one("derivative by $key", get(out["derivatives"], key, nothing), other))
        kind == "vector" && push!(out["vector"], other)
    end
    return out
end

# --- copies between files --------------------------------------------------------------

"""
    GamutFile.append!(dst, src; marking=nothing, marking_from=nothing, fill_missing_results=false)

Adds the rows of `src` to `dst` and returns how many. Use one format
throughout. In `gamut/2`, one revision keeps every row ID. Give each job
distinct IDs. If markings differ, give `marking` or set `marking_from` to
`"destination"` or `"source"`. To fill absent floating-point result columns
with NaN (unspecified), give `fill_missing_results=true`. In `gamut/1`, rows get
new IDs continuing dst's and tables merge by name. Both need the same declarations
(bounds may differ), the same mesh, and one geometry for a group member
found in both; everything is checked before the first row is written. A
marked `src` whose portion marking is not dst's is refused (E27);
`marking` states the marking the result carries, which dst then carries,
whatever the two files did.
"""
append!(dst::AbstractString, src::AbstractString; options...) = append!(dst, [src]; options...)

"""
    GamutFile.append!(dst, srcs::AbstractVector; marking=nothing, marking_from=nothing, fill_missing_results=false,
                      strict=false, remarks=nothing)

`append!` for several files at once, in order: `dst` is copied once and
gets every file's rows or none. For the second source's marking use
`marking_from="source:2"`. An error names the file it is about.
For `gamut/2`, pass a `Vector{String}` as `remarks` to keep the comparisons.
Use `strict=true` to refuse unresolved comparisons before replacement.
"""
function append!(dst::AbstractString, srcs::AbstractVector{<:AbstractString}; marking=nothing, marking_from=nothing,
                 fill_missing_results::Bool=false, strict::Bool=false, remarks=nothing)
    remarks === srcs && throw(GamutError("", "use separate lists for source paths and remarks"))
    n = Ref{Int64}(0)
    Exchange.with_remarks(remarks) do r
        strs, ptrs = cstrings(srcs)
        Exchange.with_options(; marking, marking_from, fill_missing_results, strict) do o
            GC.@preserve strs @mes gamut_append_files_with (Cstring, Ptr{Ptr{UInt8}}, Int64, Ptr{Cvoid}, Ref{Int64}, Ptr{Ptr{Cvoid}}) cs(dst) ptrs length(ptrs) o n r
        end
    end
    return Int(n[])
end

"""
    GamutFile.extract(src, dst, rows)

The selected rows of `src` (1-based positions or a range) as a new file
`dst`: ids kept, every table whole, a changing mesh's instances reduced to
those the rows use.
"""
function extract(src::AbstractString, dst::AbstractString, rows)
    r = selection(rows, "rows")
    rsel = Ref(r.sel)
    rk = r.keep
    GC.@preserve rk begin
        @mes gamut_extract (Cstring, Cstring, Ref{CSel}) cs(src) cs(dst) rsel
    end
    return nothing
end

"""
    GamutFile.write_copy(src, dst)

`src` rewritten as `dst` with the default layout (chunks, compression),
keeping its identity (file_id, created). Choose a new path. If the writer
cannot reproduce a record, the error identifies it before `dst` is created
(spec section 17).
"""
write_copy(src::AbstractString, dst::AbstractString) =
    (@mes gamut_write_copy (Cstring, Cstring) cs(src) cs(dst); nothing)

# --- validation -------------------------------------------------------------------------

struct Finding
    rule::String
    severity::String
    path::String
    message::String
end

"""
    GamutFile.validate(path)

Return findings for either format. A valid file can have warnings.
Use `any(f -> f.severity == "error", findings)` to check for errors.
"""
function validate(path::AbstractString)
    out = Ref{Ptr{Cvoid}}(C_NULL)
    @mes gamut_validate (Cstring, Ref{Ptr{Cvoid}}) cs(path) out
    r = out[]
    try
        n = ccall(sym(:gamut_report_count), Int64, (Ptr{Cvoid},), r)
        findings = Finding[]
        for i in 0:n-1
            rule, sev, p, msg = (Ref{Cstring}() for _ in 1:4)
            ccall(sym(:gamut_report_get), Cint, (Ptr{Cvoid}, Int64, Ref{Cstring}, Ref{Cstring}, Ref{Cstring}, Ref{Cstring}), r, i, rule, sev, p, msg)
            push!(findings, Finding(unsafe_string(rule[]), unsafe_string(sev[]), unsafe_string(p[]), unsafe_string(msg[])))
        end
        return findings
    finally
        ccall(sym(:gamut_report_free), Cvoid, (Ptr{Cvoid},), r)
    end
end

# --- model data and models ---------------------------------------------------------------

# `bytes`: whether UInt8 arrays are raw bytes, which only a gamut/2 contract holds.
function to_tree(numbers::AbstractDict; bytes=false)
    out = Ref{Ptr{Cvoid}}(C_NULL)
    @mes gamut_tree_new (Ref{Ptr{Cvoid}},) out
    t = out[]
    try
        fill_tree(t, "", numbers, bytes)
    catch
        ccall(sym(:gamut_tree_free), Cvoid, (Ptr{Cvoid},), t)
        rethrow()
    end
    return t
end

# The C interface takes a path of keys, so a "/" in one would make two of it,
# and replace what the first of them already holds.
function one_key(k)
    occursin('/', string(k)) && throw(GamutError("E8", "the model-data key $(repr(string(k))) is not a legal name: " *
                                                       "a name holds no '/'; use a Dict within the Dict"))
    return k
end

function fill_tree(t, prefix, d, bytes)
    # :scale and "scale" are two keys of a Dict and one of a file.
    seen = Set{String}()
    for (given, v) in d
        one_key(given)
        k = string(given)
        k in seen && throw(GamutError("E8", "$(isempty(prefix) ? "the model data" : prefix) has the key $(repr(k)) twice"))
        push!(seen, k)
        key = isempty(prefix) ? k : string(prefix, "/", k)
        if v === nothing
            @mes gamut_tree_set_null (Ptr{Cvoid}, Cstring) t cs(key)
        elseif v isa Bool
            @mes gamut_tree_set_bool (Ptr{Cvoid}, Cstring, Cint) t cs(key) (v ? 1 : 0)
        elseif v isa Integer
            @mes gamut_tree_set_int (Ptr{Cvoid}, Cstring, Int64) t cs(key) Int64(v)
        elseif v isa Real
            @mes gamut_tree_set_float (Ptr{Cvoid}, Cstring, Cdouble) t cs(key) Float64(v)
        elseif v isa AbstractString
            @mes gamut_tree_set_string (Ptr{Cvoid}, Cstring, Cstring) t cs(key) cs(v)
        elseif v isa AbstractDict
            @mes gamut_tree_set_dict (Ptr{Cvoid}, Cstring) t cs(key)
            fill_tree(t, key, v, bytes)
        elseif v isa AbstractArray && eltype(v) <: AbstractString
            ndims(v) == 1 || throw(GamutError("E18", "$key: text is stored as one list of strings, " *
                                                     "not an array of $(ndims(v)) axes"))
            strs, ptrs = cstrings(v)
            GC.@preserve strs begin
                @mes gamut_tree_set_strings (Ptr{Cvoid}, Cstring, Ptr{Ptr{UInt8}}, Int64) t cs(key) ptrs length(ptrs)
            end
        elseif v isa AbstractArray
            bytes && !(eltype(v) <: Union{Bool,UInt8,Int32,Int64,Float64}) &&
                throw(GamutError("", "$key: an array of Bool, UInt8, Int32, Int64 or Float64 is required, not " *
                                     "$(typeof(v)); nothing is converted"))
            a = eltype(v) <: Bool ? Int8.(v) : eltype(v) <: Union{Int32,Int64,Float64} ? v :
                bytes && eltype(v) <: UInt8 ? v :
                eltype(v) <: Integer ? Int64.(v) :
                throw(GamutError("E18", "$key: model data holds Bool, Int32, Int64 and Float64 arrays"))
            buf = c_order(a)
            shape = Int64[size(a)...]
            GC.@preserve buf begin
                @mes gamut_tree_set_array (Ptr{Cvoid}, Cstring, Cint, Ptr{Cvoid}, Int64, Cint, Ptr{Int64}) t cs(key) DTYPE[eltype(buf)] pointer(buf) length(buf) ndims(a) shape
            end
        else
            throw(GamutError("E18", "$key: $(typeof(v)) is not model data"))
        end
    end
end

function from_tree(t, prefix="")
    out = Dict{String,Any}()
    keys = Ref{Ptr{Cvoid}}(C_NULL)
    @mes gamut_tree_keys (Ptr{Cvoid}, Cstring, Ref{Ptr{Cvoid}}) t cs(prefix) keys
    for k in take_strings(keys[])
        key = isempty(prefix) ? k : "$prefix/$k"
        kind = Ref{Cint}(0)
        @mes gamut_tree_kind (Ptr{Cvoid}, Cstring, Ref{Cint}) t cs(key) kind
        if kind[] == 0
            out[k] = nothing
        elseif kind[] in (1, 2, 3)
            i, f = Ref{Int64}(0), Ref{Cdouble}(0)
            @mes gamut_tree_scalar (Ptr{Cvoid}, Cstring, Ref{Int64}, Ref{Cdouble}) t cs(key) i f
            out[k] = kind[] == 1 ? i[] != 0 : kind[] == 2 ? i[] : f[]
        elseif kind[] in (4, 6)
            s = Ref{Ptr{Cvoid}}(C_NULL)
            @mes gamut_tree_strings (Ptr{Cvoid}, Cstring, Ref{Ptr{Cvoid}}) t cs(key) s
            v = take_strings(s[])
            out[k] = kind[] == 4 ? v[1] : v
        elseif kind[] == 7
            out[k] = from_tree(t, key)
        else
            dtype, rank = Ref{Cint}(0), Ref{Cint}(0)
            shape = zeros(Int64, 32)
            @mes gamut_tree_array_info (Ptr{Cvoid}, Cstring, Ref{Cint}, Ref{Cint}, Ptr{Int64}, Cint) t cs(key) dtype rank shape length(shape)
            # uint8 is raw bytes, which only a gamut/2 contract's numbers hold.
            T = Dict(1 => UInt8, 2 => Int8, 3 => Int32, 4 => Int64, 6 => Float64)[dtype[]]
            dims = shape[1:rank[]]
            buf = Vector{T}(undef, prod(dims; init=1))
            @mes gamut_tree_array (Ptr{Cvoid}, Cstring, Ptr{Cvoid}, Int64) t cs(key) pointer(buf) sizeof(buf)
            a = from_c_order(buf, dims)
            out[k] = T == Int8 ? Bool.(a) : a
        end
    end
    return out
end

"""The type name the application stores in a model file."""
function model_type end

"""
The model state as a Dict of numbers, text, Bools, arrays and Dicts (spec
section 12). A file writes a Dict's keys in alphabetical order (`layer10`
before `layer2`): give an order that matters as a list of the names.
"""
function save end

"""
    call(model, inputs, wanted)

The model's answers, computed by the application's software for its type.
`inputs` maps each input the model reads to its values, rows first (rows ×
length for an array). A label comes as its codes, counted from 0 in the
order of its categories in the model file, never as names. `wanted` lists `(output, "values")`, `(output, "std")`,
`(output, "quantile", q)` or `(output, "derivative", name)`. Returns a Dict
from each output to a Dict of "values", "std", "quantiles" (a Dict from q)
or "derivatives" (a Dict from name), as wanted: a value per row for a
scalar, rows × sites for a field, rows × nodes × axes for coordinates or
a scalar's derivative with respect to them.
"""
function call end

"""    add_model!(model_file, id, model, inputs; repr="")    a model and the inputs it reads."""
function add_model!(s::Study, id, model, inputs; repr="")
    type = model_type(model)
    t = to_tree(save(model))
    try
        strs, ptrs = cstrings(inputs)
        GC.@preserve strs begin
            @alone s @mes gamut_add_model (Ptr{Cvoid}, Cstring, Cstring, Ptr{Ptr{UInt8}}, Int64, Ptr{Cvoid}, Cstring) handle(s) cs(id) cs(type) ptrs length(ptrs) t cs(repr)
        end
    finally
        ccall(sym(:gamut_tree_free), Cvoid, (Ptr{Cvoid},), t)
    end
end

# The model types this process evaluates: type name -> loader. Empty until
# the application registers one.
const LOADERS = Dict{String,Any}()
const LOADERS_LOCK = ReentrantLock()

"""
    GamutFile.register_model_type(name, loader)

Supplies the software of the model type `name` to `evaluate` in this
process: `loader(numbers)` makes a model from the numbers a file stores (as
`model_numbers` gives them), and the application defines `call` for it (and
`model_type` and `save` to write one with `add_model!`). Registering a name
again replaces its loader. Opening a file never calls a loader; a model of
a type not registered is refused when it is evaluated.
"""
function register_model_type(name, loader)
    name isa AbstractString && !isempty(name) ||
        throw(GamutError("", "a model type's name is nonempty text, not $(repr(name))"))
    t = cs(name)
    applicable(loader, Dict{String,Any}()) ||
        throw(GamutError("", "the loader of $(repr(t)) is a function of the model's numbers"))
    lock(LOADERS_LOCK) do
        LOADERS[t] = loader
    end
    return nothing
end

"""
    GamutFile.evaluate(model_path, inputs; path=nothing, coordinates=nothing)

Evaluates a model file on a table of inputs (spec section 7.4) and returns
the resulting data file open to read. `inputs` maps each parameter to
values, each array to rows × length and each label to names from the model
file's table, all for the same rows. Without `path` the file is temporary, removed on close.
"""
function evaluate(model_path::AbstractString, inputs; path=nothing, coordinates=nothing)
    open(model_path) do m
        params, labels, arrays = names(m, "parameters"), names(m, "labels"), names(m, "arrays")
        given = columns_of(inputs)
        # The rows: a parameter's or label's length, else an array's; a vector
        # may be one row of an array, so it counts only when nothing else tells.
        rows_of((name, v)) = v isa AbstractArray && ndims(v) > 1 ? (2, size(v, 1)) : (name in arrays ? 1 : 3, length(v))
        n = isempty(given) ? (coordinates === nothing ? 0 : size(coordinates, 1)) :
                             last(maximum(rows_of, given))
        out_path = path === nothing ? tempname() * ".gamut" : String(path)
        # The core checks the inputs and writes the answer; this layer
        # converts values and calls the registered types. A core without
        # either end of the exchange is refused before the answer file exists.
        sym(:gamut_evaluation_begin_external)
        sym(:gamut_evaluation_answer_array)
        ev = Ref{Ptr{Cvoid}}(C_NULL)
        @mes gamut_evaluation_begin_external (Ptr{Cvoid}, Int64, Cstring, Ref{Ptr{Cvoid}}) handle(m) n cs(out_path) ev
        try
            for (name, v) in given
                if name in labels
                    strs, ptrs = cstrings(label_names(v, name))
                    GC.@preserve strs @mes gamut_evaluation_names (Ptr{Cvoid}, Cstring, Ptr{Ptr{UInt8}}, Int64) ev[] cs(name) ptrs length(ptrs)
                elseif name in arrays
                    int64 = get(attributes(m, name), "dtype", "") == "int64"
                    flat = c_order(one_row_each(v, name))
                    col = int64 ? int64_exactly(flat, name) : Vector{Float64}(float64_exactly(flat, name))
                    rows = ndims(v) > 1 ? size(v, 1) : 0
                    @mes gamut_evaluation_array (Ptr{Cvoid}, Cstring, Cint, Ptr{Cvoid}, Int64, Int64) ev[] cs(name) (int64 ? 4 : 6) col rows length(col)
                elseif !(name in params)    # the core refuses the name (E2) before its values
                    @mes gamut_evaluation_values (Ptr{Cvoid}, Cstring, Cint, Ptr{Cvoid}, Int64) ev[] cs(name) 6 C_NULL 0
                else
                    int64 = get(attributes(m, name), "dtype", "") == "int64"
                    col = int64 ? int64_exactly(vec(v), name) : Vector{Float64}(float64_exactly(vec(v), name))
                    @mes gamut_evaluation_values (Ptr{Cvoid}, Cstring, Cint, Ptr{Cvoid}, Int64) ev[] cs(name) (int64 ? 4 : 6) col length(col)
                end
            end
            if coordinates !== nothing
                points = float64_exactly(coordinates, "coordinates")
                pts, shape = c_order(points), Int64[size(points)...]
                @mes gamut_evaluation_coordinates_array (Ptr{Cvoid}, Cint, Ptr{Cvoid}, Int64, Cint, Ptr{Int64}) ev[] 6 pts length(pts) length(shape) shape
            end
            w, ids = Ref{Ptr{Cvoid}}(C_NULL), Ref{Ptr{Cvoid}}(C_NULL)
            @mes gamut_evaluation_ready (Ptr{Cvoid}, Ref{Ptr{Cvoid}}, Ref{Ptr{Cvoid}}) ev[] w ids
            found, models = take_strings(w[]), take_strings(ids[])
            # Resolve every type before loading any model.
            registered = [registered_model(m, id) for id in models]
            for finding in found
                @warn finding
            end
            for (id, loader, reads) in registered
                run_model(m, ev[], id, loader, reads)
            end
            @mes gamut_evaluation_finish (Ptr{Cvoid},) ev[]
        finally
            ccall(sym(:gamut_evaluation_free), Cvoid, (Ptr{Cvoid},), ev[])
        end
        r = open(out_path)
        r.remove_on_close = path === nothing
        return r
    end
end

# An input as a model reads it, from the evaluation.
function evaluation_input(ev::Ptr{Cvoid}, name)
    code, rank, shape = Ref{Cint}(0), Ref{Cint}(0), zeros(Int64, 3)
    @mes gamut_evaluation_input_info (Ptr{Cvoid}, Cstring, Ref{Cint}, Ref{Cint}, Ptr{Int64}, Cint) ev cs(name) code rank shape 3
    dims = shape[1:rank[]]
    buf = Vector{code[] == 4 ? Int64 : Float64}(undef, prod(dims))
    @mes gamut_evaluation_input (Ptr{Cvoid}, Cstring, Ptr{Cvoid}, Int64) ev cs(name) buf sizeof(buf)
    return from_c_order(buf, dims)
end

function registered_model(m::Study, id)
    d = declared(m, "models/$id")
    loader = lock(() -> get(LOADERS, d["type"], nothing), LOADERS_LOCK)
    loader === nothing && throw(GamutError("", "the model $id is of type $(repr(d["type"])), " *
                                                "whose software is not registered here " *
                                                "(GamutFile.register_model_type)"))
    return (id, loader, split(d["inputs"]))
end

function run_model(m::Study, ev::Ptr{Cvoid}, id, loader, reads)
    model = loader(model_numbers(m, id))
    o, k, y = Ref{Ptr{Cvoid}}(C_NULL), Ref{Ptr{Cvoid}}(C_NULL), Ref{Ptr{Cvoid}}(C_NULL)
    @mes gamut_evaluation_requests (Ptr{Cvoid}, Cstring, Ref{Ptr{Cvoid}}, Ref{Ptr{Cvoid}}, Ref{Ptr{Cvoid}}) ev cs(id) o k y
    outputs, kinds, keys_ = take_strings(o[]), take_strings(k[]), take_strings(y[])
    wanted = Any[kind == "quantile" ? (out, kind, parse(Float64, key)) :
                 kind == "derivative" ? (out, kind, key) : (out, kind)
                 for (out, kind, key) in zip(outputs, kinds, keys_)]
    got = call(model, Dict(String(r) => evaluation_input(ev, r) for r in reads), wanted)
    for ((out, kind, key), ask) in zip(zip(outputs, kinds, keys_), wanted)
        record = get(got, out, nothing)
        record === nothing && throw(GamutError("", "the model $id gave no output $out"))
        v = kind == "values" ? get(record, "values", nothing) :
            kind == "std" ? get(record, "std", nothing) :
            kind == "quantile" ? get(get(record, "quantiles", Dict()), ask[3], nothing) :
            get(get(record, "derivatives", Dict()), key, nothing)
        v === nothing && throw(GamutError("", "the model $id gave no $kind for $out"))
        flat = numbers(c_order(v), out)      # as given: the core converts it as written values
        shape = Int64[size(v)...]
        GC.@preserve flat shape @mes gamut_evaluation_answer_array (Ptr{Cvoid}, Cstring, Cstring, Cstring, Cstring, Cint, Ptr{Cvoid}, Int64, Cint, Ptr{Int64}) ev cs(id) cs(out) cs(kind) cs(key) DTYPE[eltype(flat)] pointer(flat) length(flat) length(shape) pointer(shape)
    end
end

# The gamut/2 exchange; loading it calls nothing in the core.
include("Exchange.jl")
include("Shared.jl")

end # module
