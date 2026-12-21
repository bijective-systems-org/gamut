function c = openContract(path)
%OPENCONTRACT A model contract file, checked against gamut/2. Opening it
%   runs nothing.
c = gamutexchange.Contract(gamutexchange_mex('open_contract', path));
end
