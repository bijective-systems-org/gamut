function s = newStudy(path, varargin)
%NEWSTUDY An empty study to build: no rows, supports, quantities or metadata.
%   newStudy(path) builds it straight into that new file, for a study larger
%   than memory: values go to the disk as they are given, and its method
%   create, with the same path, finishes and publishes it. The options
%   'compression' and 'shuffle' are those of create.
if nargin < 1, path = []; end
s = gamutexchange.Study(gamutexchange_mex('new_study', path, struct(varargin{:})));
end
