function c = openContract(path)
%OPENCONTRACT A model contract file, checked against the draft. Opening it
%   runs nothing.
c = gamutexchange.Contract(gamutexchange_mex('open_contract', path));
end
