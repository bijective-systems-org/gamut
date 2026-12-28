classdef Runs < handle
%RUNS Runs collected in memory and written as one gamut/2 study. Make one with
%   gamutexchange.newRuns.
    properties (SetAccess = private)
        Inputs
        Results
        Supports
        Rows = {}
        FirstRow
    end

    methods
        function r = Runs(varargin)
            p = inputParser;
            p.addParameter('inputs', []);
            p.addParameter('results', []);
            p.addParameter('supports', struct());
            p.addParameter('firstRow', 0);
            p.parse(varargin{:});
            r.FirstRow = p.Results.firstRow;
            if ~isscalar(r.FirstRow), refuse('firstRow is one row ID'); end
            r.FirstRow = int64(whole('firstRow', r.FirstRow));
            for part = {'inputs', 'results', 'supports'}
                given = p.Results.(part{1});
                if ~isstruct(given) || ~isscalar(given)
                    refuse('%s: give one struct with a field for each name', part{1});
                end
            end
            r.Supports = p.Results.supports;
            for f = fieldnames(r.Supports).'
                what = ['support ' f{1}];
                d = parts(what, r.Supports.(f{1}), {'units', 'points'}, {'cells'});
                if ~ismatrix(d.points), refuse('%s: points are sites x dimensions', what); end
                d.points = double(numbers([what ' points'], d.points));
                if ~isfield(d, 'cells') || isempty(d.cells)
                    d.cells = {};
                elseif ~iscell(d.cells) || numel(d.cells) ~= 3
                    refuse('%s: cells are {types, offsets, connectivity}', what);
                elseif ~all(cellfun(@(v) isvector(v) || isempty(v), d.cells))
                    refuse(['%s: types, offsets and connectivity are vectors. For a table with one cell per ' ...
                        'row, give reshape(table.'', 1, []) as the connectivity'], what);
                else
                    d.cells = cellfun(@(v) int64(whole([what ' cells'], v)), d.cells, 'UniformOutput', false);
                    if any(d.cells{1} < 0 | d.cells{1} > 255)
                        refuse('%s: a cell type is a VTK type from 0 to 255', what);
                    end
                end
                r.Supports.(f{1}) = d;
            end
            r.Inputs = p.Results.inputs;
            for f = fieldnames(r.Inputs).'
                what = ['input ' f{1}];
                d = parts(what, r.Inputs.(f{1}), {'units'}, {'role', 'lower', 'upper', 'dtype'});
                checkType(what, d);
                if ~isfield(d, 'role'), d.role = 'design'; end
                if ~istext(d.role), refuse('%s: the role is ''design'', ''condition'' or ''time''', what); end
                if isfield(d, 'lower') ~= isfield(d, 'upper')
                    refuse('%s: give both lower and upper, or neither', what);
                end
                if isfield(d, 'lower')
                    if ~isscalar(d.lower) || ~isscalar(d.upper)
                        refuse('%s: lower and upper are one number each', what);
                    end
                    d.bounds = [double(numbers([what ' lower'], d.lower)), double(numbers([what ' upper'], d.upper))];
                else
                    d.bounds = [];
                end
                d.length = [];
                r.Inputs.(f{1}) = d;
            end
            r.Results = p.Results.results;
            for f = fieldnames(r.Results).'
                what = ['result ' f{1}];
                if isfield(r.Inputs, f{1}), refuse('%s is both an input and a result', f{1}); end
                d = parts(what, r.Results.(f{1}), {'units'}, {'support', 'at', 'dtype'});
                checkType(what, d);
                d.length = [];
                if ~isfield(d, 'support')
                    if isfield(d, 'at'), refuse('%s: at needs a support', what); end
                    d.at = 'site';
                else
                    if ~istext(d.support) || ~isfield(r.Supports, d.support)
                        refuse('%s: its support is none of the supports', what);
                    end
                    if ~isfield(d, 'at'), d.at = 'site'; end
                    if ~istext(d.at) || ~any(strcmp(d.at, {'site', 'cell'}))
                        refuse('%s: at is ''site'' or ''cell''', what);
                    end
                    on = r.Supports.(d.support);
                    if strcmp(d.at, 'site')
                        d.length = size(on.points, 1);
                    elseif isempty(on.cells)
                        refuse('%s: %s has no cells', what, d.support);
                    else
                        d.length = numel(on.cells{1});
                    end
                end
                r.Results.(f{1}) = d;
            end
            s = r.study();   % the core decides the declarations now, before any run
            s.release();
        end

        function id = addRun(r, values)
            %ADDRUN Adds one run and returns its row ID, int64.
            %   values is a struct with every input and every result by name,
            %   in its units: a number, or for a result on a support a vector
            %   with one number per site or cell in order. For a result that a
            %   run does not have, give the reason instead: 'not observed',
            %   'failed', 'withheld' or 'unspecified'.
            if ~isstruct(values) || ~isscalar(values), refuse('a run is one struct of values'); end
            row = struct();
            for f = fieldnames(values).'
                if ~isfield(r.Inputs, f{1}) && ~isfield(r.Results, f{1})
                    refuse('%s is not declared as an input or a result', f{1});
                end
            end
            for f = [fieldnames(r.Inputs); fieldnames(r.Results)].'
                name = f{1};
                input = isfield(r.Inputs, name);
                if ~isfield(values, name)
                    if input, refuse('%s is missing. Every run has its inputs', name); end
                    refuse(['%s is missing. For a result that this run does not have, give the reason, ' ...
                        'such as ''failed'''], name);
                end
                v = values.(name);
                if istext(v)
                    if input, refuse('%s is an input, which is never missing', name); end
                    if isequal(r.Results.(name).length, 0)
                        refuse('%s has no %s on %s, so no reason can be stored', name, r.Results.(name).at, ...
                            r.Results.(name).support);
                    end
                    code = find(strcmp(v, reasons()));
                    if isempty(code)
                        refuse('%s: a missing result has one of the reasons %s, not ''%s''', name, ...
                            strjoin(reasons(), ', '), v);
                    end
                    row.(name) = struct('reason', uint8(code));
                    continue
                end
                if input, d = r.Inputs.(name); else, d = r.Results.(name); end
                if isempty(d.length)
                    if ~isscalar(v), refuse('%s: one number is needed, not an array', name); end
                elseif ~isvector(v) || numel(v) ~= d.length
                    if ~(d.length == 0 && isempty(v))
                        refuse('%s: a vector of %d numbers is needed, one per %s of %s', name, d.length, d.at, d.support);
                    end
                end
                v = numbers(name, v);
                if ~all(isfinite(v)), refuse('%s holds NaN or Inf. %s', name, giveReason()); end
                if isfield(d, 'dtype'), v = cast(v, char(d.dtype)); end
                if ~all(isfinite(v)), refuse('%s holds a number too large for single', name); end
                row.(name) = reshape(v, 1, []);
            end
            r.Rows{end + 1} = row;
            id = r.FirstRow + int64(numel(r.Rows) - 1);
        end

        function s = study(r)
            %STUDY The runs so far as a gamutexchange.Study that can still be
            %   built: add to it what newRuns does not cover, such as notes,
            %   constants, axes or a correspondence, then write it with its
            %   own create and release it.
            s = gamutexchange.newStudy();
            try
                n = numel(r.Rows);
                s.setRows(r.FirstRow + int64((0:n - 1).'));
                for f = fieldnames(r.Supports).'
                    d = r.Supports.(f{1});
                    s.addSupport(f{1}, d.units, int64((0:size(d.points, 1) - 1).'), d.points);
                    if ~isempty(d.cells)
                        s.setCells(f{1}, int64((0:numel(d.cells{1}) - 1).'), uint8(d.cells{1}(:)), ...
                            d.cells{2}(:), d.cells{3}(:));
                    end
                end
                for f = [fieldnames(r.Inputs); fieldnames(r.Results)].'
                    name = f{1};
                    input = isfield(r.Inputs, name);
                    if input, d = r.Inputs.(name); else, d = r.Results.(name); end
                    given = cellfun(@(row) row.(name), r.Rows, 'UniformOutput', false);
                    gone = cellfun(@isstruct, given);
                    width = 1;
                    if ~isempty(d.length), width = d.length; end
                    values = nan(n, width);
                    if isfield(d, 'dtype')
                        values = cast(values, char(d.dtype));
                    elseif ~all(gone) && all(cellfun(@(v) isa(v, 'single'), given(~gone)))
                        values = single(values);
                    end
                    codes = zeros(n, width, 'uint8');
                    for k = 1:n
                        if gone(k), codes(k, :) = given{k}.reason; else, values(k, :) = given{k}; end
                    end
                    more = {};
                    if any(codes(:)), more = {'reasons', codes}; end
                    if ~input && strcmp(d.at, 'cell')
                        s.addCellQuantity(name, d.units, values, d.support, more{:});
                    elseif ~input && isfield(d, 'support')
                        s.addTypedQuantity(name, d.units, values, 'support', d.support, more{:});
                    else
                        s.addTypedQuantity(name, d.units, values, more{:});
                    end
                    if input, s.declareInput(name, d.role, d.bounds); else, s.declareResult(name); end
                end
            catch e
                s.release();
                rethrow(e);
            end
        end

        function notice = create(r, path, varargin)
            %CREATE Writes every run so far to a new file, with the options of
            %   gamutexchange.Study's create, and returns its notice. Nothing is
            %   on the disk before this call.
            s = r.study();
            done = onCleanup(@() s.release());
            notice = s.create(path, varargin{:});
        end
    end
end

function refuse(message, varargin)
throwAsCaller(MException('gamutexchange:usage', message, varargin{:}));
end

function checkType(what, d)
if isfield(d, 'dtype') && ~(istext(d.dtype) && any(strcmp(d.dtype, {'single', 'double'})))
    refuse('%s: dtype is ''single'' or ''double''. addTypedQuantity stores int64', what);
end
end

function r = reasons()
r = {'not observed', 'failed', 'withheld', 'unspecified'};
end

function t = giveReason()
t = ['For a result that this run does not have, give the reason, such as ''failed''. For a field that ' ...
    'misses some values only, build the study with newStudy'];
end

function yes = istext(v)
yes = (ischar(v) && isrow(v)) || (isstring(v) && isscalar(v) && ~ismissing(v));
end

% The declaration of `what`: its units alone, or a struct with no field unknown.
function d = parts(what, given, required, optional)
if istext(given), given = struct('units', given); end
if ~isstruct(given) || ~isscalar(given), refuse('%s: give its units, or a struct with units', what); end
for f = fieldnames(given).'
    if ~any(strcmp(f{1}, [required optional]))
        refuse('%s: %s is none of %s', what, f{1}, strjoin([required optional], ', '));
    end
end
for f = required
    if ~isfield(given, f{1}), refuse('%s: %s is missing', what, f{1}); end
end
d = given;
end

% `v` as single if it is that, or as double without loss.
function v = numbers(what, v)
if ~isnumeric(v) || ~isreal(v) || issparse(v), refuse('%s: real numbers in a full array are needed, not %s', what, class(v)); end
if isinteger(v)
    if any(v(:) > 2^53 | v(:) < -2^53)
        refuse('%s: a whole number beyond 2^53 may not fit double. addTypedQuantity stores int64', what);
    end
    v = double(v);
end
end

function v = whole(what, v)
if ~isnumeric(v) || ~isreal(v) || any(v(:) ~= floor(v(:))), refuse('%s: whole numbers are needed', what); end
end
