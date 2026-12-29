function codes = reasonCodes(words, what)
%REASONCODES Why each value is missing, given in words, as uint8 codes of the same size.
words = string(words);
if any(ismissing(words(:)))
    error('gamut:usage', '%s: a reason is a missing string; give "" where there is a value', what);
end
known = ["", "not observed", "failed", "withheld", "unspecified", "not applicable"];   % in the order of their codes, from 0
[found, code] = ismember(words, known);
if ~all(found(:))
    bad = words(~found);
    error('gamut:usage', '%s: the reason "%s" is none of "", "%s"', what, bad(1), join(known(2:end), '", "'));
end
codes = uint8(code - 1);
end
