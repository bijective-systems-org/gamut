function declare(h, o)
%DECLARE Declarations shared by gamut.create and gamut.createModel.
for group = {'labels', 'parameters', 'arrays', 'meshLabels', 'scalars', 'fields', 'constants', 'precision'}
    if isfield(o, group{1}), gamut.internal.oneStruct(o.(group{1}), group{1}); end
end
if ~isstruct(o.precision) && ~isempty(o.precision)     % read by name, so it would be ignored
    error('gamut:usage', ['precision is a struct that gives a name its precision, struct(''cl'', ''single''), ' ...
        'not a %s'], class(o.precision));
end
for name = reshape(fieldnames(o.precision), 1, [])      % one that is not declared has none to give
    known = isfield(o.parameters, name{1}) || isfield(o.scalars, name{1}) || isfield(o.fields, name{1}) || ...
        (isfield(o, 'arrays') && isfield(o.arrays, name{1})) || (strcmp(name{1}, 'coordinates') && ~isempty(o.coordinates));
    if ~known, gamut.internal.noEffect('precision names %s, which is not declared, so it has no effect', name{1}); end
end
if isfield(o, 'compression') && ~(islogical(o.compression) && isscalar(o.compression) && o.compression)
    level = o.compression;
    if ~(islogical(level) || isnumeric(level)) || ~isscalar(level) || ~any(level == 0:9)
        error('gamut:usage', 'compression is true, false or a level from 0 to 9');
    end
    gamut_mex('set_compression', h, double(level), double(level > 0));
end
attrs = {'title', 'license', 'references', 'source', 'portionMarking'};
names = {'title', 'license', 'references', 'source', 'portion_marking'};
for k = 1:numel(attrs)
    if isfield(o, attrs{k}) && ~isempty(o.(attrs{k}))
        gamut_mex('set_attribute', h, names{k}, o.(attrs{k}));
    end
end
if isfield(o, 'trainedOn') && ~isempty(o.trainedOn)
    gamut_mex('set_attribute', h, 'trained_on', strjoin(gamut.internal.textCells(o.trainedOn), ' '));
end
names = fieldnames(o.labels);
for k = 1:numel(names)
    v = gamut.internal.spec(o.labels.(names{k}), names{k}, 'label');
    gamut_mex('declare_label', h, names{k}, gamut.internal.field(v, 'role', 'categorical'), ...
        gamut.internal.field(v, 'categories', {}));
end
names = fieldnames(o.parameters);
for k = 1:numel(names)
    v = gamut.internal.spec(o.parameters.(names{k}), names{k}, 'parameter');
    has = isfield(v, 'lower') || isfield(v, 'upper');
    gamut_mex('declare_parameter', h, names{k}, gamut.internal.field(v, 'role', 'design'), ...
        v.units, precision(o, names{k}, v, 'dtype'), double(has), ...
        gamut.internal.field(v, 'lower', NaN), gamut.internal.field(v, 'upper', NaN), ...
        gamut.internal.field(v, 'runGroup', ''));
end
if isfield(o, 'arrays')
    names = fieldnames(o.arrays);
    for k = 1:numel(names)
        v = gamut.internal.spec(o.arrays.(names{k}), names{k}, 'array');
        has = isfield(v, 'lower') || isfield(v, 'upper');
        gamut_mex('declare_array', h, names{k}, gamut.internal.field(v, 'role', 'design'), ...
            v.units, gamut.internal.field(v, 'length', 0), ...
            precision(o, names{k}, v, 'dtype'), double(has), ...
            gamut.internal.field(v, 'lower', NaN), gamut.internal.field(v, 'upper', NaN));
    end
end
if ~isempty(o.coordinates)
    c = gamut.internal.spec(o.coordinates, 'coordinates', 'coordinates');
    gamut_mex('declare_coordinates', h, c.units, precision(o, 'coordinates', c, 'precision'), ...
        gamut.internal.field(c, 'axes', 3), gamut.internal.field(c, 'model', ''), ...
        gamut.internal.field(c, 'output', ''));
end
names = fieldnames(o.meshLabels);
for k = 1:numel(names)
    v = gamut.internal.spec(o.meshLabels.(names{k}), names{k}, 'mesh label');
    gamut_mex('declare_mesh_label', h, names{k}, gamut.internal.field(v, 'at', 'cell'), ...
        gamut.internal.field(v, 'categories', {}));
end
groups = {'scalars', 'scalar'; 'fields', 'field'};
for g = 1:2
    names = fieldnames(o.(groups{g, 1}));
    for k = 1:numel(names)
        v = gamut.internal.spec(o.(groups{g, 1}).(names{k}), names{k}, groups{g, 2});
        if g == 1, where = 'scalar'; else, where = gamut.internal.field(v, 'at', 'node'); end
        q = gamut.internal.field(v, 'q', []);
        hasQ = ~isempty(q);
        if ~hasQ, q = 0; end
        gamut_mex('declare_result', h, names{k}, where, v.units, precision(o, names{k}, v, 'precision'), ...
            gamut.internal.field(v, 'of', ''), gamut.internal.field(v, 'statistic', ''), ...
            double(hasQ), double(q), gamut.internal.field(v, 'method', ''), ...
            gamut.internal.field(v, 'withRespectTo', ''), gamut.internal.field(v, 'axis', ''), ...
            gamut.internal.field(v, 'vector', ''), gamut.internal.field(v, 'roundBits', -1), ...
            gamut.internal.field(v, 'model', ''), gamut.internal.field(v, 'output', ''));
    end
end
if isfield(o, 'generalisationGroup') && ~isempty(o.generalisationGroup)
    gamut_mex('set_generalisation_group', h, o.generalisationGroup);
end
names = fieldnames(o.constants);
for k = 1:numel(names)
    c = o.constants.(names{k});
    if ~iscell(c) || numel(c) ~= 2
        error('gamut:usage', ['%s: a constant is its value and its units, {12.5, ''m2''}, which struct() ' ...
            'takes in double braces, struct(''%s'', {{12.5, ''m2''}})'], names{k}, names{k});
    end
    gamut_mex('set_constant', h, names{k}, c{2}, c{1});
end
end

function code = precision(o, name, v, key)
% The 'precision' option's entry for a name, else the declaration's own.
code = gamut.internal.dtype(gamut.internal.field(o.precision, name, gamut.internal.field(v, key, '')));
end
