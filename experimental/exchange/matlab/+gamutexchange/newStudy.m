function s = newStudy()
%NEWSTUDY An empty study to build: no rows, supports, quantities or metadata.
s = gamutexchange.Study(gamutexchange_mex('new_study'));
end
