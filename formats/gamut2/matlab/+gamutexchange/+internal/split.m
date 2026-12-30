function [own, rest] = split(given, names)
%SPLIT Name-value pairs as two scalar structs: those in names, and the rest.
own = struct();
rest = struct();
for k = 1:2:numel(given)
    name = char(given{k});
    if k == numel(given)
        error('gamutexchange:usage', '%s has no value', name);
    elseif any(strcmp(name, names))
        own.(name) = given{k + 1};
    else
        rest.(name) = given{k + 1};
    end
end
end
