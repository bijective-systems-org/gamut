%FAMILY A family of geometries that share one mesh topology.
%   Three cylinders of different radius, meshed with the same topology, so
%   node k is the same place on every member, each run at three
%   circulations. examples/03_geometry_family.py and the Julia, C++ and Rust
%   examples are the same program and print the same lines, but for its last
%   part. cylinderRing and cylinderPressure are beside this file.

names = {'slim', 'base', 'wide'};
radii = [0.8 1.0 1.2];
[base, cells] = cylinderRing();

study = gamut.create('family.gamut', 'writer', 'example family', 'mesh', 'shared', 'per', 'group:member', ...
    'coordinates', struct('units', 'm', 'axes', 2), ...
    'labels', struct('member', struct('role', 'group', 'categories', {names}), ...
                     'split', struct('role', 'split', 'categories', {{'train', 'test'}})), ...
    'generalisationGroup', 'member', ...
    'parameters', struct('gamma', struct('units', 'm2 s-1', 'role', 'condition')), ...
    'fields', struct('cp', struct('units', '1', 'at', 'node')));
cells = {cells{1}, cells{2} - 1, cells{3} - 1};     % setMesh counts from 0, as VTK does
study.setMesh([], cells, struct(), size(base, 1));
for k = 1:numel(names)
    [points, ~, t, r] = cylinderRing(radii(k));
    for gamma = [0 2 4]
        split = 'train';
        if strcmp(names{k}, 'wide'), split = 'test'; end
        study.addRun(struct('member', names{k}, 'gamma', gamma, 'split', split), ...
            'fields', struct('cp', cylinderPressure(t, r, radii(k), gamma)), 'points', points);
    end
end
study.close();

study = gamut.open('family.gamut');
member = study.values('member');
fprintf('%d runs on %d members of one topology\n', study.nRows, numel(unique(member)));
for name = study.describe('member').categories'
    first = find(member == name{1}, 1);
    fprintf('  %s: first node at x = %.2f m\n', name{1}, study.mesh(row=first).points(1, 1));
end
fprintf('cp at the first node, run by run:%s\n', sprintf(' %.2f', study.values('cp', nodes=1)));
test = study.values('split') == "test";
fprintf('held out for testing: %d runs of %s\n', nnz(test), strjoin(unique(member(test)), ', '));
study.close();
