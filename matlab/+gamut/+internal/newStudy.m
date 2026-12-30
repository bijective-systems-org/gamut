function s = newStudy(path, given)
%NEWSTUDY What gamut.create returns for inputs, results and meshes. The core
%   checks each declaration; this puts MATLAB's short forms into its words.
older = {'parameters', 'arrays', 'scalars', 'fields', 'mesh', 'per', 'coordinates', 'precision'};
% Axes, frames and meshes first: quantities name them.
units = @(name, given) entries(name, given, 'units');
kinds = {'axes', 'axis', @axis; 'frames', 'frame', @frame; 'meshes', 'mesh', units
         'labels', 'label', @(name, given) entries(name, given, 'role')
         'meshLabels', 'mesh_label', @(name, given) entries(name, given, 'at')
         'inputs', 'input', units; 'results', 'result', units; 'constants', 'constant', @constant};
texts = {'writer', 'title', 'license', 'references', 'source', 'portionMarking', 'generalisationGroup', ...
    'fileId', 'computedFromVersionId'};
for name = given(1:2:end)
    if any(strcmpi(name{1}, older))
        error('gamut:usage', ['%s belongs to the older way to declare a study, which has no format, inputs, results, ' ...
            'meshes, axes, frames, notes, nRows, rowIds or other setting of gamut/2; use one way for all of it'], name{1});
    end
end
o = gamut.internal.options(given, [{'format'}, kinds(:, 1).', {'notes', 'nRows', 'rowIds', 'compression', ...
    'revision', 'parentRevision', 'derivedFromVersionIds'}, texts], ...
    'gamut.create');
get = @(name) gamut.internal.field(o, name, []);
if isfield(o, 'format')
    format = o.format;
else
    format = gamut_mex('writer_default_format');
end
h = gamut_mex('writer_new', path, format);
try
    for name = texts
        value = get(name{1});
        if ~(isnumeric(value) && isempty(value)), gamut_mex('writer_set', h, name{1}, value); end
    end
    for name = {'revision', 'parentRevision'}
        n = get(name{1});
        if isempty(n), continue; end
        if ~isnumeric(n) || ~isscalar(n) || n ~= fix(n), error('gamut:usage', '%s is one whole number', name{1}); end
        gamut_mex('writer_set', h, name{1}, sprintf('%d', n));
    end
    if ~isempty(get('derivedFromVersionIds'))
        gamut_mex('writer_set', h, 'derivedFromVersionIds', strjoin(gamut.internal.textCells(get('derivedFromVersionIds')), '/'));
    end
    level = gamut.internal.field(o, 'compression', true);
    if islogical(level) && isscalar(level)
        if ~level, gamut_mex('writer_set', h, 'compression', '0'); end
    elseif isnumeric(level) && isscalar(level)
        gamut_mex('writer_set', h, 'compression', num2str(level));
    else
        error('gamut:usage', 'compression is true, false or a level from 0 to 9');
    end
    for k = 1:size(kinds, 1)
        [names, values] = gamut.internal.byName(get(kinds{k, 1}), kinds{k, 1});
        for i = 1:numel(names)
            gamut_mex('writer_declare', h, kinds{k, 2}, names{i}, kinds{k, 3}(names{i}, values{i}));
        end
    end
    [names, values] = gamut.internal.byName(get('notes'), 'notes');
    for i = 1:numel(names), gamut_mex('writer_note', h, names{i}, values{i}); end
    rows = get('nRows');
    if isfield(o, 'rowIds')
        if isempty(rows), rows = numel(o.rowIds); end
        ids = o.rowIds;
        if isempty(ids), ids = zeros(0, 1, 'int64'); end      % no rows, which [] would not say
        gamut_mex('writer_rows', h, rows, ids);
    elseif ~isempty(rows)
        gamut_mex('writer_rows', h, rows, []);
    end
    gamut_mex('writer_start', h);
    s = gamut.NewStudy(h, path, format, double(rows));
catch err
    gamut_mex('writer_stop', h);
    rethrow(err);
end
end

function d = entries(name, given, first)
% A struct, or one text, which is the word `first`: units, or the role of a label.
if ischar(given) || (isstring(given) && isscalar(given))
    d = struct(first, given);
elseif isstruct(given)
    gamut.internal.oneStruct(given, name);
    d = given;
else
    error('gamut:usage', '%s: give its %s, or a struct with %s', name, first, first);
end
end

function d = constant(name, given)
% {value, units}, or a struct with those.
if iscell(given) && numel(given) == 2
    d = struct('value', given{1}, 'units', given{2});
elseif isstruct(given)
    d = entries(name, given, 'units');
else
    error('gamut:usage', ['%s: a constant is its value and its units, {12.5, ''m2''}, which struct() takes in double ' ...
        'braces, struct(''%s'', {{12.5, ''m2''}})'], name, name);
end
if isa(gamut.internal.field(d, 'value', []), 'single') && ~isfield(d, 'dtype'), d.dtype = 'single'; end
end

function d = frame(name, given)
% Its description, or a struct.
if ischar(given) || (isstring(given) && isscalar(given))
    d = struct('description', given);
elseif isstruct(given)
    d = entries(name, given, 'parent');
else
    error('gamut:usage', '%s: give the description of the frame, or a struct, as struct(''parent'', ''body'', ''origin'', ''same'')', name);
end
end

function d = axis(name, given)
% Its length, {coordinates, units}, its labels, or a struct.
if isnumeric(given) && isscalar(given)
    d = struct('length', given);
elseif iscell(given) && numel(given) == 2 && isnumeric(given{1})
    d = struct('coordinates', given{1}, 'units', given{2});
elseif iscellstr(given) || isstring(given) %#ok<ISCLSTR>
    d = struct();
    d.labels = cellstr(given);
elseif isstruct(given)
    d = entries(name, given, 'units');
else
    error('gamut:usage', ['%s: an axis is its length, {coordinates, units}, or its labels as a string array; in ' ...
        'struct(), a cell array stands in double braces'], name);
end
end
