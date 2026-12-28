function s = spec(value, name, kind)
%SPEC A declaration of NAME, a parameter, array, label, mesh label, scalar, field
%   or the coordinates, as a struct. One text is its units, or the role of a
%   label, or where a mesh label is. A field that the kind does not know has no
%   effect, which is said; units left out are the core's to refuse.
result = {'of', 'statistic', 'q', 'method', 'withRespectTo', 'axis', 'vector', 'precision', 'roundBits', ...
    'model', 'output'};
switch kind
    case 'parameter', words = {'units', 'role', 'lower', 'upper', 'dtype', 'runGroup'};
    case 'array', words = {'units', 'role', 'length', 'lower', 'upper', 'dtype'};
    case 'label', words = {'role', 'categories'};
    case 'mesh label', words = {'at', 'categories'};
    case 'scalar', words = [{'units'}, result];
    case 'field', words = [{'units', 'at'}, result];
    case 'coordinates', words = {'units', 'axes', 'precision', 'model', 'output'};
end
if ischar(value) || isstring(value)
    s = struct(words{1}, char(value));
elseif isstruct(value)
    gamut.internal.oneStruct(value, name);
    s = value;
elseif isnumeric(value) && isempty(value)
    s = struct();
elseif strcmp(words{1}, 'units')
    error('gamut:usage', '%s: a %s is given by its units, or as a struct, not as a %s', name, kind, class(value));
else
    gamut.internal.noEffect('%s: a %s is given by its "%s", or as a struct; a %s has no effect', name, kind, words{1}, ...
        class(value));
    s = struct();
end
spelled = {'run_group', 'runGroup'; 'round_bits', 'roundBits'; 'with_respect_to', 'withRespectTo'};
meant = {'dtype', 'precision'; 'precision', 'dtype'};
for given = reshape(fieldnames(s), 1, [])
    if any(strcmp(given{1}, words)), continue; end
    k = find(strcmp(given{1}, spelled(:, 1)), 1);
    if ~isempty(k), error('gamut:usage', '%s is spelled %s in MATLAB', spelled{k, :}); end
    k = find(strcmp(given{1}, meant(:, 1)) & ismember(meant(:, 2), words), 1);
    if ~isempty(k)
        gamut.internal.noEffect('%s: a %s has no "%s", so it has no effect; its type is its "%s"', name, kind, meant{k, :});
    else
        gamut.internal.noEffect('%s: a %s has no "%s", so it has no effect; it has %s', name, kind, given{1}, ...
            strjoin(words, ', '));
    end
end
if strcmp(words{1}, 'units') && ~isfield(s, 'units'), s.units = ''; end
end
