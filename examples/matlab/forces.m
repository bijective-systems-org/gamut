%FORCES Forces with the direction of each axis, and axes that turn, in gamut/2.
%   The force of each run is in body axes. A matrix for each run gives the
%   wind axes in body axes, and the program turns the forces into lift and
%   drag. The last part of examples/11_several_meshes.py and the Julia, C++
%   and Rust examples are the same program and print the same lines.

study = gamut.create('forces.gamut', format="gamut/2", ...
    inputs=struct('alpha', struct('units', 'degree', 'role', 'condition', 'description', 'Angle of attack, positive nose up')), ...
    axes=struct('body', ["x aft" "y starboard" "z up"], 'wind', ["x downstream" "y starboard" "z along lift"]), ...
    results=struct('force', struct('units', 'N', 'axes', "body"), ...
                   'wind_axes', struct('units', '1', 'axes', ["wind" "body"], ...
                       'description', 'Each wind axis in body axes; wind_axes times force is in wind axes')));
alpha = [0 8];
force = [12 0 300; -30 0 820];
for k = 1:numel(alpha)
    c = cosd(alpha(k));
    s = sind(alpha(k));
    study.addRun(struct('alpha', alpha(k), 'force', force(k, :), 'wind_axes', [c 0 s; 0 1 0; -s 0 c]));
end
study.close();

study = gamut.open('forces.gamut');
disp(study)
alpha = study.values('alpha');
for row = 1:study.nRows
    force = study.values('force', rows=row);
    wind = study.values('wind_axes', rows=row) * force(:);
    fprintf('%g degree: drag %.1f N, lift %.1f N\n', alpha(row), wind(1), wind(3));
end
study.close();
