function check_frames(tmp, ok)
% Frames and reference values in gamut/2: the cases that they are for, a file each, written
% run by run and read back; what is refused, in the words of the core and of MATLAB; a
% column at a time; a mesh that comes from another study. run_tests runs it.
tmp = fullfile(tmp, 'frames');
mkdir(tmp);
for check = {@one_force, @wind_tunnel, @turning_wind, @falling_store, @hinged_elevator, @turning_blade, @two_coordinates, ...
        @constants_and_words, @refused_runs, @refused_declarations, @gamut_1, @by_column, @from_another_study}
    check{1}(tmp, ok);
end
end

% f is refused with a message that has these words, and names no other language.
function refused(ok, words, f)
said = '';
id = '';
try
    f();
catch err
    said = err.message;
    id = err.identifier;
end
other = regexp(regexprep(said, {'"[^"]*"', '\S+ is spelled'}, ''), 'gamut_|reference_value|cylindrical_axis|long_name', 'once');
ok(startsWith(id, 'gamut:') && contains(said, words) && isempty(other), ['expected "' words '"; got ' id ' ' said]);
end

function v = in_axes(frame, units, varargin)
v = struct('units', units, 'vector', ["x" "y" "z"], 'frame', frame, varargin{:});
end
function s = with(s, name, value)
s.(name) = value;
end
function m = corners(points)
m = gamut.Mesh(points, {5, [1 4], [1 2 3]});
end
% The axes of a frame turned about y of its parent, x aft and z up.
function [x, z] = nose_up(angle)
x = [cos(angle) 0 -sin(angle)];
z = [sin(angle) 0 cos(angle)];
end
function [drag, lift] = wind_axes(alpha)
drag = [cosd(alpha) 0 sind(alpha)];
lift = [-sind(alpha) 0 cosd(alpha)];
end
function s = angle(), s = struct('units', 'degree', 'role', 'design'); end
function s = pressure(), s = struct('units', 'Pa', 'role', 'condition'); end
function s = made(), s = struct('area', 'sref', 'dynamic_pressure', 'q'); end

% --- the cases ---

function one_force(tmp, ok)
path = fullfile(tmp, 'one_force');
s = gamut.create(path, format="gamut/2", frames=struct('body', 'x aft, y to starboard, z up'), inputs=struct('alpha', angle()), ...
    results=struct('force', in_axes('body', 'N')));
s.addRun(struct('alpha', 4, 'force', [40 0 2800]));
s.addRun(struct('alpha', 6, 'force', 'failed'));
s.close();
s = gamut.open(path);
ok(isequal(s.names('frames'), {'body'}) && isequal(s.names('vectors'), {'force'}), 'the names of a frame and of a vector');
ok(isequal(s.values('force', rows=1), [40; 0; 2800]) && isequal(s.reasons('force', rows=2), repmat("failed", 3, 1)), 'a force per run');
force = s.describe('force');
body = s.describe('body');
ok(strcmp(force.frame, 'body') && isempty(force.component) && isequal(force.directions, {'x'; 'y'; 'z'}) && ...
    isempty(force.referenceValues), 'a vector in a frame described');
ok(strcmp(body.description, 'x aft, y to starboard, z up') && isempty(body.parent) && isempty(body.origin) && isempty(body.axes) && ...
    isempty(body.cylindricalAxis), 'a frame described');
ok(contains(evalc('disp(s)'), 'along x, y, z of body'), 'what a study shows of a frame');
refused(ok, 'is a frame, which has directions and no values', @() s.values('body'));
s.close();
end

function wind_tunnel(tmp, ok)
path = fullfile(tmp, 'wind_tunnel');
frames = containers.Map({'model'}, {struct('description', "x forward, y to starboard, z down")});
all = made();
all.length = 'cref';
all.moment_center = 'balance';
s = gamut.create(path, format="gamut/2", frames=frames, inputs=struct('alpha', angle(), 'q', pressure()), ...
    constants=struct('sref', {{0.3, 'm2'}}, 'cref', {{0.2, 'm'}}, 'balance', in_axes('model', 'm', 'value', [-0.5 0 0])), ...
    results=struct('cn', struct('units', '1', 'component', '-z', 'frame', 'model', 'referenceValues', made()), ...
        'pitching', struct('units', '1', 'component', "y", 'frame', "model", 'referenceValues', all)));
