%SWEEP Write three runs to first.gamut, print what the file holds, and read one result.

% Values at the same position belong to the same run.
alpha = [0 2 4];
cl = [0 0.22 0.44];

study = gamut.create('first.gamut', source="example sweep", ...
    inputs=struct('alpha', struct('units', 'degree', 'role', 'condition')), ...
    results=struct('cl', '1'));
for k = 1:numel(alpha)
    study.addRun(struct('alpha', alpha(k), 'cl', cl(k)));
end
study.close();

study = gamut.open('first.gamut');
disp(study)
lift = study.values('cl');
study.close();

fprintf('cl: %s\n', strjoin(compose('%.2f', lift), ' '));
