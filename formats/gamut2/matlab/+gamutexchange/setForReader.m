function setForReader(version)
%SETFORREADER The version of gamut/2 this session writes from now on where a
%   call does not say: '3.1', or '3.0' for receivers that have Gamut 3.0.
gamutexchange_mex('set_for_reader', version);
end
