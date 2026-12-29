%PARTS Reading only what you need: rows by condition, nodes by zone.
%   Runs are chosen by comparing the values of inputs and labels, and nodes
%   by a mesh label. Values arrive in the units they were stored in. This
%   program writes pressure relative to the free stream, and converts
%   pressure to kPa and speed to km/h for display.
%   examples/08_selecting_parts.py and the Julia, C++ and Rust examples are
%   the same program and print the same lines, but for its last one.
%   cylinderRing and cylinderPressure are beside this file.

[points, cells, t, r] = cylinderRing();
surface = repmat("field", numel(r), 1);
surface(r == min(r)) = "wall";
cylinder = gamut.Mesh(points, cells, pointData=struct('surface', surface));
study = gamut.create('parts.gamut', format="gamut/1", source="example parts", ...
    inputs=struct('gamma', struct('units', 'm2 s-1', 'role', 'condition'), ...
                  'speed', struct('units', 'm s-1', 'role', 'condition')), ...
    labels=struct('status', struct('role', 'status', 'categories', ["converged" "failed"])), ...
    results=struct('p', struct('units', 'Pa', 'at', 'node')), ...
    meshLabels=struct('surface', struct('at', 'node', 'categories', ["field" "wall"])), ...
    meshes=struct('mesh', 'm'));
for speed = [10 20 40]
    for gamma = [0 2 4]
        q = 0.5 * 1.225 * speed^2;                              % dynamic pressure, air at sea level
        cp = cylinderPressure(t, r, 1, gamma / speed);          % the helper has free stream speed 1
        study.addRun(struct('gamma', gamma, 'speed', speed, 'status', 'converged', ...
            'p', q * cp), mesh=cylinder);                       % relative to the free stream
    end
end
study.close();

study = gamut.open('parts.gamut');
speed = study.values('speed');
gamma = study.values('gamma');
rows = speed >= 20 & gamma > 1 & study.values('status') == "converged";
fprintf('chosen: %d runs\n', nnz(rows));
onWall = study.values('surface') == "wall";
pWall = study.values('p', rows=rows, nodes=onWall) / 1000;      % stored in Pa, shown in kPa
fprintf('wall pressure: %d runs x %d nodes, lowest %.3f kPa\n', size(pWall, 1), size(pWall, 2), min(pWall(:)));
fprintf('speeds in km/h:%s\n', sprintf(' %.1f', speed(rows) * 3.6));     % stored in m s-1
study.close();
