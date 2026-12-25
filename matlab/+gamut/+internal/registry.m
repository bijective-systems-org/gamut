function out = registry(type, className)
%REGISTRY Model types registered in this MATLAB session: type -> class name.
%   Empty until gamut.registerModelType adds one; an empty className
%   removes the type.
mlock      % a persistent variable outlives clear all only in a locked function
persistent map
if ~isa(map, 'containers.Map')
    map = containers.Map('KeyType', 'char', 'ValueType', 'char');
end
if nargin == 2
    if isempty(className)
        if isKey(map, type), remove(map, type); end
    else
        map(type) = className;
    end
end
if nargin >= 1 && isKey(map, type)
    out = map(type);
else
    out = '';
end
end
