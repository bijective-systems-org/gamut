%REFINEMENT Runs on different meshes: a refinement study.
%   The same flow on three meshes of increasing resolution, with the
%   pressure stored per cell. examples/04_changing_mesh.py and the Julia,
%   C++ and Rust examples are the same program and print the same lines.
%   cylinderRing and cylinderPressure are beside this file.

study = gamut.create('refinement.gamut', source="example refinement", ...
    inputs=struct('cells_round', struct('units', '1', 'role', 'condition')), ...
    results=struct('cp_min', '1', 'cp', struct('units', '1', 'at', 'cell')), ...
    meshes=struct('mesh', struct('units', 'm', 'varies', 'mesh')));
for n = [24 48 96]
    [points, cells] = cylinderRing(1, n, n / 4);
    corners = reshape(cells{3}, 4, []);                             % four nodes per quad
    x = mean(reshape(points(corners, 1), 4, []))';
    y = mean(reshape(points(corners, 2), 4, []))';
    cp = cylinderPressure(atan2(y, x), hypot(x, y), 1, 0);
    study.addRun(struct('cells_round', n, 'cp_min', min(cp), 'cp', cp), mesh=gamut.Mesh(points, cells));
end
study.close();

study = gamut.open('refinement.gamut');
rounds = study.values('cells_round');
for row = 1:study.nRows
    mesh = study.mesh(row=row);
    fprintf('%g cells round: %d nodes, %d cells, lowest cell cp %.3f\n', rounds(row), ...
        mesh.nPoints, mesh.nCells, min(mesh.cellData.cp));
end
study.close();
