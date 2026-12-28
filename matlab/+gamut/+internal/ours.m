function err = ours(err, package)
%OURS An error of the other package as one of this one, with its rule: the same call
%   raises the same error for a study of either format.
err = MException(regexprep(err.identifier, '^gamut(exchange)?:', [package ':']), '%s', err.message);
end
