function check_toolbox(toolbox, example)
%CHECK_TOOLBOX Installs a packaged toolbox, runs an example with it, checks
%   the gamut/2 file it writes, writes and reads both formats, and
%   uninstalls the toolbox. Run it in a session with nothing of Gamut on the
%   path, so the packages, the gateways and the core all come from the
%   toolbox:
%     matlab -batch "addpath('<checkout>/matlab/tests'); check_toolbox('Gamut.mltbx', '<checkout>/examples/matlab/one_mesh.m')"
gateways = {'gamut_mex', 'gamutexchange_mex'};
for g = gateways
    if ~isempty(which(g{1}))
        error('gamut:tests', 'a gateway is already on the path: %s', which(g{1}));
    end
end
addon = matlab.addons.install(toolbox);
cleanup = onCleanup(@() uninstall(addon, gateways));
% Both gateways compiled, from one folder, so both load the core beside them.
found = cellfun(@which, gateways, 'UniformOutput', false);
[folders, ~, exts] = cellfun(@fileparts, found, 'UniformOutput', false);
if ~all(strcmp(exts, ['.' mexext])) || ~strcmp(folders{1}, folders{2})
    error('gamut:tests', 'expected both gateways compiled in one folder, found %s', strjoin(found, ', '));
end
fprintf('installed %s %s; the gateways are in %s\n', addon.Name, addon.Version, folders{1});
% MATLAB records only the numeric version. The installed core must also
% match the development suffix, when this checkout has one.
root = fileparts(fileparts(fileparts(mfilename('fullpath'))));
project = fileread(fullfile(root, 'pyproject.toml'));
version = regexp(project, '(?m)^version = "([^"]+)"', 'tokens', 'once');
number = regexprep(version{1}, '\.dev\d+$', '');
core = gamut_mex('version');
if ~strcmp(core, version{1}) || ~strcmp(addon.Version, number)
    error('gamut:tests', 'expected Gamut %s, found toolbox %s with core %s', version{1}, addon.Version, core);
end

folder = tempname;
mkdir(folder);
written = run_example(example, folder);
findings = gamut.validate(written);
errors = findings(strcmp({findings.severity}, 'error'));    % warnings, such as a failed run, are the example's
if ~isempty(errors)
    error('gamut:tests', '%s breaks %s', written, strjoin({errors.rule}, ', '));
end
if ~strcmp(gamutexchange.identify(written), 'study')
    error('gamut:tests', 'expected a gamut/2 study from %s', example);
end
fprintf('%s is valid\n', written);
check_exchange(folder);
rmdir(folder, 's');
end

function written = run_example(example, folder)
% In a workspace of its own, so nothing it opened outlives the toolbox.
copyfile(example, folder);
[~, name, ext] = fileparts(example);
run(fullfile(folder, [name ext]));
found = dir(fullfile(folder, '*.gamut'));
written = fullfile(folder, found(1).name);
end

% Exercise the exchange gateway and both formats through the shared calls.
function check_exchange(folder)
marker = gamutexchange.format();
if ~strcmp(marker, 'gamut/2')
    error('gamut:tests', 'expected gamut/2 from the exchange gateway, found %s', marker);
end
rows = [int64(7); int64(2^53) + int64(1)];
s = gamutexchange.newStudy();
s.setText('file_id', 'toolbox');
s.setRevision(1);
s.setRows(rows);
s.addTypedQuantity('speed', 'm/s', [2.5; 4]);
written = fullfile(folder, 'toolbox.nc');
s.create(written);
s.release();
r = gamutexchange.openStudy(written);
if ~isequal(r.rows(), rows) || ~isequal(r.values('speed'), [2.5; 4]) ...
        || ~strcmp(gamutexchange.identify(written), 'study')
    error('gamut:tests', '%s did not read back as written', written);
end
r.release();
% Request each format explicitly through the shared calls.
kinds = {'v1_data', 'study'};
for version = 1:2
    format = sprintf('gamut/%d', version);
    written = fullfile(folder, sprintf('toolbox-%d.gamut', version));
    s = gamut.create(written, 'format', format, 'results', struct('cl', '1'));
    s.addRun(struct('cl', 0.5));
    s.close();
    r = gamut.open(written);
    if r.values('cl') ~= 0.5 || ~strcmp(r.format, format) ...
            || ~strcmp(gamutexchange.identify(written), kinds{version})
        error('gamut:tests', '%s did not read back as written', written);
    end
    r.close();
    fprintf('%s reads back as written\n', written);
end
end

function uninstall(addon, gateways)
clear(gateways{:})    % Windows cannot remove a library that is still loaded
matlab.addons.uninstall(addon.Identifier);
fprintf('uninstalled %s %s\n', addon.Name, addon.Version);
end
