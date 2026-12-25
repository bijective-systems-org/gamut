function v = textCells(v)
%TEXTCELLS Text in any form as a cell array of char: cellstr, which also
%   takes the strings of a cell array, {"a"; "b"}. A cell that holds no text
%   stays as it is, for the caller to refuse.
if ~iscell(v)
    v = cellstr(v);
elseif ~iscellstr(v) %#ok<ISCLSTR>
    for k = 1:numel(v)
        if isstring(v{k}) && isscalar(v{k}) && ~ismissing(v{k}), v{k} = char(v{k}); end
    end
end
end
