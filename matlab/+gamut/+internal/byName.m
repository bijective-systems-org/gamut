function [names, values] = byName(given, what)
%BYNAME Names and what belongs to each, as two cell columns, from one struct, or
%   from a containers.Map for names that no field can have. [] is none.
if isa(given, 'containers.Map')
    names = reshape(keys(given), [], 1);
    values = reshape(given.values(), [], 1);
elseif isnumeric(given) && isempty(given)
    names = cell(0, 1);
    values = names;
elseif isstruct(given)
    gamut.internal.oneStruct(given, what);
    names = fieldnames(given);
    values = cell(size(names));
    for k = 1:numel(names)
        values{k} = given.(names{k});
    end
else
    error('gamut:usage', '%s: give one struct with a field for each name, not a %s', what, class(given));
end
end
