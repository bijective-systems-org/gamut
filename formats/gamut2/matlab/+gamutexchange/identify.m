function reader = identify(path)
%IDENTIFY The reader a file declares, from its root alone: 'study'
%   (gamutexchange.openStudy), 'contract' (gamutexchange.openContract), or
%   'v1_data' or 'v1_model' (gamut.open, for gamut/1), or 'unknown'. Nothing
%   else is checked: open the file before using it.
reader = gamutexchange_mex('identify', path);
end
