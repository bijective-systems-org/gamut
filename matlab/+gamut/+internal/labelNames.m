function v = labelNames(v, name)
%LABELNAMES A label's names, one per run, as a cell array of char. cellstr
%   gives a missing string or an undefined categorical a text of its own,
%   which would then be a category, so one is refused.
if (isstring(v) || iscategorical(v)) && any(ismissing(v(:)))
    error('gamut:E5', '%s: a label is never missing; name it, or leave the run out', name);
end
v = gamut.internal.textCells(v);
if ~iscellstr(v) %#ok<ISCLSTR>
    error('gamut:usage', ['%s: a cell array holds a label''s names, all of them text; give an ' ...
        'array''s values as a numeric matrix, runs x length'], name);
end
end
