function s = spec(value)
%SPEC A declaration given as text (its units) or as a struct. A field
%   spelled as Python spells it would be ignored, so it is refused.
if ischar(value) || isstring(value)
    s = struct('units', char(value));
else
    s = value;
end
spelled = {'run_group', 'runGroup'; 'round_bits', 'roundBits'; 'with_respect_to', 'withRespectTo'};
for k = 1:size(spelled, 1)
    if isfield(s, spelled{k, 1})
        error('gamut:usage', '%s is spelled %s in MATLAB', spelled{k, :});
    end
end
end
