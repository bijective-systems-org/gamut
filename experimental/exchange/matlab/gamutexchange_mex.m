function varargout = gamutexchange_mex(varargin) %#ok<STOUT,INUSD>
%GAMUTEXCHANGE_MEX Stands in for the compiled gateway where there is none.
%   build_exchange compiles one against an installed core, and MATLAB runs
%   it in preference to this file, so this runs only before that.
error('gamutexchange:usage', ['there is no exchange gateway for this computer (%s); run ' ...
    'build_exchange in this folder with the install prefix of a core built with ' ...
    '-DGAMUT_EXPERIMENTAL_EXCHANGE=ON'], computer('arch'));
end
