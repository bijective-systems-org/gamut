function oneStruct(s, what, advice)
%ONESTRUCT Refuses a struct array where one struct is meant: s.(name) on an
%   array reads its first element alone, and the others would be lost.
%   struct([]), empty and without fields, says that nothing is given.
if isstruct(s) && ~isscalar(s) && ~(isempty(s) && isempty(fieldnames(s)))
    if nargin < 3, advice = ''; end
    error('gamut:usage', ['%s: a %d x %d struct array was given where one struct is needed. %sIn ' ...
        'struct(), write a cell array in double braces, struct(''g'', {{''a'', ''b''}}): in single ' ...
        'braces it makes one struct per cell'], what, size(s, 1), size(s, 2), advice);
end
end
