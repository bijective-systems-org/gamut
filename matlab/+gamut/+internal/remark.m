function remark(path, text)
%REMARK Shows what a call remarks on although it succeeded.
if ~isempty(text), warning('gamut:remark', '%s: %s', path, text); end
end
