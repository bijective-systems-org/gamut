function v = labelNames(v, name)
%LABELNAMES A label's names, one per run, as a cell array of text. cellstr
%   gives a missing string or an undefined categorical a text of its own,
%   which would then be a category, so one is refused.
if (isstring(v) || iscategorical(v)) && any(ismissing(v(:)))
    error('gamut:E5', '%s: a label is never missing; name it, or leave the run out', name);
end
v = cellstr(v);
end
