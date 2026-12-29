%FRAMES Frames in gamut/2: along which axes a force, a coefficient or a mesh is given.
%   One force in body axes; a lift coefficient that names its reference area;
%   wind axes that turn with the angle of attack; and a store that falls away
%   from an aircraft. The numbers stand for those of a solver.
%   examples/13_frames.py is the same program in Python.

study = gamut.create('one_force.gamut', format="gamut/2", ...
    frames=struct('body', 'x aft, y to starboard, z up, origin at the nose'), ...
    inputs=struct('alpha', struct('units', 'degree', 'role', 'condition')), ...
    results=struct('force', struct('units', 'N', 'vector', ["x" "y" "z"], 'frame', 'body')));
study.addRun(struct('alpha', 4, 'force', [40 0 2800]));
study.close();

study = gamut.open('one_force.gamut');
disp(study)
fprintf('%g %g %g in %s\n', study.values('force', rows=1), study.describe('force').frame);
study.close();

study = gamut.create('coefficient.gamut', format="gamut/2", ...
    inputs=struct('alpha', struct('units', 'degree', 'role', 'condition'), 'q', struct('units', 'Pa', 'role', 'condition')), ...
    constants=struct('sref', {{12.5, 'm2'}}), ...
    results=struct('cl', struct('units', '1', 'referenceValues', struct('area', 'sref', 'dynamic_pressure', 'q'))));
study.addRun(struct('alpha', 4, 'q', 520, 'cl', 0.43));
study.close();

study = gamut.open('coefficient.gamut');
of = study.describe('cl').referenceValues;
fprintf('area: %s, %g\n', of.area, study.values(of.area));
fprintf('dynamic_pressure: %s, %g\n', of.dynamic_pressure, study.values(of.dynamic_pressure, rows=1));
study.close();

madeWith = struct('area', 'sref', 'dynamic_pressure', 'q');
study = gamut.create('wing.gamut', format="gamut/2", ...
    frames=struct('body', 'x aft, y to starboard, z up, origin at the nose', ...
        'wind', struct('parent', 'body', 'origin', 'same', ...
            'axes', struct('x', 'drag_direction', 'z', 'lift_direction'))), ...
    inputs=struct('alpha', struct('units', 'degree', 'role', 'condition'), 'q', struct('units', 'Pa', 'role', 'condition')), ...
    constants=struct('sref', {{12.5, 'm2'}}), ...
    results=struct('force', struct('units', 'N', 'vector', ["x" "y" "z"], 'frame', 'body'), ...
        'cd', struct('units', '1', 'component', 'x', 'frame', 'wind', 'referenceValues', madeWith), ...
        'cl', struct('units', '1', 'component', 'z', 'frame', 'wind', 'referenceValues', madeWith)));
alpha = [0 4];
force = [120 0 900; 40 0 2800];
for k = 1:numel(alpha)
    [drag, lift] = windAxes(alpha(k));
    study.addRun(struct('alpha', alpha(k), 'q', 520, 'force', force(k, :), ...
        'cd', dot(force(k, :), drag) / (520 * 12.5), 'cl', dot(force(k, :), lift) / (520 * 12.5), ...
        'drag_direction', drag, 'lift_direction', lift));
end
study.close();

study = gamut.open('wing.gamut');
disp(study)
of = study.describe('cl').referenceValues;
lift = study.values(study.describe('wind').axes.z);
fromForce = sum(study.values('force') .* lift, 2) ./ (study.values(of.dynamic_pressure) * study.values(of.area));
fprintf('stored %.4f, from force %.4f\n', [study.values('cl') fromForce].');
study.close();

skin = gamut.Mesh([0 0 0; 2 0 0; 1 0.2 0], {5, [1 4], [1 2 3]});
study = gamut.create('store.gamut', format="gamut/2", ...
    frames=struct('aircraft', 'x aft, y to starboard, z up, origin at the nose', ...
        'store', struct('parent', 'aircraft', 'origin', 'store_position', ...
            'axes', struct('x', 'store_x', 'y', 'same', 'z', 'store_z'))), ...
    inputs=struct('time', struct('units', 's', 'role', 'time')), ...
    meshes=struct('skin', struct('units', 'm', 'frame', 'store')), ...
    results=struct('store_position', struct('units', 'm', 'vector', ["x" "y" "z"], 'frame', 'aircraft'), ...
        'pressure', struct('units', 'Pa', 'at', 'node')));
for time = [0 0.1 0.2]
    pitch = 0.3 * time;                                      % radians, nose up
    study.addRun(struct('time', time, 'store_position', [5 2 -1 - 4.9 * time^2], ...
        'store_x', [cos(pitch) 0 -sin(pitch)], 'store_z', [sin(pitch) 0 cos(pitch)], ...
        'pressure', [101 99 98]), mesh=skin);
end
study.close();

study = gamut.open('store.gamut');
disp(study)
mesh = study.mesh(row=3);
store = study.describe('store');
origin = study.values(store.origin, rows=3);
x = study.values(store.axes.x, rows=3);
z = study.values(store.axes.z, rows=3);
point = mesh.points(2, :).';
there = origin + [x cross(z, x) z] * point;
fprintf('%g %g %g in %s is %.3f %.3f %.3f in %s\n', point, mesh.frame, there, store.parent);
study.close();

function [drag, lift] = windAxes(alpha)
% The directions of drag and lift at an angle of attack in degrees, in body axes with x aft and z up.
drag = [cosd(alpha) 0 sind(alpha)];
lift = [-sind(alpha) 0 cosd(alpha)];
end
