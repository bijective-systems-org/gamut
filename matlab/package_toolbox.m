function package_toolbox(output)
%PACKAGE_TOOLBOX Packages the gateways built here as the Gamut toolbox.
%   package_toolbox('Gamut.mltbx')
%
%   The toolbox holds the gamut package, for studies, and the gamutexchange
%   package, for models, predictions and the rest of gamut/2, and for each platform built in this folder both
%   gateways (gamut_mex and gamutexchange_mex, .mexa64, .mexmaca64, .mexw64)
%   with the one core library they share beside them, so installing it
%   needs no compiler; and the licenses of HDF5 and zlib, which the core
%   links in. It claims the platforms of the gateways it holds and this
%   MATLAB's release and later: a gateway runs in the release it was built
%   with and later ones, so build the gateways with this MATLAB.
here = fileparts(mfilename('fullpath'));
root = fileparts(here);
exchange = fullfile(root, 'formats', 'gamut2', 'matlab');

stage = tempname;
mkdir(stage);
cleanup = onCleanup(@() rmdir(stage, 's'));

platforms = {'Glnxa64', 'mexa64', 'libgamut3.so'
             'Mac', 'mexmaca64', 'libgamut3.dylib'
             'Win64', 'mexw64', 'gamut3.dll'};
gateways = {'gamut_mex', 'gamutexchange_mex'};
present = false(size(platforms, 1), 1);
for k = 1:numel(present)
    built = cellfun(@(g) isfile(fullfile(here, [g '.' platforms{k, 2}])), gateways);
    if any(built) && ~all(built)
        error('gamut:usage', 'only %s.%s in %s; build both gateways with build_mex', ...
            gateways{built}, platforms{k, 2}, here);
    end
    present(k) = all(built);
    if present(k)
        for g = gateways
            copyfile(fullfile(here, [g{1} '.' platforms{k, 2}]), stage);
        end
        copyfile(fullfile(here, platforms{k, 3}), stage);
    end
end
if ~any(present)
    error('gamut:usage', 'no gateway in %s; build them with build_mex', here);
end
copyfile(fullfile(here, '+gamut'), fullfile(stage, '+gamut'));
copyfile(fullfile(exchange, '+gamutexchange'), fullfile(stage, '+gamutexchange'));
% A clear error where no gateway fits.
copyfile(fullfile(here, 'gamut_mex.m'), stage);
copyfile(fullfile(here, 'gamutexchange_mex.m'), stage);
copyfile(fullfile(root, 'licenses'), fullfile(stage, 'licenses'));
copyfile(fullfile(root, 'LICENSE'), stage);
mkdir(fullfile(stage, 'doc'));
copyfile(fullfile(root, 'examples', 'matlab', 'sweep.m'), ...
         fullfile(stage, 'doc', 'GettingStarted.m'));

cmake = fileread(fullfile(root, 'CMakeLists.txt'));
number = regexp(cmake, 'project\(gamut VERSION ([0-9.]+)', 'tokens', 'once');
% The same identifier in every version, or MATLAB installs a new version
% beside the old one instead of over it.
opts = matlab.addons.toolbox.ToolboxOptions(stage, '78cb4bf3-20e5-4c20-b7c3-a7ce3139556a');
opts.ToolboxName = 'Gamut';
opts.ToolboxVersion = number{1};
opts.AuthorName = 'Bijective Systems';
opts.Summary = 'An open file format for parametric simulation studies and the models fitted to them.';
opts.Description = ['Gamut is a file format for parametric simulation studies: the ' ...
    'hundreds or thousands of CFD or FEA runs behind a design sweep, an aerodynamic ' ...
    'database or a surrogate model. One file holds the run table, each run''s inputs, ' ...
    'results and status, and, when the runs have a mesh, the mesh and every field on ' ...
    'it, all with units. MATLAB, Python, Julia and C++ read and write it with the same ' ...
    'calls. The toolbox carries the compiled library, so it needs no compiler. Start ' ...
    'with gamut.create and gamut.open, which write and read studies of gamut/1 and ' ...
    'gamut/2; help gamut.OpenStudy and gamut.NewStudy list what a study can do. The ' ...
    'gamutexchange package has models, predictions and revisions of gamut/2.'];
opts.ToolboxMatlabPath = stage;
opts.ToolboxGettingStartedGuide = fullfile(stage, 'doc', 'GettingStarted.m');
opts.MinimumMatlabRelease = ['R' version('-release')];
if ~isfield(opts.SupportedPlatforms, 'Mac')
    platforms{2, 1} = 'Maci64';   % its name before R2026a
end
for k = 1:numel(present)
    opts.SupportedPlatforms.(platforms{k, 1}) = present(k);
end
opts.SupportedPlatforms.MatlabOnline = false;
opts.OutputFile = output;
matlab.addons.toolbox.packageToolbox(opts);
fprintf('packaged Gamut %s for %s, MATLAB %s and later, as %s\n', opts.ToolboxVersion, ...
    strjoin(platforms(present, 1), ', '), opts.MinimumMatlabRelease, output);
end
