function o = options(given, known, call)
%OPTIONS The name-value pairs of a call as a struct that has only those given,
%   each once. A name that is none of known is refused, never ignored.
o = struct();
for k = 1:2:numel(given)
    name = given{k};
    if ~(ischar(name) || isstring(name)) || ~isscalar(string(name))
        error('gamut:usage', '%s: settings are given by name, as %s=..., not a %s', call, known{1}, class(name));
    end
    at = find(strcmpi(name, known), 1);
    if isempty(at)
        error('gamut:usage', '%s has no setting "%s"; it has %s', call, name, strjoin(known, ', '));
    elseif k == numel(given)
        error('gamut:usage', '%s: %s has no value', call, known{at});
    elseif isfield(o, known{at})
        error('gamut:usage', '%s: %s is given twice', call, known{at});
    end
    o.(known{at}) = given{k + 1};
end
end
