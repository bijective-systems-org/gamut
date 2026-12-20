function [v, present] = field(s, name, default)
%FIELD s.(name) when present, else default. The second result reports presence.
present = isstruct(s) && isfield(s, name);
if present
    v = s.(name);
else
    v = default;
end
end
