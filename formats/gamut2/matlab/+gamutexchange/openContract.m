function c = openContract(path, varargin)
%OPENCONTRACT A model contract file, checked against gamut/2. Opening it
%   runs nothing. 'memory' is as for openStudy.
gamut_mex('notices');   % a marking is shown through this gateway
c = gamutexchange.Contract(gamutexchange_mex('open_contract', path, struct(varargin{:})));
gamut_mex('notices');
end
