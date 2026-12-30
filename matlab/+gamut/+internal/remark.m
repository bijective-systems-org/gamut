function remark(path, text)
%REMARK Shows what a call remarks on although it succeeded.
if isempty(text), return; end
% Also where the caller has warnings raised as errors: what the call did is done, and one that is
% told that it failed would do it again.
before = warning('query', 'gamut:remark');
if strcmp(before.state, 'error')
    warning('on', 'gamut:remark');
    back = onCleanup(@() warning(before)); %#ok<NASGU>
end
warning('gamut:remark', '%s: %s', path, text);
end
