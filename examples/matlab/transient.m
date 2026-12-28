%TRANSIENT Transient runs: every saved step is a row.
%   Two transient runs, each saved at 101 time steps. Time is an input with
%   the role time, and a group label says which run each step belongs to.
%   examples/05_time_series.py and the Julia, C++ and Rust examples are the
%   same program and print the same lines, but for its last part.

steps = linspace(0, 10, 101);
study = gamut.create('transient.gamut', source="example transient", ...
    labels=struct('run', 'group'), ...
    inputs=struct('t', struct('units', 's', 'role', 'time', 'runGroup', 'run'), ...
                  'speed', struct('units', 'm s-1', 'role', 'condition')), ...
    results=struct('cl', '1'));
runs = {'slow', 20; 'fast', 35};
for k = 1:size(runs, 1)
    [name, speed] = runs{k, :};
    frequency = 0.2 * speed / 10;                                   % shedding, Strouhal 0.2
    cl = 0.8 * sin(2 * pi * frequency * steps) .* (1 - exp(-steps));     % stands for the solver
    for i = 1:numel(steps)
        study.addRun(struct('run', name, 't', steps(i), 'speed', speed, 'cl', cl(i)));
    end
end
study.close();

study = gamut.open('transient.gamut');
run = study.values('run');
fprintf('%d rows, %d runs\n', study.nRows, numel(unique(run)));
fast = run == "fast";
t = study.values('t', rows=fast);
cl = study.values('cl', rows=fast);
[peak, k] = max(abs(cl));
fprintf('fast run: %d steps, peak |cl| %.2f at t = %.1f s\n', numel(t), peak, t(k));
study.close();
