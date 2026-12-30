function s = openStudy(path, varargin)
%OPENSTUDY A study or prediction file as a study the builders refuse.
%   openStudy(path) leaves the values in the file, open until the study is
%   released, and checks each before it is returned; the study's method
%   validate checks the rest. openStudy(path, 'check', 'all') checks the
%   whole file first and reads it into memory. For a marked file, 'memory'
%   sets the core's budget for values in bytes. The default is half
%   the computer's memory or 3 GiB, whichever is greater. Output arrays
%   are outside this budget.
gamut_mex('notices');   % a marking is shown through this gateway
s = gamutexchange.Study(gamutexchange_mex('open_study', path, struct(varargin{:})));
gamut_mex('notices');
end
