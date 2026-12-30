%MISSING What some runs do not have, and why, in gamut/2: three brackets.
%   The first is welded and has no bolt. The solver gave no stress in one
%   cell of the second, and the mesher failed on the third.
%   examples/12_missing_values.py and the Julia, C++ and Rust examples are
%   the same program and print the same lines.

study = gamut.create('brackets.gamut', format="gamut/2", ...
    inputs=struct('width', struct('units', 'mm', 'role', 'design')), ...
    results=struct('mass', 'kg', 'bolt_force', 'N', 'stress', struct('units', 'MPa', 'at', 'cell')), ...
    meshes=struct('bracket', struct('units', 'mm', 'varies', 'mesh')));
study.addRun(struct('width', 20, 'mass', 0.11, 'bolt_force', "not applicable", 'stress', [80 95]), mesh=strip(2));
study.addRun(struct('width', 30, 'mass', 0.16, 'bolt_force', 410, 'stress', [61 NaN 70]), ...
    mesh=strip(3), reasons=struct('stress', "failed"));
study.addRun(struct('width', 40, 'mass', 0.21, 'bolt_force', "failed"), mesh="failed");
study.close();

study = gamut.open('brackets.gamut');
disp(study)
width = study.values('width');
force = compose('%g N', study.values('bolt_force'));
noForce = study.reasons('bolt_force');                  % "" where there is one
noMesh = study.reasons('bracket');
force(noForce ~= "") = cellstr(noForce(noForce ~= ""));
for row = 1:study.nRows
    if noMesh(row) == ""
        stress = sprintf('highest stress %g MPa', max(study.values('stress', rows=row)));     % passes over NaN
    else
        stress = sprintf('no mesh, %s', noMesh(row));
    end
    fprintf('%g mm: bolt force %s; %s\n', width(row), force{row}, stress);
end
study.close();

study = gamut.create('plates.gamut', format="gamut/2", nRows=3);
study.addQuantity('width', 'mm', [20 30 40], role='design');
study.addQuantity('hole', 'mm', [NaN 6 8], reasons="not applicable");     % no role
study.addQuantity('mass', 'kg', [0.12 0.17 0.23], role='result');
study.close();

study = gamut.open('plates.gamut');
fprintf('inputs: %s\n', strjoin(study.names('inputs'), ' '));
fprintf('neither input nor result: %s\n', strjoin(study.names('other'), ' '));
hole = compose('%g mm', study.values('hole'));
noHole = study.reasons('hole');
hole(noHole ~= "") = cellstr(noHole(noHole ~= ""));
fprintf('hole: %s\n', strjoin(hole, ', '));
study.close();

function mesh = strip(n)
% Stands for the mesher: n square cells in a row.
[x, y] = ndgrid(0:n, 0:1);
k = 1:n;
corners = [k; k + 1; k + n + 2; k + n + 1];
mesh = gamut.Mesh(10 * [x(:) y(:)], {repmat(9, 1, n), 1:4:4 * n + 1, corners(:)});
end