s.addRun(struct('alpha', 4, 'q', 900, 'cn', 0.3, 'pitching', -0.02));
s.close();
s = gamut.open(path);
cn = s.describe('cn');
pitching = s.describe('pitching');
ok(strcmp(cn.component, '-z') && isempty(cn.vector) && isequal(cn.referenceValues, made()), 'a component by itself, with the words of its producer');
ok(strcmp(pitching.referenceValues.length, 'cref') && isequal(s.values(pitching.referenceValues.moment_center), [-0.5; 0; 0]), 'a moment center');
ok(isequal(s.names('vectors'), {'balance'}) && strcmp(s.describe('balance').frame, 'model'), 'a constant that is a vector');
s.close();
end

function turning_wind(tmp, ok)
path = fullfile(tmp, 'turning_wind');
one = @(component) struct('units', '1', 'component', component, 'frame', 'wind', 'referenceValues', made());
s = gamut.create(path, format="gamut/2", ...
    frames=struct('body', 'x aft, y to starboard, z up', ...
        'wind', struct('parent', 'body', 'origin', 'same', 'axes', struct('x', 'drag_direction', 'z', "lift_direction"))), ...
    inputs=struct('alpha', angle(), 'q', pressure()), constants=struct('sref', {{12.5, 'm2'}}), ...
    results=struct('force', in_axes('body', 'N'), 'cd', one('x'), 'cl', one('z')));
force = [12 3 150];
for alpha = [0 4 8]
    [drag, lift] = wind_axes(alpha);
    s.addRun(struct('alpha', alpha, 'q', 500, 'force', force, 'cd', dot(force, drag) / 6250, 'cl', dot(force, lift) / 6250, ...
        'drag_direction', drag, 'lift_direction', lift(:)));
end
s.close();
s = gamut.open(path);
wind = s.describe('wind');
ok(strcmp(wind.parent, 'body') && strcmp(wind.origin, 'same') && isequal(wind.axes, struct('x', 'drag_direction', 'z', 'lift_direction')), ...
    'axes that turn with the run');
of = s.describe('cl').referenceValues;
cl = sum(s.values('force') .* s.values(wind.axes.z), 2) ./ (s.values(of.dynamic_pressure) * s.values(of.area));
ok(numel(s.names('other')) == 6 && max(abs(cl - s.values('cl'))) < 1e-15, 'a coefficient calculated from what it names');
s.close();
end

function falling_store(tmp, ok)
path = fullfile(tmp, 'falling_store');
s = gamut.create(path, format="gamut/2", ...
    frames=struct('aircraft', 'x aft', 'store', struct('parent', 'aircraft', 'origin', 'store_position', ...
        'axes', struct('x', 'store_x', 'y', 'same', 'z', 'store_z'))), ...
    inputs=struct('time', struct('units', 's', 'role', 'time')), meshes=struct('skin', struct('units', 'm', 'frame', 'store')), ...
    results=struct('store_position', in_axes('aircraft', 'm'), 'pressure', struct('units', 'Pa', 'at', 'node')));
for time = [0 0.1]
    [x, z] = nose_up(0.3 * time);
    s.addRun(struct('time', time, 'store_position', [5 2 -1 - 4.9 * time^2], 'store_x', x, 'store_z', z, 'pressure', ones(1, 3)), ...
        mesh=corners([0 0 0; 2 0 0; 1 0.2 0]));
