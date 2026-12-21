function build_exchange(prefix)
%BUILD_EXCHANGE Builds the MATLAB gateway to the opt-in exchange draft.
%   build_exchange(prefix)   % the directory given to cmake --install
%
%   The prefix holds a Gamut 3 core built with -DGAMUT_EXPERIMENTAL_EXCHANGE=ON
%   and installed with cmake --install build --prefix <prefix>. The gateway
%   compiles against its headers, gamut/exchange.hpp among them, and its
%   core library is copied beside the gateway, so this folder is all MATLAB
%   needs on its path. Nothing is installed into MATLAB. A core built with
%   GAMUT_STATIC_HDF5 carries its own HDF5 and never meets MATLAB's.
%   Needs a C++17 compiler that `mex -setup C++` accepts.
if nargin < 1 || isempty(prefix)
    error('gamutexchange:usage', 'give the install prefix: build_exchange(''/path/to/prefix'')');
end
prefix = char(prefix);
here = fileparts(mfilename('fullpath'));
include = fullfile(prefix, 'include');
if ~isfile(fullfile(include, 'gamut', 'exchange.hpp'))
    error('gamutexchange:usage', ['no gamut/exchange.hpp in %s; install a core built with ' ...
        '-DGAMUT_EXPERIMENTAL_EXCHANGE=ON there'], include);
end
if ispc
    library = fullfile(prefix, 'bin', 'gamut3.dll');
    implib = fullfile(prefix, 'lib', 'gamut3.lib');
    if ~isfile(implib)
        error('gamutexchange:usage', 'no import library %s', implib);
    end
else
    if ismac, name = 'libgamut3.dylib'; else, name = 'libgamut3.so'; end
    library = fullfile(prefix, 'lib', name);
    if ~isfile(library)
        library = fullfile(prefix, 'lib64', name);
    end
end
if ~isfile(library)
    error('gamutexchange:usage', 'no Gamut 3 core library in %s', prefix);
end
copyfile(library, here);
args = {'-largeArrayDims', ['-I' include], fullfile(here, 'gamutexchange_mex.cpp'), ...
        '-output', fullfile(here, 'gamutexchange_mex')};
if ismac
    args = [args, {['-L' here], '-lgamut3', ...
            'CXXFLAGS=$CXXFLAGS -std=c++17', ...
            'LDFLAGS=$LDFLAGS -Wl,-rpath,@loader_path'}];
elseif isunix
    args = [args, {['-L' here], '-lgamut3', ...
            'CXXFLAGS=$CXXFLAGS -std=c++17', ...
            'LDFLAGS=$LDFLAGS -Wl,-rpath,''$ORIGIN'''}];
else
    args = [args, {'COMPFLAGS=$COMPFLAGS /std:c++17', implib}];
end
mex(args{:});
fprintf('built %s with the core %s\n', fullfile(here, ['gamutexchange_mex.' mexext]), library);
end
