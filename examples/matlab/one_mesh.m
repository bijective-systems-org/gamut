%ONE_MESH A sweep on one mesh: eight runs written, a ninth added, then read.
%   Potential flow past a cylinder at nine values of circulation, on one
%   ring of quadrilaterals. The Python, Julia, C++ and Rust examples of this
%   name are the same program and print the same lines. Rows, nodes and the
%   points of the cells count from 1.

nTheta = 48; nR = 12;
theta = linspace(0, 2 * pi, nTheta + 1); theta = theta(1:end - 1);
[t, r] = ndgrid(theta, logspace(0, log10(6), nR));    % around each ring first
t = t(:); r = r(:);
points = [r .* cos(t), r .* sin(t)];
[i, j] = ndgrid(1:nTheta, 0:nR - 2);
i = i(:); j = j(:);
next = mod(i, nTheta) + 1;                            % the neighbor around the ring
quads = [j * nTheta + i, j * nTheta + next, (j + 1) * nTheta + next, (j + 1) * nTheta + i]';
cells = {repmat(9, 1, numel(i)), ...                  % VTK type 9, a quadrilateral
         1:4:4 * numel(i) + 1, ...                    % where each cell starts
         quads(:)};                                   % the points of the cells
surface = repmat("field", numel(t), 1);
surface(1:nTheta) = "wall";                           % the first ring is the wall
solve = @(gamma) 1 - ((cos(t) .* (1 - 1 ./ r.^2)).^2 ...                 % stands for the solver
                     + (-sin(t) .* (1 + 1 ./ r.^2) + gamma ./ (2 * pi * r)).^2);

ring = gamut.Mesh(points, cells, pointData=struct('surface', surface));
study = gamut.create('cylinder.gamut', source="example sweep", ...
    inputs=struct('gamma', struct('units', 'm2 s-1', 'role', 'design')), ...
    results=struct('cp', struct('units', '1', 'at', 'node')), ...
    meshLabels=struct('surface', struct('at', 'node', 'categories', ["field" "wall"])), ...
    meshes=struct('mesh', 'm'));
for gamma = linspace(0, 3.5, 8)
    study.addRun(struct('gamma', gamma, 'cp', solve(gamma)), mesh=ring);
end
study.close();

study = gamut.open('cylinder.gamut', mode="a");
study.addRun(struct('gamma', 4, 'cp', solve(4)));     % on the mesh that the file has
study.close();

study = gamut.open('cylinder.gamut');
fprintf('%s mesh, %d runs, %d nodes\n', study.type(), study.nRows, study.describe('mesh').nPoints);
onWall = study.values('surface') == "wall";                    % true or false for each node
lowest = min(study.values('cp', nodes=onWall), [], 2);         % runs x wall nodes; each run's lowest
fprintf('lowest cp on the wall, by run:%s\n', sprintf(' %.2f', lowest));
top = study.values('cp', nodes=13);                            % node 13, the top, in every run
fprintf('cp at the top of the cylinder, run by run:%s\n', sprintf(' %.2f', top));
study.close();
