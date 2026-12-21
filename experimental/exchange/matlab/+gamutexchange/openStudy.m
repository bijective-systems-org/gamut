function s = openStudy(path)
%OPENSTUDY A study or prediction file, read whole and checked against the
%   draft, as a study the builders refuse.
s = gamutexchange.Study(gamutexchange_mex('open_study', path));
end
