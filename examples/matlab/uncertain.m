%UNCERTAIN Uncertainty and gradients beside the values they describe.
%   Each run stores a lift coefficient with its standard deviation and two
%   quantiles, and its derivative with respect to angle of attack. Each
%   names the result it describes, so a reader finds them without naming
%   conventions. examples/06_uncertainty_gradients.py and the Julia, C++ and
%   Rust examples are the same program and print the same lines.

study = gamut.create('uncertain.gamut', source="example ensemble", ...
    inputs=struct('alpha', struct('units', 'degree', 'role', 'condition')), ...
    results=struct('cl', '1', ...
        'cl_std', struct('units', '1', 'of', 'cl', 'statistic', 'std'), ...
        'cl_p05', struct('units', '1', 'of', 'cl', 'statistic', 'quantile', 'q', 0.05), ...
        'cl_p95', struct('units', '1', 'of', 'cl', 'statistic', 'quantile', 'q', 0.95), ...
        'dcl_dalpha', struct('units', 'degree-1', 'of', 'cl', 'withRespectTo', 'alpha')));
for alpha = linspace(0, 8, 9)
    cl = 0.11 * alpha;
    spread = 0.01 + 0.002 * alpha;
    study.addRun(struct('alpha', alpha, 'cl', cl, 'cl_std', spread, ...
        'cl_p05', cl - 1.645 * spread, 'cl_p95', cl + 1.645 * spread, 'dcl_dalpha', 0.11));
end
study.close();

study = gamut.open('uncertain.gamut');
for name = study.names('results')'
    relation = study.describe(name{1}).relation;
    if isempty(relation) || ~strcmp(relation.of, 'cl'), continue; end
    if strcmp(relation.statistic, 'std')
        fprintf('the std of cl: %s\n', name{1});
    elseif relation.q == 0.05
        p05 = name{1};
    elseif relation.q == 0.95
        p95 = name{1};
    else
        derivative = name{1};
    end
end
fprintf('its 0.05 and 0.95 quantiles: %s %s\n', p05, p95);
fprintf('its derivative with respect to alpha: %s\n', derivative);
low = study.values(p05);
high = study.values(p95);
fprintf('90%% band at 8 degrees: %.3f to %.3f\n', low(end), high(end));
study.close();
