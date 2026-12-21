function build_mex(library)
%BUILD_MEX Builds the MATLAB gateway to the Gamut core.
%   build_mex                 % uses the core built in <checkout>/build
%   build_mex(library)        % a libgamut3.dylib, libgamut3.so or gamut3.dll
%
%   The core library is copied beside the gateway, so this folder is all
%   MATLAB needs on its path. The gateway links the core by its file's
%   name, which carries the major version, so it never loads a core of
%   another major version. A core built with GAMUT_STATIC_HDF5 (as the
%   Python wheels are) carries its own HDF5 and never meets MATLAB's.
%   Needs a C++ compiler that `mex -setup C++` accepts.
here = fileparts(mfilename('fullpath'));
names = {'libgamut3.dylib', 'libgamut3.so', 'gamut3.dll'};
if nargin < 1 || isempty(library)
    library = '';
    for k = 1:numel(names)
        candidate = fullfile(here, '..', 'build', names{k});
        if isfile(candidate), library = candidate; break; end
        candidate = fullfile(here, '..', 'build', 'Release', names{k});
        if isfile(candidate), library = candidate; break; end
    end
    if isempty(library)
        error('gamut:usage', ['no core library in %s; build it first ' ...
            '(cmake -S . -B build && cmake --build build) or give its path'], ...
            fullfile(here, '..', 'build'));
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
end
include = fullfile(here, '..', 'include');
args = {'-largeArrayDims', ['-I' include], fullfile(here, 'gamut_mex.cpp'), ...
        '-output', fullfile(here, 'gamut_mex')};
if ismac
    args = [args, {['-L' here], ['-l' linkname], ...
            'CXXFLAGS=$CXXFLAGS -std=c++17', ...
            'LDFLAGS=$LDFLAGS -Wl,-rpath,@loader_path'}];
elseif isunix
    args = [args, {['-L' here], ['-l' linkname], ...
            'CXXFLAGS=$CXXFLAGS -std=c++17', ...
            'LDFLAGS=$LDFLAGS -Wl,-rpath,''$ORIGIN'''}];
else
    if ~isfile(implib)
        error('gamut:usage', 'no import library %s.lib beside %s or in ..\\lib', base, library);
    end
    args = [args, {'COMPFLAGS=$COMPFLAGS /std:c++17', implib}];
end
mex(args{:});
fprintf('built %s with the core %s\n', fullfile(here, ['gamut_mex.' mexext]), library);
end
