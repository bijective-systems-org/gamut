function s = newStudy()
%NEWSTUDY An empty study to build: no rows, supports, quantities or metadata.
%   One larger than memory is written by column, from gamut.create with nRows.
s = gamutexchange.Study(gamutexchange_mex('new_study'));
end
