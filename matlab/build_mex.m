function build_mex(library)
%BUILD_MEX Builds the MATLAB gateways to the Gamut core.
%   build_mex                 % uses the core built in <checkout>/build
%   build_mex(library)        % a libgamut3.dylib, libgamut3.so or gamut3.dll
%
%   Builds gamut_mex, for the gamut package, and gamutexchange_mex, for the
%   gamutexchange package in formats/gamut2/matlab, both in this folder. The
%   core library is copied beside them, so both load the same copy, and this
%   folder with formats/gamut2/matlab is all MATLAB needs on its path. The
%   gateways look for a library named for Gamut 3. A core built with
%   GAMUT_STATIC_HDF5 (as the Python wheels are) carries its own HDF5 and
%   never meets MATLAB's. Needs a C++ compiler that `mex -setup C++` accepts.
here = fileparts(mfilename('fullpath'));
root = fileparts(here);
names = {'libgamut3.dylib', 'libgamut3.so', 'gamut3.dll'};
if nargin < 1 || isempty(library)
    library = '';
    for k = 1:numel(names)
        candidate = fullfile(root, 'build', names{k});
        if isfile(candidate), library = candidate; break; end
        candidate = fullfile(root, 'build', 'Release', names{k});
        if isfile(candidate), library = candidate; break; end
    end
    if isempty(library)
        error('gamut:usage', ['no core library in %s; build it first ' ...
            '(cmake -S . -B build && cmake --build build) or give its path'], ...
            fullfile(root, 'build'));
    end
end
library = char(library);
if ~isfile(library)
    error('gamut:usage', 'no file %s', library);
end
[libdir, base, ext] = fileparts(library);
if ~any(strcmp([base ext], names))
    error('gamut:usage', ['%s is not named as a Gamut 3 core; give the %s ' ...
        'built from this checkout'], library, strjoin(names, ', '));
end
copyfile(library, here);
if ~strcmp(ext, '.dll')
    % Keep the library's own name for the loader (and its link name).
    linkname = regexprep(base, '^lib', '');
else
    linkname = base;
    implib = fullfile(libdir, [base '.lib']);
    if ~isfile(implib)   % an installed core keeps the DLL in bin/ and its .lib in lib/
        implib = fullfile(libdir, '..', 'lib', [base '.lib']);
    end
    if ~isfile(implib)
        error('gamut:usage', 'no import library %s.lib beside %s or in ..\\lib', base, library);
    end
end
% This folder has study_calls.hpp, which both include.
includes = {['-I' here], ['-I' fullfile(root, 'include')], ...
            ['-I' fullfile(root, 'formats', 'gamut2', 'include')]};
if ismac
    link = {['-L' here], ['-l' linkname], ...
            'CXXFLAGS=$CXXFLAGS -std=c++17', ...
            'LDFLAGS=$LDFLAGS -Wl,-rpath,@loader_path'};
elseif isunix
    link = {['-L' here], ['-l' linkname], ...
            'CXXFLAGS=$CXXFLAGS -std=c++17', ...
            'LDFLAGS=$LDFLAGS -Wl,-rpath,''$ORIGIN'''};
else
    % MATLAB brings its own, older msvcp140.dll, in which a mutex that a newer compiler made
    % without a call crashes when it is locked.
    link = {'COMPFLAGS=$COMPFLAGS /std:c++17 /D_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR', implib};
end
sources = {fullfile(here, 'gamut_mex.cpp'), 'gamut_mex'
           fullfile(root, 'formats', 'gamut2', 'matlab', 'gamutexchange_mex.cpp'), 'gamutexchange_mex'};
for k = 1:size(sources, 1)
    mex('-largeArrayDims', includes{:}, sources{k, 1}, '-output', fullfile(here, sources{k, 2}), link{:});
    fprintf('built %s with the core %s\n', fullfile(here, [sources{k, 2} '.' mexext]), library);
end
end