end
s.close();
s = gamut.open(path);
m = s.mesh(row=2);
skin = s.describe('skin');
xyz = {'x'; 'y'; 'z'};
ok(strcmp(skin.frame, 'store') && isequal(skin.coordinates, xyz) && strcmp(m.frame, 'store') && isequal(m.coordinates, xyz), 'a mesh in a frame');
ok(contains(evalc('disp(m)'), 'in m, x, y, z of store'), 'what a mesh shows of its frame');
ok(isequal(s.values('store_x', rows=2), nose_up(0.03).'), 'the axis of a frame in one run');
s.close();
file = fullfile(tmp, 'mesh.mat');
save(file, 'm');
kept = load(file);
ok(strcmp(kept.m.frame, 'store') && isequal(kept.m.coordinates, xyz), 'a mesh in a MAT-file keeps its frame');
end

function hinged_elevator(tmp, ok)
path = fullfile(tmp, 'hinged_elevator');
s = gamut.create(path, format="gamut/2", ...
    frames=struct('body', 'x aft, y to starboard, z up', ...
        'elevator', struct('parent', 'body', 'origin', {{[6 0 0.5], 'm'}}, 'axes', struct('x', 'chord', 'y', 'same')), ...
        'fin', struct('parent', 'body', 'origin', struct('value', int32([1; 2; 3]), 'units', 'm'), ...
            'axes', struct('x', [1 0 0], 'y', [0; 0; 1], 'z', single([0 -1 0])))), ...
    inputs=struct('deflection', angle()), ...
    results=struct('hinge_moment', struct('units', 'N m', 'component', 'y', 'frame', 'elevator', ...
        'referenceValues', struct('moment_center', 'elevator_origin'))));
for d = [-10 0 10]
    s.addRun(struct('deflection', d, 'chord', nose_up(deg2rad(d)), 'hinge_moment', -3 * d));
end
s.close();
s = gamut.open(path);
ok(isequal(s.values('elevator_origin'), [6; 0; 0.5]) && strcmp(s.describe('elevator_origin').units, 'm'), 'the numbers of an origin');
ok(isequal(s.values('fin_y_axis'), [0; 0; 1]) && isequal(s.values('fin_z_axis'), [0; -1; 0]) && isequal(s.values('fin_origin'), [1; 2; 3]), ...
    'the numbers of axes');
ok(isequal(s.describe('elevator').axes, struct('x', 'chord', 'y', 'same')), 'a fixed frame described');
s.close();
end

function turning_blade(tmp, ok)
path = fullfile(tmp, 'turning_blade');
s = gamut.create(path, format="gamut/2", ...
    frames=struct('casing', struct('cylindricalAxis', 'x'), 'rotor', struct('parent', 'casing', 'origin', 'same', 'cylindricalAxis', 'x', ...
        'axes', struct('x', 'same', 'y', 'rotor_y', 'z', 'rotor_z'))), ...
    inputs=struct('time', struct('units', 's', 'role', 'time')), meshes=struct('blade', struct('units', 'm', 'frame', 'rotor')), ...
    results=struct('w', struct('units', 'm/s', 'at', 'node', 'vector', ["r" "theta" "x"], 'frame', 'rotor')));
for time = [0 0.001]
    a = 800 * time;
    s.addRun(struct('time', time, 'rotor_y', [0 cos(a) sin(a)], 'rotor_z', [0 -sin(a) cos(a)], 'w', reshape(1:9, 3, 3)), ...
        mesh=corners([0 0.5 0; 0 0 0.6; 0.1 0.7 0]));
end
s.close();
s = gamut.open(path);
w = s.describe('w');
ok(isequal(w.directions, {'r'; 'theta'; 'x'}) && isequal(w.components, {'w_r'; 'w_theta'; 'w_x'}) && ...
    isequal(s.values('w', rows=2), reshape(1:9, 3, 3)) && strcmp(s.describe('rotor').cylindricalAxis, 'x'), 'directions around an axis');
s.close();
end

function two_coordinates(tmp, ok)
path = fullfile(tmp, 'two_coordinates');
on = @(mesh, vector, varargin) struct('units', 'm/s', 'mesh', mesh, 'at', 'node', 'vector', vector, varargin{:});
s = gamut.create(path, format="gamut/2", ...
    frames=struct('duct', struct('cylindricalAxis', 'x'), 'body', 'x aft, y to starboard, z up'), ...
    inputs=struct('mach', struct('units', '1', 'role', 'design')), ...
    meshes=struct('wall', struct('units', 'm', 'frame', 'duct', 'coordinates', ["r" "x"]), ...
        'section', struct('units', 'm', 'frame', 'body', 'coordinates', {{'x', 'z'}}, 'varies', 'points')), ...
    results=struct('u', on('wall', ["r" "theta" "x"], 'frame', 'duct'), 'v', on('wall', ["r" "x"]), ...
        'minus', on('section', ["x" "-z"], 'frame', 'body'), ...
        'lone', struct('units', 'Pa', 'mesh', 'section', 'at', 'node', 'component', 'x', 'frame', 'body')));
s.addRun(struct('mach', 0.3, 'u', reshape(0:8, 3, 3), 'v', reshape(0:5, 3, 2), 'minus', reshape(0:5, 3, 2), 'lone', ones(3, 1)), ...
    meshes=struct('wall', corners([0 1; 1 1; 1 2]), 'section', corners([0 0; 1 0; 0.3 0.1])));
s.close();
s = gamut.open(path);
ok(isequal(s.describe('wall').coordinates, {'r'; 'x'}) && isequal(s.mesh('section', row=1).coordinates, {'x'; 'z'}), 'a mesh with two coordinates');
ok(strcmp(s.describe('v').frame, 'duct') && isequal(s.describe('minus').directions, {'x'; '-z'}) && ...
    strcmp(s.describe('lone').component, 'x'), 'directions on it');
s.close();
end

function constants_and_words(tmp, ok)
path = fullfile(tmp, 'typed');
words = containers.Map({'area', 'own_mean-chord'}, {"sref", 'k_x'});
s = gamut.create(path, format="gamut/2", inputs=struct('a', angle()), frames=struct('b', ''), ...
    constants=struct('k', in_axes('b', 'm', 'value', single([0.1 2 3])), ...
        'n', in_axes('b', '1', 'value', int64(2)^53 + int64([1 2 3]), 'dtype', 'int64'), 'sref', {{12.5, 'm2'}}), ...
    results=struct('cl', struct('units', '1', 'referenceValues', words)));
s.addRun(struct('a', 1, 'cl', 0.4));
s.close();
s = gamut.open(path);
ok(isequal(s.values('k'), single([0.1; 2; 3])) && isa(s.values('k'), 'single') && ...
    isequal(s.values('n'), int64(2)^53 + int64([1; 2; 3])), 'a constant vector keeps its class');
of = s.describe('cl').referenceValues;
ok(strcmp(of.area, 'sref') && strcmp(of.('own_mean-chord'), 'k_x'), 'a word that is no field of a struct() call');
s.close();
end

% --- what is refused ---

% The study is refused, in its declarations or in its run, and leaves no file.
function no(tmp, ok, words, run, varargin)
path = fullfile(tmp, 'refused');
refused(ok, words, @() write(path, run, varargin{:}));
ok(~isfile(path), ['no file after "' words '"']);
end
function write(path, run, varargin)
s = gamut.create(path, 'inputs', struct('a', struct('units', '1', 'role', 'design')), varargin{:});
run.a = 1;
s.addRun(run);
s.close();
end

function refused_runs(tmp, ok)
x = [1 0 0];
y = [0 1 0];
z = [0 0 1];
two = {'format', 'gamut/2', 'frames', struct('b', 'x aft', 'w', struct('parent', 'b', 'axes', struct('x', 'ex', 'y', 'ey', 'z', 'ez')))};
run = @(ex, ey, ez) struct('ex', ex, 'ey', ey, 'ez', ez);
was = warning('off', 'gamut:notWritten');
back = onCleanup(@() warning(was));
no(tmp, ok, 'run 1: w: its x axis, "ex", has the length 4', run(4 * x, y, z), two{:});
no(tmp, ok, 'run 1: w: its x and y axes are not perpendicular', run(x, [0.1 0.995 0], z), two{:});
no(tmp, ok, 'run 1: w: its axes are left-handed', run(-x, y, z), two{:});
no(tmp, ok, 'run 1: ey is missing; it is the y axis of w', struct('ex', x, 'ez', z), two{:});
no(tmp, ok, 'ey: complex values', run(x, [1i 1 0], z), two{:});
no(tmp, ok, 'ey', run(x, {{0, 1, 0}}, z), two{:});
no(tmp, ok, 'ey', run(x, 1, z), two{:});
for odd = {0.3, 'fast', {1}, true, [1 2; 3 4]}
    no(tmp, ok, 'mach is not declared', with(run(x, y, z), 'mach', odd{1}), two{:});
end
% A run that is refused leaves the study as it was.
s = gamut.create(fullfile(tmp, 'some'), 'inputs', struct('a', struct('units', '1', 'role', 'design')), two{:});
s.addRun(with(run(x, y, z), 'a', 1));
refused(ok, 'run 2: w: its y and z axes are not perpendicular', @() s.addRun(with(run(x, y, y), 'a', 2)));
s.addRun(with(run(y, -x, "failed"), 'a', 3));
s.close();
s = gamut.open(fullfile(tmp, 'some'));
ok(isequal(s.values('a'), [1; 3]) && isequal(s.reasons('ez', rows=2), repmat("failed", 3, 1)), 'the runs that were taken, one without an axis');
s.close();
end

function refused_declarations(tmp, ok)
b = struct('b', 'x aft');
in_b = @(varargin) with(b, 'c', struct('parent', 'b', varargin{:}));
two = @(words, varargin) no(tmp, ok, words, struct(), 'format', 'gamut/2', varargin{:});
one = @(varargin) struct('f', struct('units', '1', varargin{:}));
two('f: a vector that is not on a mesh needs the frame', 'results', one('vector', ["x" "y" "z"]));
two('f: "bdy" is not declared as a frame; the frames are b', 'frames', b, 'results', struct('f', in_axes('bdy', 'N')));
two('b: every frame is right-handed', 'frames', struct('b', struct('handedness', 'left')));
two('Axes are given as directions, not as angles', 'frames', in_b('rotation', eye(3)));
two('An angle is turned into directions first', 'frames', in_b('axes', struct('x', 4)));
two('c: its origin is three numbers without units', 'frames', in_b('origin', [1 0 0]));
two('c: the axes of a frame are x, y and z, not "r"', 'frames', in_b('axes', struct('r', 'same')));
two('c: axes gives the direction of each axis by its letter', 'frames', in_b('axes', 'same'));
two('is no constant, quantity or vector', 'results', one('referenceValues', struct('area', 'Sref')));
two('the reference value area is the name of a constant', 'results', one('referenceValues', struct('area', 12.5)));
two('referenceValues gives the name of each by a word of yours', 'results', one('referenceValues', 'sref'));
two('f: reference_values is spelled referenceValues in MATLAB', 'results', one('reference_values', struct('area', 'a')));
two('c: cylindrical_axis is spelled cylindricalAxis in MATLAB', 'frames', in_b('cylindrical_axis', 'x'));
two('is none of axes, cylindricalAxis, description', 'frames', in_b('about', 'x'));
two('list its directions in vector', 'constants', struct('h', {{[1 2 3], 'm'}}));
two('m: its coordinates are those of a frame', 'meshes', struct('m', struct('units', 'm', 'coordinates', ["x" "z"])));
two('give the description of the frame', 'frames', struct('b', 3));
two('referenceValues is one struct', 'results', one('referenceValues', struct('area', {'a', 'b'})));
end

function gamut_1(tmp, ok)
one = @(words, varargin) no(tmp, ok, words, struct(), 'format', 'gamut/1', varargin{:});
f = @(varargin) struct('f', struct('units', '1', varargin{:}));
one('b: gamut/1 has no frames; use format gamut/2', 'frames', struct('b', 'x aft'));
one('f: gamut/1 has no frames; use format gamut/2', 'results', f('component', 'x', 'frame', 'b'));
one('f: gamut/1 has no frames; use format gamut/2', 'results', f('vector', ["x" "y" "z"], 'frame', 'b'));
one('f: gamut/1 has no reference values; use format gamut/2', 'results', f('referenceValues', made()));
one('f: gamut/1 has no constant that is a vector', 'constants', f('value', [1 2 3], 'vector', ["x" "y" "z"]));
one('mesh: gamut/1 has no frames; use format gamut/2', 'meshes', struct('mesh', struct('units', 'm', 'frame', 'b')));
end

% --- a column at a time ---

function by_column(tmp, ok)
xyz = ["x" "y" "z"];
force = [12 3 150];
drag = zeros(3);
lift = zeros(3);
for k = 1:3, [drag(k, :), lift(k, :)] = wind_axes(4 * k - 4); end
flat = corners([0 1; 1 1; 1 2]);
path = fullfile(tmp, 'columns');
s = gamut.create(path, format="gamut/2", nRows=3, constants=struct('sref', {{12.5, 'm2'}}), frames=struct('body', 'x aft, y to starboard, z up'));
s.addFrame('wind', parent='body', origin='same', axes=struct('x', 'drag_direction', 'z', 'lift_direction'));
s.addQuantity('alpha', 'degree', [0 4 8], role='design');
s.addQuantity('q', 'Pa', [500 500 500], role='condition');
s.addQuantity('force', 'N', repmat(force, 3, 1), role='result', frame='body', vector=xyz);
s.addQuantity('cd', '1', drag * force.' / 6250, role='result', frame='wind', component='x', referenceValues=made());
s.addQuantity('cl', '1', lift * force.' / 6250, role='result', frame='wind', component='z', referenceValues=made());
refused(ok, 'row ID 1: its x axis', @() s.addQuantity('drag_direction', '1', drag .* [1; 2; 1], frame='body', vector=xyz));
s.addQuantity('drag_direction', '1', drag, frame='body', vector=xyz);
refused(ok, 'the study has no vector of that name', @() s.close());
s.addQuantity('lift_direction', '1', @(k) lift(k, :), frame='body', vector=xyz);
refused(ok, '"duct" is not declared as a frame', @() s.addMesh('wall', flat, units='m', frame='duct', coordinates=["r" "x"]));
s.addFrame('duct', 'the outlet at x = 1', cylindricalAxis='x');
refused(ok, 'description is given twice', @() s.addFrame('other', 'one', description='two'));
refused(ok, 'say which of duct', @() s.addMesh('wall', flat, units='m', frame='duct'));
s.addMesh('wall', flat, units='m', frame='duct', coordinates=["r" "x"]);
s.addMesh('own', {flat, 'failed', flat}, varies='mesh', units='m', frame='duct', coordinates={'r', 'x'});
s.addFrame('hinge', parent='duct', origin={[1 0 2], 'm'}, axes=struct('x', [1 0 0]));
s.close();
s = gamut.open(path);
runs = gamut.open(fullfile(tmp, 'turning_wind'));
for name = {'wind', 'cd', 'cl', 'force', 'drag_direction', 'lift_direction'}
    ok(isequal(s.describe(name{1}), runs.describe(name{1})), [name{1} ' by column is described as run by run']);
    if ~strcmp(name{1}, 'wind'), ok(max(abs(s.values(name{1}) - runs.values(name{1})), [], 'all') < 1e-15, [name{1} ' by column']); end
end
ok(isequal(s.names('frames'), {'body'; 'wind'; 'duct'; 'hinge'}) && isequal(s.values('hinge_origin'), [1; 0; 2]) && ...
    strcmp(s.describe('duct').description, 'the outlet at x = 1') && isequal(s.describe('own').coordinates, {'r'; 'x'}), 'frames by column');
s.close();
runs.close();
s = gamut.create(fullfile(tmp, 'none'), format="gamut/2", inputs=struct('a', angle()));
refused(ok, 'this study is written run by run', @() s.addFrame('body'));
s.delete();
end

% --- a mesh from another study ---

function from_another_study(tmp, ok)
xyz = ["x" "y" "z"];
skin = corners([0 0 0; 1 0 0; 0 1 0]);
down = @(frame) struct('units', 'Pa', 'at', 'node', 'vector', ["x" "y" "-z"], 'frame', frame);
plain = struct('units', 'Pa', 'at', 'node', 'vector', xyz);
both = struct('body', 'as told', 'store', 'as told');
in = @(frame) struct('units', 'm', 'frame', frame);
study = @(name, mesh, shear) gamut.create(fullfile(tmp, name), format="gamut/2", inputs=struct('a', angle()), frames=both, ...
    meshes=struct('skin', mesh), results=struct('shear', shear));
one = struct('a', 1);
given = struct('a', 1, 'shear', ones(3));
quiet = warning('off', 'gamut:remark');            % that the values are those of another study
back = onCleanup(@() warning(quiet));

s = study('a', in('store'), down('store'));
s.addRun(given, mesh=skin);
s.close();
s = gamut.open(fullfile(tmp, 'a'));
there = s.mesh(row=1);
outline = s.mesh();
s.close();
ok(strcmp(outline.frame, 'store') && isequal(outline.coordinates, cellstr(xyz).') && isempty(fieldnames(outline.pointData)), 'a mesh without data keeps its frame');
s = study('same', in('store'), down('store'));
s.addRun(one, mesh=there);
s.close();

s = study('b', in('body'), down('body'));
refused(ok, 'skin is in the frame store where it comes from, and is declared in the frame body', @() s.addRun(one, mesh=there));
moved = there;
moved.frame = 'body';
moved.pointData.other = [1; 2; 3];                 % which leaves the others as they were
refused(ok, 'shear is in the frame store where it comes from', @() s.addRun(one, mesh=moved));
file = fullfile(tmp, 'moved.mat');
save(file, 'moved');
kept = load(file);
refused(ok, 'shear is in the frame store where it comes from', @() s.addRun(one, mesh=kept.moved));
moved.pointData.shear = 2 * ones(3);               % of which nothing is known
s.addRun(one, mesh=moved);
s.close();

s = study('c', in('store'), plain);
refused(ok, 'shear is along x, y and -z where it comes from, and is declared along x, y and z', @() s.addRun(one, mesh=there));
s.addRun(given, mesh=outline);
s.close();
s = study('d', 'm', plain);
refused(ok, 'declared without a frame', @() s.addRun(given, mesh=outline));
s.addRun(given, mesh=skin);
s.close();
s = gamut.create(fullfile(tmp, 'old'), inputs=struct('a', angle()), meshes=struct('mesh', 'm'), results=struct('shear', plain));
refused(ok, 'declared without a frame', @() s.addRun(given, mesh=outline));
s.addRun(given, mesh=skin);
s.close();
flat = corners([0 0; 1 0; 0 1]);
flat.frame = "store";
flat.coordinates = ["x" "z"];
s = study('e', struct('units', 'm', 'frame', 'store', 'coordinates', xyz(1:2)), struct('units', 'Pa', 'at', 'node'));
refused(ok, 'skin is along x and z where it comes from', @() s.addRun(struct('a', 1, 'shear', [1 1 1]), mesh=flat));
flat.coordinates = {'x', 'y'};
s.addRun(struct('a', 1, 'shear', [1 1 1]), mesh=flat);
s.close();
s = gamut.create(fullfile(tmp, 'f'), format="gamut/2", nRows=1, frames=both);
refused(ok, 'skin is in the frame store', @() s.addMesh('skin', outline, units='m', frame='body'));
s.addMesh('skin', outline, units='m', frame='store');
s.close();
end
