%FAMILY A family of geometries that share one mesh topology.
%   Three cylinders of different radius, meshed with the same topology, so
%   node k is the same place on every member, each run at three
%   circulations. examples/03_geometry_family.py and the Julia, C++ and Rust
%   examples are the same program and print the same lines, but for its last
%   part. cylinderRing and cylinderPressure are beside this file.

names = {'slim', 'base', 'wide'};
radii = [0.8 1.0 1.2];

study = gamut.create('family.gamut', source="example family", ...
    labels=struct('member', struct('role', 'group', 'categories', {names}), ...
                  'split', struct('role', 'split', 'categories', ["train" "test"])), ...
    generalisationGroup="member", ...
    inputs=struct('gamma', struct('units', 'm2 s-1', 'role', 'condition')), ...
    results=struct('cp', struct('units', '1', 'at', 'node')), ...
    meshes=struct('mesh', struct('units', 'm', 'varies', 'points', 'group', 'member')));
for k = 1:numel(names)
    [points, cells, t, r] = cylinderRing(radii(k));
    shape = gamut.Mesh(points, cells);
    split = 'train';
    if strcmp(names{k}, 'wide'), split = 'test'; end
    for gamma = [0 2 4]
        study.addRun(struct('member', names{k}, 'gamma', gamma, 'split', split, ...
            'cp', cylinderPressure(t, r, radii(k), gamma)), mesh=shape);
    end
end
study.close();

study = gamut.open('family.gamut');
member = study.values('member');
fprintf('%d runs on %d members of one topology\n', study.nRows, numel(unique(member)));
for name = study.describe('member').categories'
    first = find(member == name{1}, 1);
    if isempty(first), continue, end
    fprintf('  %s: first node at x = %.2f m\n', name{1}, study.mesh(row=first).points(1, 1));
end
fprintf('cp at the first node, run by run:%s\n', sprintf(' %.2f', study.values('cp', nodes=1)));
test = study.values('split') == "test";
fprintf('held out for testing: %d runs of %s\n', nnz(test), strjoin(unique(member(test)), ', '));
study.close();
