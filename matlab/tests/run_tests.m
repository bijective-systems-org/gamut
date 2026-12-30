function run_tests()
% MATLAB tests of the Gamut wrapper over the shared core.  Run with
%   matlab -batch "addpath('<abs>/matlab/tests'); run_tests"
here = fileparts(mfilename('fullpath'));
addpath(fileparts(here), fullfile(fileparts(fileparts(here)), 'formats', 'gamut2', 'matlab'));   % both packages
tmp = tempname; mkdir(tmp);
cleanup = onCleanup(@() rmdir(tmp, 's'));
failures = 0; checks = 0;

    function ok(cond, what)
        checks = checks + 1;
        if ~cond
            failures = failures + 1;
            fprintf(2, 'FAIL: %s\n', what);
        end
    end

    function refuses(call, id, what)
        try
            call();
            ok(false, [what ' refused']);
        catch err
            ok(strcmp(err.identifier, id), [what ': ' err.identifier ' ' err.message]);
        end
    end

    function b = file_bytes(f)
        fid = fopen(f, 'r');
        b = fread(fid, inf, '*uint8');
        fclose(fid);
    end

% The gateway links the core by its major version's name (libgamut3,
% gamut3.dll), and the core it loaded reports that major version.
ok(strncmp(gamut_mex('version'), '3.', 2), 'the gateway calls a 3.x core');

% The C argument must carry the requested precision exactly.
for bits = {2^32 + 10, -2^32 + 3, 4.5, true, [2 3]}
    name = fullfile(tmp, 'precision.gamut');
    try
        gamut.create(name, 'writer', 't', ...
            'scalars', struct('p', struct('units', 'Pa', 'roundBits', bits{1})));
        ok(false, 'inexact round_bits refused');
    catch err
        ok(contains(err.message, 'round_bits') && ~isfile(name), 'round_bits refused before writing');
    end
end

% A table, one run at a time.
p = fullfile(tmp, 'polar.gamut');
s = gamut.create(p, 'writer', 'matlab tests', ...
    'parameters', struct('mach', struct('units', '1', 'role', 'condition'), 'alpha', 'degree'), ...
    'labels', struct('status', struct('role', 'status', 'categories', {{'converged', 'failed'}})), ...
    'scalars', struct('cl', '1', 'cd', '1'), 'constants', struct('s_ref', {{12.5, 'm2'}}));
for i = 1:5
    st = 'converged'; if i == 3, st = 'failed'; end
    s.addRun(struct('mach', 0.3 + 0.1 * (i - 1), 'alpha', i - 1, 'status', st, ...
        'cl', 0.1 * i, 'cd', single(0.01)));
end
s.close();
r = gamut.open(p);
ok(r.rowCount() == 5, 'row count');
ok(strcmp(r.type(), 'table'), 'type');
cl = r.getScalar('cl');
ok(isequal(size(cl), [5 1]) && abs(cl(2) - 0.2) < 1e-15, 'cl column');
ok(isa(r.getScalar('cd'), 'single'), 'cd kept single');
st = r.getLabel('status', 'rows', 3);
ok(strcmp(st{1}, 'failed'), 'label by 1-based row');
ok(isequal(r.select('mach > 0.45'), [3; 4; 5]), 'select 1-based');
ok(isequal(r.select('mach>0.45'), [3; 4; 5]), 'select without spaces');
c = r.categories('status');
ok(isequal(c(:)', {'converged', 'failed'}), 'category table');
ok(r.getConstant('s_ref') == 12.5, 'constant');
ids = r.getRowIds();
ok(isequal(ids', int64(0:4)), 'row ids 0-based values');
t = r.table();
ok(height(t) == 5 && any(strcmp(t.Properties.VariableNames, 'cl')), 'table');
r.close();
f = gamut.validate(p);
ok(numel(f) == 1 && strcmp(f(1).rule, 'W2'), 'validate: one W2');

% A shared mesh with fields; logical (row, node) order.
p = fullfile(tmp, 'sweep.gamut');
[X, Y] = meshgrid(0:2, 0:1);
pts = [X(:) Y(:)];        % 6 nodes, MATLAB column order of the grid
s = gamut.create(p, 'writer', 'matlab tests', 'mesh', 'shared', 'per', 'fixed', ...
    'coordinates', struct('units', 'm', 'axes', 2), 'parameters', struct('k', '1'), ...
    'fields', struct('pf', struct('units', 'Pa', 'at', 'node')));
s.setMesh(pts, {uint8([9 9]), [0 4 8], [0 2 3 1 2 4 5 3]});
P = reshape(1:18, 3, 6);  % 3 runs x 6 nodes
s.addRuns(struct('k', [1; 2; 3]), 'fields', struct('pf', P));
s.close();
r = gamut.open(p);
ok(isequal(r.getField('pf'), P), 'field round trip, run x node');
ok(isequal(r.getField('pf', 'rows', 2, 'nodes', [2 3]), P(2, [2 3])), 'field selection 1-based');
ok(isequal(r.getPoints(), pts), 'points');
[types, offsets, conn] = r.getCells();
ok(isequal(types', uint8([9 9])) && offsets(end) == 8 && conn(1) == 0, 'cells');
r.close();
rt = gamut.open(p, 'threads', 4);
ok(isequal(rt.getField('pf'), P), 'parallel read');
rt.close();

% Append in place.
s = gamut.open(p, 'mode', 'a');
s.addRun(struct('k', 4), 'fields', struct('pf', 100:105));
s.close();
r = gamut.open(p);
ok(r.rowCount() == 4 && isequal(r.getField('pf', 'rows', 4), 100:105), 'append');
r.close();

% How far each row lies outside its parameter's bounds, rows from 1, and
% the core's refusals: no bounds, not a parameter, a row that does not exist.
p = fullfile(tmp, 'bounds.gamut');
s = gamut.create(p, 'writer', 'matlab tests', ...
    'parameters', struct('x', struct('units', 'm', 'lower', 0, 'upper', 1), 'mach', '1'), ...
    'scalars', struct('cl', '1'));
s.addRuns(struct('x', [-0.5; 0; 0.25; 1; 1.5], 'mach', 0.5 * ones(5, 1), 'cl', zeros(5, 1)));
s.close();
r = gamut.open(p);
ok(isequal(r.outside('x'), [-0.5; 0; 0; 0; 0.5]), 'outside: below, on a bound, inside, above');
ok(isequal(r.outside('x', 'rows', [1 5]), [-0.5; 0.5]), 'outside: rows from 1');
for refusal = {{'mach', [], 'mach declares no bounds'}, {'cl', [], 'no parameter'}, ...
               {'x', 6, 'outside the 5 positions'}}
    [name, rows, says] = refusal{1}{:};
    try
        r.outside(name, 'rows', rows);
        ok(false, ['outside refused: ' says]);
    catch err
        ok(contains(err.message, says), ['outside refused: ' err.message]);
    end
end
r.close();

% Model files: no model type is built in.  A model of a type this session
% has not registered opens and is read; evaluating it is refused, naming
% the type, and leaves no answer behind.  Test types registered here, and
% removed when the tests end, evaluate.
ok(isempty(gamut.internal.registry('nearest')), 'no model type is built in');
mp = fullfile(tmp, 'linear_fit.gamut');
s = gamut.createModel(mp, 'writer', 'matlab tests', 'portionMarking', 'Example marking', ...
    'parameters', struct('alpha', struct('units', 'degree', 'lower', 0, 'upper', 10)), ...
    'scalars', struct('cl', struct('units', '1', 'model', 'fit', 'output', 'cl')));
fit = testmodels.Linear(); fit.A = 1; fit.B = 0.5; fit.Std = 0; fit.Input = 'alpha'; fit.Output = 'cl';
s.addModel('fit', fit, {'alpha'});
s.close();
ok(isempty(gamut.validate(mp)), 'a model file validates');
r = gamut.open(mp);
ok(strcmp(r.describe().portion_marking, 'Example marking'), 'portion marking read as written');
ok(strcmp(r.kind(), 'model') && strcmp(r.describe('models/fit').type, 'test_linear'), ...
    'a model of an unregistered type opens and is described');
numbers = r.modelNumbers('fit');
ok(numbers.a == 1 && numbers.b == 0.5 && strcmp(numbers.input, 'alpha'), ...
    'a model of an unregistered type has its numbers read');
r.close();
dst = fullfile(tmp, 'unregistered_answer.gamut');
try
    out = gamut.evaluate(mp, struct('alpha', 1), 'path', dst);
    out.close();
    ok(false, 'an unregistered type refused');
catch err
    ok(contains(err.message, '''test_linear''') && contains(err.message, 'not registered'), ...
        ['unregistered type: ' err.message]);
end
ok(~isfile(dst), 'a refused evaluation leaves no answer');
registrations = onCleanup(@() unregister({'test_linear', 'test.echo', 'test.passthrough', ...
    'example.polynomial'}));
gamut.registerModelType('testmodels.Linear');
gamut.registerModelType('testmodels.Echo');
gamut.registerModelType('testmodels.Passthrough');

% A refused close keeps the file open to fix and close again.
rp = fullfile(tmp, 'refused.gamut');
s = gamut.createModel(rp, 'writer', 'matlab tests', ...
    'parameters', struct('alpha', struct('units', 'degree', 'lower', 0, 'upper', 10)), ...
    'scalars', struct('cl', struct('units', '1', 'model', 'fit', 'output', 'cl')));
try
    s.close();
    ok(false, 'close without a model refused');
catch err
    ok(strcmp(err.identifier, 'gamut:E16'), ['refused close: ' err.identifier]);
end
s.addModel('fit', fit, {'alpha'});
s.close();
ok(isempty(gamut.validate(rp)), 'closed after the fix');
out = gamut.evaluate(mp, struct('alpha', [1; 4; 9]));
ok(isequal(out.getScalar('cl'), [1.5; 3; 5.5]), 'a registered type evaluated');
ok(isequal(out.getParameter('alpha'), [1; 4; 9]), 'inputs kept');
ok(strcmp(out.describe().portion_marking, 'Example marking'), 'portion marking copied into the answer');
tmpPath = out.Path;
out.close();
ok(~isfile(tmpPath), 'temporary evaluated file removed on close');
try
    gamut.evaluate(mp, struct('alpha', 1, 'typo', int64(9007199254740992) + int64(1)));
    ok(false, 'an unknown input is refused');
catch err
    ok(strcmp(err.identifier, 'gamut:E2'), ['an unknown input is refused by name: ' err.identifier]);
end
lastwarn('');
out = gamut.evaluate(mp, struct('alpha', [-2; 5; 12]));
[~, id] = lastwarn();
ok(strcmp(id, 'gamut:W4'), 'an input outside the domain warns');
ok(isequal(out.outside('alpha'), [-2; 0; 2]), 'the answer marks each input outside the domain');
out.close();

% With no input rows, the model must still return each requested quantity.
out = gamut.evaluate(mp, struct('alpha', zeros(0, 1)));
ok(isempty(out.getScalar('cl')), 'no rows evaluated to no values');
out.close();
sp = fullfile(tmp, 'echo_std.gamut');
s = gamut.createModel(sp, 'writer', 'matlab tests', ...
    'parameters', struct('alpha', struct('units', '1', 'lower', 0, 'upper', 1)), ...
    'scalars', struct('a', struct('units', '1', 'model', 'fit', 'output', 'answer'), ...
        'a_std', struct('units', '1', 'model', 'fit', 'output', 'answer', 'of', 'a', ...
                        'statistic', 'std')));
s.addModel('fit', testmodels.Echo(), {'alpha'});
s.close();
try
    out = gamut.evaluate(sp, struct('alpha', zeros(0, 1)));
    out.close();
    ok(false, 'an answer left out is refused');
catch err
    ok(contains(err.message, 'gave no std for answer'), ['an answer left out: ' err.message]);
end

% A nearest table is data like any other: written with the ranks its layout
% needs (MATLAB cannot tell a one-element array from a number; the gateway
% keeps them), checked by the core as data, and never computed.
np = fullfile(tmp, 'nearest.gamut');
table1 = struct('columns', {{'alpha'}}, 'lower', 0, 'upper', 10, 'x', [0; 5; 10], ...
    'outputs', struct('cl', [0.1; 0.5; 1.0]));
s = gamut.createModel(np, 'writer', 'matlab tests', ...
    'parameters', struct('alpha', struct('units', 'degree', 'lower', 0, 'upper', 10)), ...
    'scalars', struct('cl', struct('units', '1', 'model', 'fit', 'output', 'cl')));
table1.note = 'calibration A';
table1.source = struct('revision', int64(7));
s.addModel('fit', testmodels.Stored('nearest', table1), {'alpha'});
s.close();
ok(isempty(gamut.validate(np)), 'a nearest table of one column validates');
r = gamut.open(np);
numbers = r.modelNumbers('fit');
r.close();
ok(isequal(numbers.x, [0; 5; 10]) && isequal(numbers.lower, 0) && isequal(numbers.columns, {'alpha'}), ...
    'a nearest table reads back');
ok(isfield(numbers, 'note') && strcmp(numbers.note, table1.note) && ...
    isfield(numbers, 'source') && isequal(numbers.source, table1.source), ...
    'a nearest table keeps application data alongside its columns');
bad = fullfile(tmp, 'nearest_bad.gamut');
s = gamut.createModel(bad, 'writer', 'matlab tests', ...
    'parameters', struct('alpha', struct('units', 'degree', 'lower', 0, 'upper', 10)), ...
    'scalars', struct('cl', struct('units', '1', 'model', 'fit', 'output', 'cl')));
try
    s.addModel('fit', testmodels.Stored('nearest', setfield(table1, 'x', [0 5 10])), {'alpha'}); %#ok<SFLD>
    ok(false, 'a nearest table given columns x points refused');
catch err
    ok(strcmp(err.identifier, 'gamut:E17') && contains(err.message, 'x is points x columns'), ...
        ['a nearest table given columns x points: ' err.message]);
end
s.abandon(true);
ok(~isfile(bad), 'the refused model file is removed');
dst = fullfile(tmp, 'nearest_answer.gamut');
try
    out = gamut.evaluate(np, struct('alpha', 1), 'path', dst);
    out.close();
    ok(false, 'a nearest table is not computed');
catch err
    ok(contains(err.message, '''nearest''') && contains(err.message, 'not registered'), ...
        ['a nearest table evaluated: ' err.message]);
end
ok(~isfile(dst), 'the refused nearest evaluation leaves no answer');

lp = fullfile(tmp, 'linear.gamut');
s = gamut.createModel(lp, 'writer', 'matlab tests', ...
    'parameters', struct('x', struct('units', 'm', 'lower', -1, 'upper', 1)), ...
    'scalars', struct('y', struct('units', '1', 'model', 'lin', 'output', 'y'), ...
        'y_std', struct('units', '1', 'model', 'lin', 'output', 'y', 'of', 'y', ...
                        'statistic', 'std'), ...
        'y_p90', struct('units', '1', 'model', 'lin', 'output', 'y', 'of', 'y', ...
                        'statistic', 'quantile', 'q', 0.9), ...
        'dy_dx', struct('units', 'm-1', 'model', 'lin', 'output', 'y', 'of', 'y', ...
                        'withRespectTo', 'x')));
lin = testmodels.Linear(); lin.A = 1; lin.B = 2; lin.Std = 0.25; lin.Input = 'x'; lin.Output = 'y';
s.addModel('lin', lin, {'x'});
s.close();
ep = fullfile(tmp, 'evaluated.gamut');
out = gamut.evaluate(lp, struct('x', [0; 0.5]), 'path', ep);
ok(isequal(out.getScalar('y'), [1; 2]) && isequal(out.getScalar('y_std'), [0.25; 0.25]), ...
    'plug-in values and std');
ok(max(abs(out.getScalar('y_p90') - [1.2; 2.2])) < 1e-12, 'plug-in quantile, from a containers.Map');
ok(isequal(out.getScalar('dy_dx'), [2; 2]), 'plug-in derivative');
rel = out.related('y');
ok(strcmp(rel.std, 'y_std') && isequal(rel.quantiles.keys(), {0.9}) && strcmp(rel.quantiles(0.9), 'y_p90') ...
    && strcmp(rel.derivatives('x'), 'dy_dx') && isempty(rel.vector), 'related reads what describes y');
out.close();
ok(isfile(ep) && isempty(gamut.validate(ep)), 'evaluated file kept and valid');

% Copies between files: append, extract, writeCopy.
ca = fullfile(tmp, 'ca.gamut'); cb = fullfile(tmp, 'cb.gamut'); ce = fullfile(tmp, 'ce.gamut');
cw = fullfile(tmp, 'cw.gamut');
s = gamut.create(ca, 'writer', 'w', 'parameters', struct('x', 'm'), ...
    'labels', struct('case', 'categorical'));
s.addRuns(struct('x', [1; 2], 'case', {{'p'; 'q'}}));
s.close();
s = gamut.create(cb, 'writer', 'w', 'parameters', struct('x', 'm'), ...
    'labels', struct('case', 'categorical'));
s.addRuns(struct('x', [3; 4], 'case', {{'r'; 'p'}}));
s.close();
ok(gamut.append(ca, cb) == 2, 'append returns the rows added');
gamut.extract(ca, ce, [2 4]);
r = gamut.open(ce);
ok(isequal(r.getRowIds(), [1; 3]) && isequal(r.getLabel('case'), {'q'; 'p'}), 'extract keeps ids');
r.close();
gamut.writeCopy(ca, cw);
r = gamut.open(cw); q = gamut.open(ca);
ok(strcmp(r.describe().file_id, q.describe().file_id) && isequal(r.getParameter('x'), [1; 2; 3; 4]), ...
    'writeCopy keeps identity and values');
ok(~isfield(r.describe(), 'portion_marking'), 'no marking unless set');
r.close(); q.close();
mm = fullfile(tmp, 'marked.gamut'); me = fullfile(tmp, 'marked_part.gamut'); mw = fullfile(tmp, 'marked_copy.gamut');
s = gamut.create(mm, 'writer', 't', 'parameters', struct('x', 'm'), 'portionMarking', 'Example marking');
s.addRuns(struct('x', [1; 2]));
s.close();
gamut.extract(mm, me, 2);
gamut.writeCopy(mm, mw);
for p = {mm, me, mw}
    r = gamut.open(p{1});
    ok(strcmp(r.describe().portion_marking, 'Example marking'), ['portion marking kept in ' p{1}]);
    r.close();
end
try
    gamut.append(ca, ca);
    ok(false, 'append to itself refused');
catch err
    ok(startsWith(err.identifier, 'gamut:'), 'append to itself refused');
end
ok(gamut.append(ce, {cw, cb}) == 6, 'append takes several files at once');
ok(gamut.append(ce, [string(cb) string(cw)]) == 6, 'append takes a string array of files');
try
    gamut.append(ce, {cb, cb});
    ok(false, 'a file given twice refused');
catch err
    ok(contains(err.message, 'source 2 of 2'), 'a file given twice refused, by name');
end

% A marked source into an unmarked file is refused (E27) and the file left
% as it was; 'Marking' states the result's.  The notice on opening a marked
% file is the warning gamut:marking, once per file, its % kept as text.
mu = fullfile(tmp, 'unmarked.gamut'); mp = fullfile(tmp, 'percent.gamut');
s = gamut.create(mu, 'writer', 't', 'parameters', struct('x', 'm'));
s.addRuns(struct('x', [3; 4]));
s.close();
s = gamut.create(mp, 'writer', 't', 'parameters', struct('x', 'm'), 'portionMarking', 'PLACEHOLDER 100% %s');
s.addRuns(struct('x', 5));
s.close();
before = file_bytes(mu);
try
    gamut.append(mu, mm);
    ok(false, 'a marked source refused');
catch err
    ok(strcmp(err.identifier, 'gamut:E27'), 'a marked source refused (E27)');
end
ok(isequal(before, file_bytes(mu)), 'a refused append leaves the file as it was');
ok(gamut.append(mu, mm, 'Marking', 'PLACEHOLDER-B') == 2, 'a stated marking appends');
r = gamut.open(mu);
ok(strcmp(r.describe().portion_marking, 'PLACEHOLDER-B'), 'the stated marking kept');
r.close();
try
    gamut.append(mu, mm, 'Marking', '');
    ok(false, 'an empty stated marking refused');
catch err
    ok(strcmp(err.identifier, 'gamut:error'), 'an empty stated marking refused');
end
gamut_mex('marking_notice');
lastwarn('');
r = gamut.open(mp); r.close();
[msg, id] = lastwarn;
ok(strcmp(id, 'gamut:marking') && contains(msg, sprintf('\nPLACEHOLDER 100%% %%s\n')), ...
    'the notice is the warning gamut:marking');
lastwarn('');
r = gamut.open(mp); r.close();
ok(isempty(lastwarn), 'the notice comes once per file');
gamut_mex('marking_notice');
state = warning('off', 'gamut:marking');
shown = evalc('r = gamut.open(mp); r.close();');   % lastwarn is set even for a warning off
ok(isempty(shown), 'warning off turns the notice off');
warning(state);
% A notice made an error is raised at the top of the call, after the core
% has returned: the open fails with gamut:marking and closes what it
% opened, and the file opens again once the warning is a warning.
gamut_mex('marking_notice');
state = warning('error', 'gamut:marking');
locked = mislocked('gamut_mex');
try
    r = gamut.open(mp);
    r.close();
    ok(false, 'a notice made an error is raised');
catch err
    ok(strcmp(err.identifier, 'gamut:marking') && contains(err.message, 'PLACEHOLDER 100% %s'), ...
        'a notice made an error is raised as gamut:marking');
end
ok(mislocked('gamut_mex') == locked, 'the file the failed open opened is closed');
% A call that changes a file is not undone or hidden by it: the append is
% made and returns its rows, and the notice is printed.
ma = fullfile(tmp, 'marked_again.gamut');
s = gamut.create(ma, 'writer', 't', 'parameters', struct('x', 'm'), 'portionMarking', 'PLACEHOLDER 100% %s');
s.addRuns(struct('x', 6));
s.close();
gamut_mex('marking_notice');
n = 0;   % declared: run_tests has nested functions, so eval cannot add a variable
printed = evalc('n = gamut.append(mp, ma);');
ok(n == 1 && contains(printed, 'PLACEHOLDER 100% %s'), 'an append is made, its notice printed');
warning(state);
r = gamut.open(mp);
ok(r.rowCount() == 2, 'the file opens once the notice is a warning again, the run appended');
r.close();

% Errors carry their rule.
try
    gamut.create(fullfile(tmp, 'bad.gamut'), 'writer', 'w', 'parameters', struct('x', 'm//s'));
    ok(false, 'bad units refused');
catch err
    ok(strcmp(err.identifier, 'gamut:E7'), ['bad units identifier: ' err.identifier]);
end
% In a mesh file too, a declaration error is its own, and the half-made
% file is removed.
bad = fullfile(tmp, 'badmesh.gamut');
try
    gamut.create(bad, 'writer', 'w', 'mesh', 'shared', 'per', 'fixed', ...
        'coordinates', struct('units', 'm', 'axes', 2), ...
        'fields', struct('q', struct('units', 'm//s', 'at', 'node')));
    ok(false, 'bad field units refused');
catch err
    ok(strcmp(err.identifier, 'gamut:E7'), ['mesh file bad units identifier: ' err.identifier]);
    ok(~isfile(bad), 'half-declared mesh file removed');
end
try
    r = gamut.open(p); r.close(); r.getField('pf');
    ok(false, 'closed file refused');
catch err
    ok(contains(err.message, 'closed') || strcmp(err.identifier, 'gamut:usage'), 'closed handle');
end

% A table, as readtable gives one, adds its rows as runs, and a study's own
% table (labels as categorical) adds them again.
p = fullfile(tmp, 'from_table.gamut');
runs = table([0; 2; 4], {'converged'; 'converged'; 'failed'}, [0; 0.22; NaN], ...
    'VariableNames', {'alpha', 'status', 'cl'});
w = gamut.create(p, 'writer', 'tests', 'parameters', struct('alpha', 'degree'), ...
    'labels', struct('status', struct('role', 'status', 'categories', {{'converged', 'failed'}})), ...
    'scalars', struct('cl', '1'));
ids = w.addRuns(runs);
ok(isequal(ids(:), [0; 1; 2]), 'a table adds its rows');
w.close();
r = gamut.open(p);
back = r.table();
r.close();
w = gamut.open(p, 'mode', 'a');
w.addRuns(back);
w.close();
r = gamut.open(p);
ok(r.rowCount() == 6 && isequal(cellstr(r.getLabel('status')), ...
    {'converged'; 'converged'; 'failed'; 'converged'; 'converged'; 'failed'}), 'a study''s table adds again');
r.close();

% One struct per run becomes a table's rows: numbers, names and arrays.
p = fullfile(tmp, 'from_structs.gamut');
wall = [300 310 320; 330 340 350; 360 370 380];
names = {'converged', 'failed', 'converged'};
for k = 1:3
    runs_given(k).alpha = k; %#ok<AGROW>
    runs_given(k).status = names{k}; %#ok<AGROW>
    runs_given(k).wall = wall(k, :); %#ok<AGROW>
end
w = gamut.create(p, 'writer', 'tests', 'parameters', struct('alpha', 'degree'), ...
    'labels', struct('status', 'status'), 'arrays', struct('wall', struct('units', 'K', 'length', 3)));
w.addRuns(struct2table(runs_given));
w.addRuns(table(4, "failed", [1 2 3], 'VariableNames', {'alpha', 'status', 'wall'}));
w.close();
r = gamut.open(p);
ok(isequal(r.getParameter('alpha'), [1; 2; 3; 4]) && isequal(r.getArray('wall'), [wall; 1 2 3]) && ...
    isequal(r.getLabel('status'), [names(:); {'failed'}]), 'struct2table adds one struct per run');
r.close();
o = gamut.evaluate(fullfile(tmp, 'linear_fit.gamut'), table([1; 9], 'VariableNames', {'alpha'}));
ok(isequal(o.getScalar('cl'), [1.5; 5.5]), 'a table of inputs evaluates');
o.close();

% Row ids past 2^53 and up to intmax come back from addRun and addRuns as
% int64, exactly the ids written: one per run, as a row (1 x 0 for none).
% MATLAB's own HDF5 sets the closed file's last id; an append continues.
one = int64(1);
big = int64(2)^53;
p = fullfile(tmp, 'large_ids.gamut');
w = gamut.create(p, 'writer', 'tests', 'parameters', struct('x', 'm'));
w.addRuns(struct('x', [1; 2]));
w.close();
h5write(p, '/row', [big - one; big], 1, 2);
w = gamut.open(p, 'mode', 'a');
id = w.addRun(struct('x', 3));
ids = w.addRuns(struct('x', [4; 5]));
none = w.addRuns(struct('x', zeros(0, 1)));
w.close();
ok(isa(id, 'int64') && isscalar(id) && id == big + one, 'addRun returns an id past 2^53 exactly');
ok(isa(ids, 'int64') && isequal(size(ids), [1 2]) && all(ids == big + int64([2 3])), ...
    'addRuns returns ids past 2^53 exactly, as a row');
ok(isa(none, 'int64') && isequal(size(none), [1 0]), 'an empty batch returns no ids, as int64');
ok(isequal(h5read(p, '/row'), [big - one; big; id; ids(:)]), 'the ids returned past 2^53 are on disk');
delete(p);
p = fullfile(tmp, 'last_id.gamut');
w = gamut.create(p, 'writer', 'tests', 'parameters', struct('x', 'm'));
w.addRun(struct('x', 1));
w.close();
top = intmax('int64');
h5write(p, '/row', top - one, 1, 1);
w = gamut.open(p, 'mode', 'a');
ids = w.addRuns(struct('x', 2));
w.close();
ok(isa(ids, 'int64') && isscalar(ids) && ids == top, 'addRuns returns intmax exactly');
ok(isequal(h5read(p, '/row'), [top - one; top]), 'intmax returned is on disk');
delete(p);

% Cell offsets of the wrong length are refused before the core reads them,
% and a mesh without per is the core's refusal, as in every language.
p = fullfile(tmp, 'short_offsets.gamut');
w = gamut.create(p, 'writer', 'tests', 'mesh', 'shared', 'per', 'fixed', ...
    'coordinates', struct('units', 'm', 'axes', 2), 'parameters', struct('k', '1'));
try
    w.setMesh([0 0; 1 0; 0 1], {5, 0, [0 1 2]});
    ok(false, 'short offsets refused');
catch err
    ok(strcmp(err.identifier, 'gamut:E5'), 'short offsets refused');
end
w.abandon(true);
try
    gamut.create(fullfile(tmp, 'no_per.gamut'), 'writer', 'tests', 'mesh', 'shared');
    ok(false, 'a mesh without per refused');
catch err
    ok(strcmp(err.identifier, 'gamut:E6'), 'a mesh without per refused');
end

for bound = {struct('units', '1', 'lower', 0), struct('units', '1', 'upper', 1)}
    try
        gamut.create(fullfile(tmp, 'one_bound.gamut'), 'writer', 'tests', ...
            'parameters', struct('x', bound{1}));
        ok(false, 'one bound refused');
    catch err
        ok(strcmp(err.identifier, 'gamut:E16'), 'one bound refused');
    end
end

% A value that cannot be stored as given is refused, never cut down to a
% part of it: MATLAB hands the gateway a complex array's real part alone.
p = fullfile(tmp, 'as_given.gamut');
tri = [0 0; 1 0; 0 1];
one_cell = {uint8(5), [0 3], [0 1 2]};
w = gamut.create(p, 'writer', 'tests', 'mesh', 'shared', 'per', 'run', ...
    'coordinates', struct('units', 'm', 'axes', 2), 'parameters', struct('a', '1'), ...
    'scalars', struct('y', '1'), 'fields', struct('p', 'Pa'));
w.setMesh([], one_cell, struct(), 3);
refuses(@() w.addRun(struct('a', 1, 'y', 3 + 2i), 'fields', struct('p', [1 2 3]), 'points', tri), ...
    'gamut:E4', 'a complex scalar');
refuses(@() w.addRuns(struct('a', [1; 2], 'y', [1 + 2i; 3 + 4i])), 'gamut:E4', 'a complex column');
refuses(@() w.addRuns(struct('a', int32([1; 2]), 'y', complex(int32([1; 3]), int32([2; 4])))), ...
    'gamut:E4', 'a complex integer column');
refuses(@() w.addRun(struct('a', 1, 'y', 1), 'fields', struct('p', [1 2 3] * 1i), 'points', tri), ...
    'gamut:E4', 'a complex field');
refuses(@() w.addRun(struct('a', 1, 'y', 1), 'fields', struct('p', [1 2 3]), 'points', tri + 2i), ...
    'gamut:E4', 'complex points');
refuses(@() w.setNote('z', 1 + 2i), 'gamut:E4', 'a complex note');
refuses(@() w.setNote('z', complex(int64(1), int64(2))), 'gamut:E4', 'a complex integer note');
w.addRun(struct('a', 1, 'y', 3), 'fields', struct('p', [1 2 3]), 'points', tri);
w.addRun(struct('a', 2, 'y', 4), 'fields', struct('p', [4 5 6]), 'points', tri + 1);
w.close();
w = gamut.open(p, 'mode', 'a');
refuses(@() w.addRun(struct('a', 3, 'y', 5), 'cells', {uint8(5), int64([0 3]), int64([0 1 2])}), ...
    'gamut:error', 'cells without points');
w.abandon(false);
r = gamut.open(p);
ok(isequal(r.getField('p'), [1 2 3; 4 5 6]), 'the study takes real values after a refusal');
refuses(@() r.getScalar('y', 'rows', 1 + 2i), 'gamut:usage', 'a complex position');
% The points of several rows are not the first row's.
refuses(@() r.getPoints([1 2]), 'gamut:usage', 'the points of two rows');
ok(isequal(r.getPoints(2), tri + 1), 'the points of one row');
r.close();
bad = fullfile(tmp, 'not_as_given.gamut');
for value = {3 + 4i, complex(int32(3), int32(4))}
    refuses(@() gamut.create(bad, 'writer', 'tests', 'constants', struct('k', {{value{1}, 'm'}})), ...
        'gamut:E4', 'a complex constant');
end
refuses(@() gamut.create(bad, 'writer', 'tests', ...
    'parameters', struct('a', struct('units', '1', 'lower', 1i, 'upper', 2))), 'gamut:E4', 'a complex bound');
ok(~isfile(bad), 'a refused declaration leaves no file');
m = gamut.createModel(bad, 'writer', 'tests', ...
    'parameters', struct('a', struct('units', '1', 'lower', 0, 'upper', 1)), ...
    'scalars', struct('y', struct('units', '1', 'model', 'fit', 'output', 'y')));
for value = {1 + 2i, [1 + 2i, 3 - 1i], [1 2; 3 4] + 1i, complex(int64(1), int64(2))}
    refuses(@() m.addModel('fit', testmodels.Stored('test_stored', struct('v', value{1})), {'a'}), ...
        'gamut:E18', 'complex model data');
end
% So is text that is not one row, or holds the character that ends a C string.
for value = {['ab'; 'cd'], ['a' char(0) 'b'], {['a'; 'b'], 'c'}, {['a' char(0) 'b'], 'c'}}
    refuses(@() m.addModel('fit', testmodels.Stored('test_stored', struct('v', value)), {'a'}), ...
        'gamut:usage', 'model text that is not one row of text');
end
refuses(@() m.addModel('fit', testmodels.Stored('test_stored', struct('v', {{'a', 'b'; 'c', 'd'}})), {'a'}), ...
    'gamut:E18', 'a text matrix in model data');
m.abandon(true);
refuses(@() gamut.create(bad, 'writer', 'tests', ...
    'labels', struct('g', struct('role', 'categorical', 'categories', ['ab'; 'cd']))), ...
    'gamut:usage', 'categories as a char matrix');
refuses(@() gamut.create(bad, 'writer', 'tests', 'title', ['ab' char(0) 'cd']), 'gamut:usage', 'a title holding a NUL');
w = gamut.create(bad, 'writer', 'tests', 'parameters', struct('a', '1'), 'labels', struct('g', 'categorical'));
refuses(@() w.addRuns(struct('a', [1; 2], 'g', {{['A' char(0) '1']; ['A' char(0) '2']}})), ...
    'gamut:usage', 'labels holding a NUL');
refuses(@() w.addRuns(struct('a', [1; 2], 'g', {{['x'; 'y']; 'z'}})), 'gamut:usage', 'a label of two rows');
w.abandon(true);

% A missing label is refused, and is no category called '<undefined>'.
undefined = categorical([1; NaN; 2], [1 2], {'A', 'B'});
w = gamut.create(bad, 'writer', 'tests', 'parameters', struct('a', '1'), 'labels', struct('g', 'categorical'));
refuses(@() w.addRuns(struct('a', [1; 2; 3], 'g', undefined)), 'gamut:E5', 'an undefined categorical label');
w.addRuns(struct('a', [1; 2], 'g', categorical([2; 1], [1 2], {'A', 'B'})));
w.close();
r = gamut.open(bad);
ok(isequal(r.getLabel('g'), {'B'; 'A'}), 'a categorical with every label is taken');
r.close();
delete(bad);
m = gamut.createModel(bad, 'writer', 'tests', ...
    'parameters', struct('a', struct('units', '1', 'lower', 0, 'upper', 9)), ...
    'labels', struct('g', struct('role', 'categorical', 'categories', {{'A', 'B', '<undefined>'}})), ...
    'scalars', struct('y', struct('units', '1', 'model', 'fit', 'output', 'y')));
m.addModel('fit', testmodels.Stored('test_stored', struct('v', 1)), {'a', 'g'});
m.close();
refuses(@() gamut.evaluate(bad, struct('a', [1; 2; 3], 'g', undefined)), 'gamut:E5', ...
    'an undefined categorical label to evaluate');
delete(bad);
% One struct per run is a struct array, of which s.(name) reads the first
% alone, and single braces inside struct() make one: refused wherever one
% struct is meant.
w = gamut.create(bad, 'writer', 'tests', 'mesh', 'shared', 'per', 'run', ...
    'coordinates', struct('units', 'm', 'axes', 2), 'parameters', struct('a', '1'), ...
    'labels', struct('g', 'categorical'), 'fields', struct('p', 'Pa'));
w.setMesh([], one_cell, struct(), 3);
each = struct('a', {1, 2, 3}, 'g', {'A', 'B', 'A'});
refuses(@() w.addRuns(each), 'gamut:usage', 'addRuns of one struct per run');
refuses(@() w.addRun(each), 'gamut:usage', 'addRun of several structs');
refuses(@() w.addRuns(struct('a', [1; 2], 'g', {'A', 'B'})), 'gamut:usage', 'names in single braces');
refuses(@() w.addRun(struct('a', 1, 'g', 'A'), 'fields', struct('p', {1, 2, 3}), 'points', tri), ...
    'gamut:usage', 'fields in single braces');
refuses(@() w.addRuns(struct('a', 1, 'g', 'A'), 'fields', struct('p', {1, 2, 3}), 'points', {tri}), ...
    'gamut:usage', 'fields of many runs in single braces');
refuses(@() w.addRun(struct('a', 1, 'g', 'A'), 'fields', struct('p', [1 2 3]), 'points', tri, ...
    'cells', [0 1 2]), 'gamut:usage', 'cells as one matrix');
w.addRuns(struct('a', 1, 'g', 'A'), 'fields', struct('p', [1 2 3]), 'points', {tri});
w.close();
r = gamut.open(bad);
ok(r.rowCount() == 1 && isequal(r.getLabel('g'), {'A'}), 'addRuns takes text as one name');
r.close();
delete(bad);
two = struct('role', 'status', 'categories', {'converged', 'failed'});
for given = {{'labels', struct('g', two)}, {'constants', struct('k', {12.5, 'N'})}, ...
             {'constants', struct('k', 12.5)}, {'parameters', struct('a', {'1', 'm'})}, ...
             {'parameters', struct('a', struct('units', {'1', 'm'}))}, ...
             {'meshLabels', struct('zone', struct('at', 'cell', 'categories', {'a', 'b'}))}}
    refuses(@() gamut.create(bad, 'writer', 'tests', given{1}{:}), 'gamut:usage', ...
        ['a declaration that is no single one: ' given{1}{1}]);
end
for given = {{'parameters', struct('a', struct('role', 'design'))}, ...
             {'scalars', struct('a', struct('vector', 'v'))}, ...
             {'mesh', 'shared', 'per', 'fixed', 'coordinates', struct('axes', 2)}}
    refuses(@() gamut.create(bad, 'writer', 'tests', given{1}{:}), 'gamut:E7', 'units left out');
end
refuses(@() gamut.evaluate(fullfile(tmp, 'linear_fit.gamut'), struct('alpha', {1, 2})), 'gamut:usage', ...
    'inputs as one struct per row');
refuses(@() gamut.create(bad, 'writer', 'tests', 'labels', struct('g', struct('categories', {}))), 'gamut:usage', ...
    'an empty struct array that has fields');
% struct([]), MATLAB's own empty struct, says that nothing is given.
none = struct([]);
w = gamut.create(bad, 'writer', 'tests', 'parameters', struct('a', '1'), 'labels', none, 'arrays', none, ...
    'constants', none, 'scalars', none, 'fields', none, 'meshLabels', none, 'precision', none);
w.addRun(struct('a', 1), 'fields', none, 'meshLabels', none);
w.addRuns(struct('a', [2; 3]), 'fields', none);
w.close();
r = gamut.open(bad);
ok(isequal(r.getParameter('a'), [1; 2; 3]), 'struct([]) where nothing is given');
r.close();
delete(bad);
% A column that is empty or of another length is refused by its own name;
% it never decides how many runs there are.
w = gamut.create(bad, 'writer', 'tests', 'parameters', struct('m', '1'), 'scalars', struct('y', '1', 'z', '1'), ...
    'labels', struct('g', 'categorical'));
g = {{'A'; 'B'; 'A'}};
for given = {{struct('m', [1; 2; 3], 'g', g, 'y', [4; 5; 6], 'z', []), 'z'}, ...
             {struct('z', [], 'm', [1; 2; 3], 'g', g, 'y', [4; 5; 6]), 'z'}, ...
             {struct('m', [1; 2; 3], 'g', g, 'y', 7), 'y'}, {struct('m', [1; 2; 3], 'g', {{}}), 'g'}, ...
             {struct('m', [1; 2], 'g', {{'A'; 'B'}}, 'y', uint16([1; 2])), 'y'}, ...
             {struct('m', [1; 2], 'g', {{1; 2}}), 'g'}}
    try
        w.addRuns(given{1}{1});
        ok(false, 'a column of no or other values refused');
    catch err
        ok(contains(err.message, [given{1}{2} ': ']), ['the odd column named: ' err.message]);
    end
end
refuses(@() w.addRuns(struct()), 'gamut:E5', 'a batch without columns');
w.close();
r = gamut.open(bad);
ok(r.rowCount() == 0, 'the refused batches added nothing');
r.close();
delete(bad);
% One geometry per run for a group's members too: a list of another length
% pairs them wrongly.
w = gamut.create(bad, 'writer', 'tests', 'mesh', 'shared', 'per', 'group:g', ...
    'coordinates', struct('units', 'm', 'axes', 2), 'parameters', struct('a', '1'), 'labels', struct('g', 'group'));
w.setMesh([], one_cell, struct(), 3);
members = struct('a', [1; 2; 3], 'g', {{'A'; 'A'; 'B'}});
for given = {{tri, tri, tri + 1, tri + 2}, {tri, tri}, {tri}}
    refuses(@() w.addRuns(members, 'points', given{1}), 'gamut:E5', 'geometries that are not one per run');
end
w.addRuns(members, 'points', {tri, [], tri + 1});
w.addRuns(members);
w.close();
r = gamut.open(bad);
ok(isequal(r.getPoints(2), tri) && isequal(r.getPoints(6), tri + 1), 'a member''s points, given once');
r.close();
delete(bad);
% Values on a grid, runs x nx x ny, would reach other sites than addRun's
% nx x ny gives them: refused, and one row per run taken.
w = gamut.create(bad, 'writer', 'tests', 'mesh', 'shared', 'per', 'fixed', ...
    'coordinates', struct('units', 'm', 'axes', 2), 'parameters', struct('a', '1'), ...
    'arrays', struct('v', struct('units', '1', 'length', 6)), 'fields', struct('p', 'Pa'));
[gx, gy] = ndgrid(0:1, 0:2);
w.setMesh([gx(:) gy(:)], {uint8(1), [0 1], 0});
on_grid = zeros(2, 2, 3);
for k = 1:2, on_grid(k, :, :) = 100 * k + gx + 10 * gy; end
in_rows = reshape(on_grid, 2, []);
refuses(@() w.addRuns(struct('a', [1; 2], 'v', in_rows), 'fields', struct('p', on_grid)), 'gamut:E5', ...
    'a field given runs x nx x ny');
refuses(@() w.addRuns(struct('a', [1; 2], 'v', on_grid), 'fields', struct('p', in_rows)), 'gamut:E5', ...
    'an array given runs x nx x ny');
w.addRuns(struct('a', [1; 2], 'v', in_rows), 'fields', struct('p', in_rows));
w.addRuns(struct('a', [3; 4], 'v', in_rows), 'fields', struct('p', reshape(in_rows, 2, 1, 6)));
w.addRun(struct('a', 5, 'v', in_rows(1, :)), 'fields', struct('p', squeeze(on_grid(1, :, :))));
w.close();
r = gamut.open(bad);
ok(isequal(r.getField('p'), in_rows([1 2 1 2 1], :)) && isequal(r.getArray('v'), in_rows([1 2 1 2 1], :)), ...
    'each run''s values in the order of the sites');
% An option the call has no use for is refused, not ignored.
for call = {@() r.getParameter('a', 'nodes', 1), @() r.outside('a', 'cells', 1)}
    try
        call{1}();
        ok(false, 'a choice of sites where there are none refused');
    catch err
        ok(contains(lower(err.message), 'nodes') || contains(lower(err.message), 'cells'), ...
            ['the option named: ' err.message]);
    end
end
r.close();
refuses(@() gamut.open(bad, 'threads', 1.5), 'gamut:usage', 'a fraction of a thread');
delete(bad);
refuses(@() gamut.create(bad, 'writer', 'tests', 'scalars', struct('y', '1'), 'precision', 'single'), 'gamut:usage', ...
    'one precision for every name');
w = gamut.create(bad, 'writer', 'tests', 'mesh', 'shared', 'per', 'run', ...
    'coordinates', struct('units', 'm', 'axes', 2), 'parameters', struct('a', '1'), ...
    'meshLabels', struct('zone', struct('at', 'node')));
refuses(@() w.setMesh([], one_cell), 'gamut:usage', 'a mesh with neither points nor nNodes');
w.setMesh([], one_cell, struct('zone', [0 1 1]), 3);
refuses(@() w.addRuns(struct('a', 1), 'points', tri), 'gamut:usage', 'points of many runs as one matrix');
refuses(@() w.addRuns(struct('a', [1; 2]), 'points', {tri, tri}, 'meshLabels', struct('zone', [1 1 1])), ...
    'gamut:usage', 'mesh labels of many runs as one struct');
w.abandon(true);
% An append left open whose runs cannot get into the file, as another program
% replaced it, warns when MATLAB clears it, unless close has said so.
for closed = [false true]
    newer = [bad '.new'];
    for file = {bad, newer}
        w = gamut.create(file{1}, 'writer', 'tests', 'parameters', struct('a', '1'));
        w.addRun(struct('a', numel(file{1})));
        w.close();
    end
    w = gamut.open(bad, 'mode', 'a');
    w.addRun(struct('a', 2));
    movefile(newer, bad);
    lastwarn('', '');
    quiet = warning('off', 'gamut:notAdded');
    if closed, refuses(@() w.close(), 'gamut:error', 'closing an append whose file was replaced'); end
    delete(w);
    warning(quiet);
    [said, id] = lastwarn();
    kept = dir([bad '.appended-*']);
    ok(numel(kept) == 1, 'the added runs are kept beside the file');
    if closed
        ok(isempty(said), 'an append whose error was given says nothing more');
    else
        ok(strcmp(id, 'gamut:notAdded') && contains(said, kept(1).name), ['the copy named: ' said]);
    end
    delete(fullfile(tmp, kept(1).name));
    delete(bad);
end
% 'precision' applies to parameters and arrays as to results, and a fraction
% of an axis or of a node is refused.
w = gamut.create(bad, 'writer', 'tests', 'parameters', struct('seed', '1', 'a', struct('units', '1', 'dtype', 'int64')), ...
    'arrays', struct('counts', struct('units', '1', 'length', 2)), 'scalars', struct('y', '1'), ...
    'precision', struct('seed', 'int64', 'counts', 'int64', 'y', 'float32'));
w.addRun(struct('seed', int64(2)^53 + 1, 'a', int64(1), 'counts', int64([1 2]), 'y', 0.5));
w.close();
r = gamut.open(bad);
ok(isequal(cellfun(@(n) r.describe(n).dtype, {'seed', 'a', 'counts', 'y'}, 'UniformOutput', false), ...
    {'int64', 'int64', 'int64', 'float32'}), 'precision of parameters, arrays and scalars');
ok(r.getParameter('seed') == int64(2)^53 + 1, 'an int64 parameter named in precision is exact');
r.close();
delete(bad);
for axes_given = {2.9, NaN, [2 2]}
    refuses(@() gamut.create(bad, 'writer', 'tests', 'mesh', 'shared', 'per', 'run', ...
        'coordinates', struct('units', 'm', 'axes', axes_given{1})), 'gamut:usage', 'axes not a whole number');
end
w = gamut.create(bad, 'writer', 'tests', 'mesh', 'shared', 'per', 'run', ...
    'coordinates', struct('units', 'm', 'axes', int32(2)), 'parameters', struct('a', '1'));
refuses(@() w.setMesh([], one_cell, struct(), 3.9), 'gamut:usage', 'a fraction of a node');
w.abandon(true);
% The spellings of the other languages are refused, not ignored.
for given = {{'parameters', 'run_group', 'g'}, {'scalars', 'round_bits', 4}, {'fields', 'with_respect_to', 'a'}}
    refuses(@() gamut.create(bad, 'writer', 'tests', ...
        given{1}{1}, struct('x', struct('units', '1', given{1}{2}, given{1}{3}))), 'gamut:usage', given{1}{2});
end
% A getter reads what its name says: no value is rounded or cut to fit it.
w = gamut.create(bad, 'writer', 'tests', 'mesh', 'shared', 'per', 'fixed', ...
    'coordinates', struct('units', 'm', 'axes', 2), 'parameters', struct('n', struct('units', '1', 'dtype', 'int64')), ...
    'meshLabels', struct('zone', 'node'), 'scalars', struct('y', '1'), 'fields', struct('p', 'Pa'));   % text says where
w.setMesh(tri, one_cell, struct('zone', [7 8 9]));
w.addRuns(struct('n', int64(2)^53 + int64([0; 1]), 'y', [1.5; NaN]), 'fields', struct('p', [1.5 2.5 3.5; 4 5 6]));
w.close();
r = gamut.open(bad);
zone = r.getMeshLabel('zone');
ok(isequal(zone(:)', int64([7 8 9])), 'a mesh label by its getter');
refuses(@() r.getScalar('y', 'rows', 'y > 1'), 'gamut:usage', 'a condition where positions belong');
refuses(@() gamut.extract(bad, [bad '.part'], 'y > 1'), 'gamut:usage', 'extract by a condition');
for name = {'y', 'p', 'n'}
    refuses(@() r.getMeshLabel(name{1}), 'gamut:usage', 'a name that is no mesh label');
end
ok(r.getScalar('n', 'rows', 1) == 2^53, 'an exact integer read as a scalar');
refuses(@() r.getScalar('n'), 'gamut:E4', 'an integer past 2^53 read as a scalar');
r.close();
delete(bad);
w = gamut.create(bad, 'writer', 'tests', 'constants', struct('k', {{int64(2)^53 + 1, '1'}}));
w.close();
r = gamut.open(bad);
try
    r.getScalar('k');
    ok(false, 'a constant past 2^53 read as a scalar refused');
catch err
    ok(contains(err.message, 'getConstant'), ['a constant past 2^53 read as a scalar: ' err.message]);
end
r.close();
delete(bad);
% Every value of an array counts, and NULs that pad a name are not part of it.
w = gamut.create(bad, 'writer', 'tests', 'parameters', struct('a', '1'), 'title', ['ab' char([0 0])], ...
    'arrays', struct('m', struct('units', '1', 'length', 2, 'dtype', 'int64')));
w.addRuns(struct('a', [1; 2], 'm', [int64([1 2]); int64(3), int64(2)^53 + int64(1)]));
w.close();
r = gamut.open(bad);
refuses(@() r.getScalar('m'), 'gamut:E4', 'an array with one integer past 2^53 read as a scalar');
d = r.describe();
ok(strcmp(d.title, 'ab'), 'a title padded with NULs');
r.close();
delete(bad);
% A handle left from a closed file means no other, though the core may give
% the next file the same address.
handles = zeros(1, 3, 'uint64');
for k = 1:3
    r = gamut.open(ca);
    handles(k) = r.Handle;
    r.close();
end
ok(numel(unique(handles)) == 3, 'a handle is never given twice');
r = gamut.open(ca);
refuses(@() gamut_mex('info', handles(3), 'kind'), 'gamut:usage', 'the handle of a closed file');
refuses(@() gamut_mex('close', handles(3)), 'gamut:usage', 'closing the handle of a closed file');
ok(r.rowCount() == 4, 'the open file is untouched');
r.close();
try
    r.rowCount();
    ok(false, 'a closed study refused');
catch err
    ok(contains(err.message, 'the study is not open'), ['a closed study: ' err.message]);
end
% A name that is no constant is refused with the call that reads it, and of
% two results that describe one in the same way, both are named.
w = gamut.create(bad, 'writer', 'tests', 'parameters', struct('a', '1'), 'constants', struct('k', {{2.5, 'm'}}), ...
    'scalars', struct('cl', '1', 'cl_model', struct('units', '1', 'of', 'cl', 'statistic', 'std'), ...
        'cl_noise', struct('units', '1', 'of', 'cl', 'statistic', 'std')));
w.addRuns(struct('a', [1; 2], 'cl', [1; 2], 'cl_model', [3; 4], 'cl_noise', [5; 6]));
w.close();
r = gamut.open(bad);
ok(r.getConstant('k') == 2.5, 'a constant by its getter');
for given = {{'a', 'getParameter'}, {'cl', 'getScalar'}}
    try
        r.getConstant(given{1}{1});
        ok(false, 'a name that is no constant refused');
    catch err
        ok(strcmp(err.identifier, 'gamut:usage') && contains(err.message, given{1}{2}), ...
            ['a name that is no constant: ' err.message]);
    end
end
lastwarn('');
rel = r.related('cl');
[msg, id] = lastwarn();
ok(strcmp(id, 'gamut:related') && contains(msg, 'cl_model') && contains(msg, 'cl_noise') && ...
    strcmp(rel.std, 'cl_noise'), ['two standard deviations of one result: ' msg]);
lastwarn('');
r.related('cl_model');
ok(isempty(lastwarn()), 'no warning without two');
r.close();
delete(bad);
refuses(@() gamut.evaluate(fullfile(tmp, 'linear_fit.gamut'), [1; 2]), 'gamut:usage', 'inputs without names');
% MATLAB only: a string array and its missing element.
w = gamut.create(bad, 'writer', 'tests', 'parameters', struct('a', '1'), 'labels', struct('g', 'categorical'));
refuses(@() w.addRuns(struct('a', [1; 2], 'g', ["A"; missing])), 'gamut:E5', 'a missing string label');
refuses(@() w.addRun(struct('a', 1, 'g', string(missing))), 'gamut:E5', 'one missing string label');
w.addRun(struct('a', 1, 'g', "A"));
w.abandon(true);
shared = @(tmp, ok, ~) check_shared_calls(tmp, ok);
frames = @(tmp, ok, ~) check_frames(tmp, ok);
for check = {@check_strings, @check_unset, @check_unicode, @check_tables, @check_saved, shared, frames}
    try
        check{1}(tmp, @ok, @refuses);
    catch err
        ok(false, [func2str(check{1}) ' ran to its end: ' err.identifier ' ' err.message]);
    end
end
ok(registered_after_clear_all(), 'a registered model type outlives clear all');

% The examples in examples/matlab run, and those of the guide write valid
% files; the README's sweep, and the same file read with ncread, print its
% line. With EXAMPLE_OUTPUT naming a folder, what each prints is kept there
% for `python python/tests/_pages.py matlab FOLDER`, which holds it to the
% pages that show it. The examples call cylinderRing and cylinderPressure,
% beside them.
examples = fullfile(fileparts(fileparts(here)), 'examples', 'matlab');
if isfile(fullfile(examples, 'one_mesh.m'))
    exampleDir = fullfile(tmp, 'examples'); mkdir(exampleDir);
    addpath(examples);
    unpath = onCleanup(@() rmpath(examples));
    for example = {'run_table', 'polar'; 'family', 'family'; 'refinement', 'refinement'; ...
                   'transient', 'transient'; 'uncertain', 'uncertain'; 'models', 'lift_model'; ...
                   'parts', 'parts'; 'combining', 'converged'; 'missing', 'brackets'; 'forces', 'forces'; ...
                   'frames', 'wing'}'
        folder = fullfile(exampleDir, example{1}); mkdir(folder);    % each its own: they share names
        run_example(fullfile(examples, [example{1} '.m']), folder);
        found = gamut.validate(fullfile(folder, [example{2} '.gamut']));
        ok(isempty(found) || ~any(startsWith({found.rule}, 'E')), ...
            sprintf('the MATLAB example %s writes a valid file', example{1}));
    end
    run_example(fullfile(examples, 'one_mesh.m'), exampleDir);
    ok(isempty(gamut.validate(fullfile(exampleDir, 'cylinder.gamut'))), ...
        'the MATLAB example writes a valid file');
    firstFile = fileread(fullfile(fileparts(fileparts(here)), 'docs', 'first-file.md'));
    line = regexp(firstFile, '^cl: [^\r\n]*', 'match', 'once', 'lineanchors');
    prints = @(out) ~isempty(line) && any(strcmp(splitlines(string(out)), line));
    ok(prints(run_example(fullfile(examples, 'sweep.m'), exampleDir)), ...
        'the MATLAB sweep prints the First file result');
    ok(prints(run_example(fullfile(examples, 'read_with_ncread.m'), exampleDir)), ...
        'ncread reads the sweep alike');

    % The model examples/07_models.py fitted in Python, evaluated here with
    % the MATLAB class of its type: the folder MODEL_FILES names holds the
    % files that script wrote (CI writes them before this suite runs).
    models = getenv('MODEL_FILES');
    if isempty(models)
        fprintf(['the model example was not run: set MODEL_FILES to a folder where ' ...
            'examples/07_models.py ran\n']);
    else
        copyfile(fullfile(models, 'lift_model.gamut'), exampleDir);
        copyfile(fullfile(examples, 'Polynomial.m'), exampleDir);
        models = fileread(fullfile(fileparts(fileparts(here)), 'docs', 'guide', '07-models.md'));
        line = regexp(models, '^the model''s lift at 2.2[^\r\n]*', 'match', 'once', 'lineanchors');
        printed = splitlines(string(run_example(fullfile(examples, 'evaluate_model.m'), exampleDir)));
        ok(~isempty(line) && any(strcmp(printed, line)), ...
            'MATLAB evaluates the model fitted in Python and prints the models page''s line');
        page = fileread(fullfile(fileparts(fileparts(here)), 'docs', 'reference', 'matlab.md'));
        marks = regexp(page, 'degrees outside the fitted range:[^\r\n]*', 'match', 'once');
        ok(~isempty(marks) && any(strcmp(printed, marks)), ...
            'the answer marks the angle outside the fitted range as the MATLAB page shows');
        % The same class saves a model fitted in MATLAB: its coefficients
        % are stored as a vector, as numpy.polyfit's are.
        back = cd(exampleDir);
        mp = fullfile(exampleDir, 'lift_matlab.gamut');
        alpha = (0:2:10)';
        s = gamut.createModel(mp, 'writer', 'matlab tests', ...
            'parameters', struct('alpha', struct('units', 'degree', 'lower', 0, 'upper', 10)), ...
            'scalars', struct('cl', struct('units', '1', 'model', 'fit', 'output', 'cl')));
        s.addModel('fit', Polynomial(polyfit(alpha, 0.11 * alpha, 2)), {'alpha'});
        s.close();
        r = gamut.open(mp);
        numbers = r.modelNumbers('fit');
        r.close();
        ok(isequal(size(numbers.coefficients), [3 1]), 'MATLAB-fitted coefficients stored as a vector');
        out = gamut.evaluate(mp, struct('alpha', [2.2; 7.9]));
        ok(max(abs(out.getScalar('cl') - [0.242; 0.869])) < 1e-12, 'MATLAB-fitted model evaluates');
        out.close();
        cd(back);
    end
end

% A field given nodes x runs, a refused threads value, compression off,
% and one member given two geometries in a batch.
p = fullfile(tmp, 'refusals.gamut');
cells = {uint8([9 9]), [0 4 8], [0 2 3 1 2 4 5 3]};
s = gamut.create(p, 'writer', 'matlab tests', 'mesh', 'shared', 'per', 'fixed', ...
    'coordinates', struct('units', 'm', 'axes', 2), 'parameters', struct('k', '1'), ...
    'fields', struct('pf', struct('units', 'Pa', 'at', 'node')), 'compression', false);
s.setMesh(pts, cells);
try
    s.addRuns(struct('k', [1; 2; 3]), 'fields', struct('pf', P'));
    ok(false, 'a field given nodes x runs refused');
catch err
    ok(contains(err.message, 'first axis has 6 entries but the batch has 3 runs'), ...
        ['transposed field: ' err.message]);
end
s.addRuns(struct('k', [1; 2; 3]), 'fields', struct('pf', P));
s.close();
r = gamut.open(p);
ok(isequal(r.getField('pf'), P), 'a file written with compression off reads back');
r.close();
try
    gamut.open(p, 'threads', 0);
    ok(false, 'threads 0 refused');
catch err
    ok(contains(err.message, 'threads'), ['threads 0: ' err.message]);
end
s = gamut.open(p, 'mode', 'a');      % the refused open left no handle behind
s.addRuns(struct('k', 4), 'fields', struct('pf', P(1, :)));
s.close();
fp = fullfile(tmp, 'members.gamut');
s = gamut.create(fp, 'writer', 'matlab tests', 'mesh', 'shared', 'per', 'group:member', ...
    'coordinates', struct('units', 'm', 'axes', 2), 'parameters', struct('k', '1'), ...
    'labels', struct('member', 'group'));
s.setMesh([], cells, struct(), 6);
try
    s.addRuns(struct('k', [1; 2], 'member', {{'a'; 'a'}}), 'points', {pts, 2 * pts});
    ok(false, 'one member given two geometries refused');
catch err
    ok(contains(err.message, 'two different geometries'), ['two geometries: ' err.message]);
end
s.addRuns(struct('k', [1; 2], 'member', {{'a'; 'a'}}), 'points', {pts, pts});
s.close();
cp = fullfile(tmp, 'changing.gamut');
s = gamut.create(cp, 'writer', 'matlab tests', 'mesh', 'changing', 'per', 'run', ...
    'coordinates', struct('units', 'm', 'axes', 2), 'parameters', struct('k', '1'), ...
    'fields', struct('q', struct('units', '1', 'at', 'node')));
s.addRun(struct('k', 1), 'fields', struct('q', (1:6)'), 'points', pts, 'cells', cells);
s.close();
r = gamut.open(cp);
q = r.getField('q', 'rows', 1);
ok(isequal(q(:), (1:6)'), 'a changing mesh takes a field as a column');
r.close();

% Strings as text, integer classes for cells, and a gateway kept loaded while a
% study is open.
sp = fullfile(tmp, 'strings.gamut');
s = gamut.create(string(sp), 'writer', "matlab tests", 'mesh', "shared", 'per', "fixed", ...
    'coordinates', struct('units', "m", 'axes', 2), 'parameters', struct('k', "1"), ...
    'fields', struct('pf', struct('units', "Pa", 'at', "node")));
s.setMesh(pts, {uint8([9 9]), int32([0 4 8]), int32([0 2 3 1 2 4 5 3])});
s.addRuns(struct('k', [1; 2; 3]), 'fields', struct("pf", P));
s.close();
r = gamut.open(string(sp));
ok(isequal(r.getField("pf"), P), 'a string path and name read like char ones');
[types, offsets] = r.getCells();
ok(isequal(double(offsets(:))', [0 4 8]), 'int32 offsets reach the file');
clear mex
ok(isequal(r.getField("pf", 'rows', 1), P(1, :)), 'an open study survives clear mex');
r.close();
% The gateway itself reads integers by class (the M layer converts first).
dp = fullfile(tmp, 'direct.gamut');
d = gamut.create(dp, 'writer', 'matlab tests', 'mesh', 'shared', 'per', 'fixed', ...
    'coordinates', struct('units', 'm', 'axes', 2), 'parameters', struct('k', '1'));
for bad = {{uint64(2)^63, 'out of range'}, {[0 4.5 8], 'whole numbers'}, {sparse([0 4 8]), 'sparse'}}
    gamut_mex('geometry_begin', d.Handle);
    gamut_mex('geometry_points', d.Handle, pts);
    try
        gamut_mex('geometry_cells', d.Handle, uint8([9 9]), bad{1}{1}, int64([0 2 3 1 2 4 5 3]));
        ok(false, ['refused offsets: ' bad{1}{2}]);
    catch err
        ok(contains(err.message, bad{1}{2}), ['refused offsets: ' err.message]);
    end
end
gamut_mex('geometry_begin', d.Handle);
% Points are counted by their own elements: three axes of 2 x 2 x 3 are not 2 x 2.
try
    gamut_mex('geometry_points', d.Handle, reshape(1:12, [2, 2, 3]));
    ok(false, 'points of three axes refused');
catch err
    ok(strcmp(err.identifier, 'gamut:E5'), ['points of three axes: ' err.message]);
end
gamut_mex('geometry_points', d.Handle, pts);
gamut_mex('geometry_cells', d.Handle, uint8([9 9]), single([0 4 8]), int16([0 2 3 1 2 4 5 3]));
gamut_mex('set_mesh', d.Handle);
d.addRun(struct('k', 1));
d.setNote('author', "Alice");
d.setNote('big', uint64(2)^62 + 1);             % any integer class is an integer note
try
    d.setNote('huge', intmax('uint64'));
    ok(false, 'a uint64 note above int64 refused');
catch err
    ok(strcmp(err.identifier, 'gamut:E4'), ['uint64 note: ' err.message]);
end
try
    gamut_mex('set_note', d.Handle, 'n', int64([]));
    ok(false, 'an empty int64 note refused');
catch err
    ok(contains(err.message, 'one number'), ['empty int64 note: ' err.message]);
end
d.close();
big = h5readatt(dp, '/notes', 'big');
ok(isa(big, 'int64') && big == int64(2)^62 + 1, 'a uint64 note is stored as int64, exactly');
r = gamut.open(dp);
[~, offsets, conn] = r.getCells();
ok(isequal(double(offsets(:))', [0 4 8]) && isequal(double(conn(:))', [0 2 3 1 2 4 5 3]), ...
    'single offsets and int16 connectivity are read by their class');
r.close();

% [] selects nothing and ':' everything, so a select that matched nothing
% reads nothing; integer arguments reach the gateway in their own class.
r = gamut.open(p);
none = r.select('k > 99');
ok(isempty(none), 'a select matching nothing is empty');
ok(isempty(r.getParameter('k', 'rows', none)), 'reading the rows of an empty select reads none');
ok(numel(r.getParameter('k', 'rows', ':')) == numel(r.getParameter('k')) && numel(r.getParameter('k')) == 4, ...
    "':' and no rows read every row");
r.close();
wp = fullfile(tmp, 'wide_codes.gamut');
w = gamut.create(wp, 'writer', 'matlab tests', 'mesh', 'changing', 'per', 'run', ...
    'coordinates', struct('units', 'm', 'axes', 2), 'parameters', struct('k', '1'), ...
    'meshLabels', struct('zone', struct('at', 'cell')));
w.addRun(struct('k', 1), 'points', pts, 'cells', {int64(cells{1}), int64(cells{2}), int64(cells{3})}, ...
    'meshLabels', struct('zone', int64([2147483647; 1])));
w.close();
r = gamut.open(wp);
z = r.getMeshLabel('zone', 1);
ok(isequal(double(z(:))', [2147483647 1]), 'int64 cells and mesh-label codes pass through unconverted');
r.close();
% ':' as char or string is every position; nodes and cells are taken as
% given; extract takes ':' or nothing for every row.
r = gamut.open(p);
ok(isequal(size(r.getField('pf', 'rows', 1, 'nodes', ":")), [1 6]), 'nodes ":" is every node');
ok(isempty(r.getField('pf', 'rows', 1, 'nodes', [])), 'nodes [] is no nodes');
r.close();
r = gamut.open(fullfile(tmp, 'sweep.gamut'));
ok(isequal(r.getPoints(":"), r.getPoints()), 'getPoints(":") is the fixed points');
ok(isequal(size(r.getPoints([])), [0 2]), 'getPoints([]) is no points, with the file''s two axes');
r.close();
try
    r = gamut.open(p);
    r.getField('pf', 'rows', 1, 'nodes', ":", 'cells', []);
    ok(false, 'nodes and cells together refused');
catch err
    ok(contains(err.message, 'not both'), ['nodes and cells: ' err.message]);
end
r.close();
try
    r = gamut.open(p);
    r.getField('pf', 'rows', 1, 'cells', 1);
    ok(false, 'cells on a node field refused');
catch err
    ok(contains(err.message, 'pf is a node field: choose its sites with nodes, not cells'), ...
        ['cells on a node field: ' err.message]);
end
r.close();
r = gamut.open(p);
try
    r.getField('k', 'nodes', ':');
    ok(true, 'a parameter with nodes is left to the core');
catch err
    ok(~contains(err.message, 'choose its sites'), ['a parameter with nodes: ' err.message]);
end
r.close();
xp = fullfile(tmp, 'extracted.gamut');
gamut.extract(p, xp);
r = gamut.open(xp); ok(r.rowCount() == 4, 'extract without rows takes every row'); r.close();
xa = fullfile(tmp, 'extracted_all.gamut');
gamut.extract(p, xa, ":");
r = gamut.open(xa); ok(r.rowCount() == 4, 'extract with ":" takes every row'); r.close();
xn = fullfile(tmp, 'extracted_none.gamut');
gamut.extract(p, xn, []);
r = gamut.open(xn); ok(r.rowCount() == 0, 'extract with [] takes no rows'); r.close();
% An int64 model input takes whole numbers in its range, here as singles,
% and refuses fractions, infinities, values past int64, logicals, complex
% and sparse inputs: int64() would round or saturate them silently.
ip = fullfile(tmp, 'int64_model.gamut');
s = gamut.createModel(ip, 'writer', 'matlab tests', ...
    'parameters', struct('n', struct('units', '1', 'dtype', 'int64', 'lower', 0, 'upper', 10)), ...
    'scalars', struct('y', struct('units', '1', 'model', 'fit', 'output', 'y')));
counted = testmodels.Linear(); counted.A = 0.5; counted.B = 1; counted.Std = 0;
counted.Input = 'n'; counted.Output = 'y';
s.addModel('fit', counted, {'n'});
s.close();
out = gamut.evaluate(ip, struct('n', single([2; 8])));
ok(isequal(out.getScalar('y'), [2.5; 8.5]), 'whole singles evaluate an int64 input');
ok(isequal(out.getParameter('n'), int64([2; 8])), 'an int64 input kept as int64');
out.close();
for bad = {2.5, Inf, 2^63, uint64(2)^63, true, 3 + 2i, sparse(3)}
    try
        o = gamut.evaluate(ip, struct('n', bad{1}));
        o.close();
        ok(false, sprintf('int64 input %s (%s) refused', num2str(full(bad{1})), class(bad{1})));
    catch err
        ok(strcmp(err.identifier, 'gamut:E4'), ['int64 input: ' err.message]);
    end
end
% A float64 model input takes integer classes, and refuses an integer that
% double() would round.
o = gamut.evaluate(fullfile(tmp, 'linear_fit.gamut'), struct('alpha', int32([1; 9])));
ok(isequal(o.getParameter('alpha'), [1; 9]) && isequal(o.getScalar('cl'), [1.5; 5.5]), ...
    'an int32 input to a float64 model input evaluates');
o.close();
try
    o = gamut.evaluate(fullfile(tmp, 'linear_fit.gamut'), struct('alpha', int64(2)^53 + 1));
    o.close();
    ok(false, 'an integer past 2^53 refused for a float64 input');
catch err
    ok(strcmp(err.identifier, 'gamut:E4'), ['integer past 2^53: ' err.message]);
end
% Arrays: a fixed number of values per run, written as runs x length,
% read back by run and by value, and read by a model, rows first.
ap = fullfile(tmp, 'arrays.gamut');
s = gamut.create(ap, 'writer', 'matlab tests', 'parameters', struct('mach', '1'), ...
    'arrays', struct('wall', struct('units', 'K', 'length', 3, 'role', 'condition', ...
                                    'lower', 200, 'upper', 400), ...
                     'plies', struct('units', '1', 'length', 2, 'dtype', 'int64')), ...
    'scalars', struct('q', 'W m-2'));
ok(s.addRun(struct('mach', 0.5, 'wall', [300 310 320], 'plies', int64([4 5]), 'q', 1)) == 0, ...
    'an array''s run as a row of its values');
ok(isequal(s.addRuns(struct('mach', [0.6; 0.7], 'wall', [330 340 350; 150 300 450], ...
    'plies', int64([6 7; 8 9]), 'q', [2; 3])), [1 2]), 'arrays as runs x length');
try
    s.addRuns(struct('mach', [0.6; 0.7], 'wall', [1 2; 3 4; 5 6], 'plies', int64([6 7; 8 9]), ...
        'q', [2; 3]));
    ok(false, 'an array given length x runs refused');
catch err
    ok(contains(err.message, 'first axis'), ['an array given length x runs: ' err.message]);
end
s.close();
s = gamut.open(ap);
ok(isequal(sort(s.names('arrays')), {'plies'; 'wall'}) || isequal(sort(s.names('arrays')), {'plies', 'wall'}), ...
    'arrays named');
ok(strcmp(s.describe('wall').length, '3'), 'an array''s length described');
ok(isequal(s.getArray('wall'), [300 310 320; 330 340 350; 150 300 450]), 'an array read runs x length');
ok(isequal(s.getArray('wall', 'rows', 3, 'values', [1 3]), [150 450]), 'an array read by run and value');
ok(isequal(s.getArray('plies'), int64([4 5; 6 7; 8 9])), 'an int64 array read as int64');
ok(isequal(s.outside('wall'), [0 0 0; 0 0 0; -50 0 50]), 'outside per value of an array');
s.close();
r = gamut.validate(ap);
ok(numel(r) == 1 && strcmp(r(1).rule, 'W4'), 'an array outside its bounds is W4 only');
amp = fullfile(tmp, 'array_model.gamut');
s = gamut.createModel(amp, 'writer', 'matlab tests', ...
    'parameters', struct('mach', struct('units', '1', 'lower', 0, 'upper', 1)), ...
    'arrays', struct('wall', struct('units', 'K', 'length', 3, 'lower', 200, 'upper', 400)), ...
    'scalars', struct('q', struct('units', 'K', 'model', 'fit', 'output', 'answer')));
s.addModel('fit', testmodels.Echo(), {'mach', 'wall'});
s.close();
ok(isempty(gamut.validate(amp)), 'a model reading an array validates');
wall = [310 310 310; 390 390 500; 350 360 370];
lastwarn('');
w = warning('off', 'gamut:W4');
o = gamut.evaluate(amp, struct('mach', [0.5; 0.5; 0.5], 'wall', wall));
warning(w);
ok(isequal(o.getScalar('q'), [310; 500; 370]), 'a model reads an array rows x length');
ok(isequal(o.getArray('wall'), wall), 'the answer keeps the array');
o.close();
o = gamut.evaluate(amp, struct('mach', 0.5, 'wall', [300 320 330]));
ok(isequal(o.getScalar('q'), 330), 'one row of an array is one row of its values');
o.close();
refuses(@() gamut.evaluate(amp, struct('mach', [0.5; 0.5], 'wall', ['300'; '320'])), 'gamut:E4', ...
    'text for an array input');
refuses(@() gamut.evaluate(amp, struct('mach', '0.5', 'wall', [300 320 330])), 'gamut:E4', ...
    'text for a parameter input');
refuses(@() gamut.evaluate(amp, struct('mach', [0.5; 0.5], 'wall', 300 * ones(2, 3, 2))), 'gamut:E5', ...
    'an array input of three axes');
% An int64 array input, given as doubles: every value is checked, not a column's.
iap = fullfile(tmp, 'int64_array_model.gamut');
s = gamut.createModel(iap, 'writer', 'matlab tests', ...
    'parameters', struct('mach', struct('units', '1', 'lower', 0, 'upper', 1)), ...
    'arrays', struct('wall', struct('units', '1', 'length', 3, 'dtype', 'int64', 'lower', 0, 'upper', 9)), ...
    'scalars', struct('q', struct('units', '1', 'model', 'fit', 'output', 'answer')));
s.addModel('fit', testmodels.Echo(), {'mach', 'wall'});
s.close();
o = gamut.evaluate(iap, struct('mach', [0.5; 0.5], 'wall', [1 2 3; 4 5 6]));
ok(isequal(o.getArray('wall'), int64([1 2 3; 4 5 6])), 'whole doubles fill an int64 array input');
o.close();
for bad = {[1.5 2 3; 4 5 6], [NaN 2 3; 4 5 6], [1 2 3; 4 5 2^63], uint64([1 2 3; 4 5 2^63])}
    refuses(@() gamut.evaluate(iap, struct('mach', [0.5; 0.5], 'wall', bad{1})), 'gamut:E4', ...
        'a value an int64 array input cannot hold');
end
% One run whose first column is an array; the empty cells of a list.
p1 = fullfile(tmp, 'array_first.gamut');
s = gamut.create(p1, 'writer', 'matlab tests', 'parameters', struct('m', '1'), ...
    'arrays', struct('u', struct('units', '1', 'length', 3)));
s.addRuns(struct('u', [1 2 3], 'm', 0.5));
s.addRuns(struct('u', [4 5 6; 7 8 9], 'm', [1; 2]), 'cells', cell(2, 1));
s.close();
% One run whose columns are all arrays, in a file created and in one opened again.
p2 = fullfile(tmp, 'arrays_only.gamut');
s = gamut.create(p2, 'writer', 'matlab tests', 'arrays', struct('u', struct('units', '1', 'length', 3)));
s.addRuns(struct('u', [1 2 3]));
s.close();
s = gamut.open(p2, 'mode', 'a');
s.addRuns(struct('u', [4 5 6]));
s.addRuns(struct('u', [7 8 9; 10 11 12]));
s.close();
o = gamut.open(p2);
ok(isequal(o.getArray('u'), [1 2 3; 4 5 6; 7 8 9; 10 11 12]), 'runs whose columns are all arrays');
o.close();
o = gamut.open(p1);
ok(isequal(o.getArray('u'), [1 2 3; 4 5 6; 7 8 9]), 'an array column given first');
o.close();
% A model's vectors come back as columns, of which a row is warned.
rp = fullfile(tmp, 'row_vector.gamut');
s = gamut.createModel(rp, 'writer', 'matlab tests', ...
    'parameters', struct('a', struct('units', '1', 'lower', 0, 'upper', 1)), ...
    'scalars', struct('y', struct('units', '1', 'model', 'fit', 'output', 'y')));
refuses(@() s.addModel('fit', testmodels.Fixed(struct('n', int8([0 3]))), {'a'}), 'gamut:usage', ...
    'int8 model numbers, which a file holds as booleans');
lastwarn('');
s.addModel('fit', testmodels.Fixed(struct('mu', [1 2 3], 'sd', [1; 2; 3])), {'a'});
[~, id] = lastwarn();
s.close();
ok(strcmp(id, 'gamut:rowVector'), 'a row vector in a model is warned of');
o = gamut.open(rp);
n = o.modelNumbers('fit');
ok(isequal(n.mu, [1; 2; 3]) && isequal(n.sd, [1; 2; 3]), 'a model''s vectors come back as columns');
o.close();
% A field answer is rows x sites (MATLAB drops the trailing 1); sites x
% rows is refused and leaves no answer behind.
[X, Y] = meshgrid(0:3, 0:1);
wall = [310 320 330; 340 350 360];                % two rows x three cells
for layout = {'rows first', 'sites first'}
    fp = fullfile(tmp, [strrep(layout{1}, ' ', '_') '.gamut']);
    s = gamut.createModel(fp, 'writer', 'matlab tests', 'mesh', 'shared', 'per', 'fixed', ...
        'coordinates', struct('units', 'm', 'axes', 2), ...
        'arrays', struct('wall', struct('units', 'K', 'length', 3, 'lower', 200, 'upper', 400)), ...
        'fields', struct('t', struct('units', 'K', 'at', 'cell', 'model', 'fit', 'output', 't')));
    s.setMesh([X(:) Y(:)], {uint8([9 9 9]), [0 4 8 12], [0 2 3 1 2 4 5 3 4 6 7 5]});
    passthrough = testmodels.Passthrough(); passthrough.Input = 'wall'; passthrough.Layout = layout{1};
    s.addModel('fit', passthrough, {'wall'});
    s.close();
end
ok(isempty(gamut.validate(fullfile(tmp, 'rows_first.gamut'))), 'a model answering a field validates');
o = gamut.evaluate(fullfile(tmp, 'rows_first.gamut'), struct('wall', wall));
ok(isequal(o.getField('t'), wall), 'a field answer read back rows x sites');
o.close();
dst = fullfile(tmp, 'sites_first_answer.gamut');
try
    o = gamut.evaluate(fullfile(tmp, 'sites_first.gamut'), struct('wall', wall), 'path', dst);
    o.close();
    ok(false, 'a field answer given sites x rows refused');
catch err
    ok(strcmp(err.identifier, 'gamut:E5'), ['a field answer given sites x rows: ' err.message]);
end
ok(~isfile(dst), 'a refused field answer leaves no answer');
% Given coordinates are rows x nodes x axes (with one axis MATLAB drops the
% trailing 1); the same values nodes x rows x axes are refused, not read
% rows first.
for n = [2 1]
    cp = fullfile(tmp, sprintf('coordinates_%d.gamut', n));
    s = gamut.createModel(cp, 'writer', 'matlab tests', 'mesh', 'shared', 'per', 'fixed', ...
        'coordinates', struct('units', 'm', 'axes', n), ...
        'parameters', struct('alpha', struct('units', '1', 'lower', 0, 'upper', 10)), ...
        'scalars', struct('a', struct('units', '1', 'model', 'fit', 'output', 'answer')));
    s.setMesh(eye(2, n), {uint8(3), [0 2], [0 1]});
    s.addModel('fit', testmodels.Echo(), {'alpha'});
    s.close();
end
C = permute(reshape(0:11, 2, 2, 3), [3 2 1]);      % 3 x 2 x 2, every value differs
o = gamut.evaluate(fullfile(tmp, 'coordinates_2.gamut'), struct('alpha', [1; 2; 3]), 'coordinates', C);
ok(isequal(o.getPoints(2), squeeze(C(2, :, :))), 'given coordinates read rows x nodes x axes');
o.close();
o = gamut.evaluate(fullfile(tmp, 'coordinates_1.gamut'), struct('alpha', [1; 2; 3]), ...
    'coordinates', [0 1; 2 3; 4 5]);
ok(isequal(o.getPoints(3), [4; 5]), 'one axis given rows x nodes');
o.close();
dst = fullfile(tmp, 'coordinates_answer.gamut');
try
    o = gamut.evaluate(fullfile(tmp, 'coordinates_2.gamut'), struct('alpha', [1; 2; 3]), ...
        'path', dst, 'coordinates', permute(C, [2 1 3]));
    o.close();
    ok(false, 'coordinates given nodes x rows x axes refused');
catch err
    ok(strcmp(err.identifier, 'gamut:E5') && contains(err.message, 'given as 2 x 3 x 2'), ...
        ['coordinates given nodes x rows x axes: ' err.message]);
end
ok(~isfile(dst), 'refused coordinates leave no answer');
% Explicit empty coordinates must never select the stored mesh.
empties = {zeros(3, 0, 2), zeros(0, 2, 2), []};
for k = 1:numel(empties)
    label = sprintf('empty coordinates %s for three rows', mat2str(size(empties{k})));
    try
        o = gamut.evaluate(fullfile(tmp, 'coordinates_2.gamut'), struct('alpha', [1; 2; 3]), ...
            'path', dst, 'coordinates', empties{k});
        o.close();
        ok(false, [label ' refused']);
    catch err
        ok(strcmp(err.identifier, 'gamut:E5'), [label ': ' err.message]);
    end
    ok(~isfile(dst), [label ' leave no answer']);
end
% A zero-row array still needs the node and axis dimensions.
o = gamut.evaluate(fullfile(tmp, 'coordinates_2.gamut'), struct('alpha', zeros(0, 1)), ...
    'coordinates', zeros(0, 2, 2));
ok(o.rowCount() == 0, 'no rows with 0 x nodes x axes coordinates');
o.close();
try
    o = gamut.evaluate(fullfile(tmp, 'coordinates_2.gamut'), struct('alpha', zeros(0, 1)), ...
        'path', dst, 'coordinates', zeros(0, 2));
    o.close();
    ok(false, 'no rows with 0 x nodes coordinates refused');
catch err
    ok(strcmp(err.identifier, 'gamut:E5'), ['no rows with 0 x nodes coordinates: ' err.message]);
end
ok(~isfile(dst), 'refused coordinates for no rows leave no answer');
% A model that reads the coordinates alone has no other input to be given.
cp = fullfile(tmp, 'coordinates_alone.gamut');
s = gamut.createModel(cp, 'writer', 'matlab tests', 'mesh', 'shared', 'per', 'fixed', ...
    'coordinates', struct('units', 'm', 'axes', 1), ...
    'fields', struct('t', struct('units', 'm', 'model', 'fit', 'output', 't')));
s.setMesh([0; 1], {uint8(3), [0 2], [0 1]});
passthrough = testmodels.Passthrough(); passthrough.Input = 'coordinates'; passthrough.Layout = 'rows first';
s.addModel('fit', passthrough, {'coordinates'});
s.close();
o = gamut.evaluate(cp, struct([]), 'coordinates', [0 1; 2 3; 4 5]);
ok(isequal(o.getField('t'), [0 1; 2 3; 4 5]), 'evaluate takes struct([]) for no inputs');
o.close();
% One stored point of a nearest table read by one array: x is that point's
% row of values and its output one value, as the layout needs.
op = fullfile(tmp, 'nearest_one_point.gamut');
s = gamut.createModel(op, 'writer', 'matlab tests', ...
    'arrays', struct('wall', struct('units', 'K', 'length', 3, 'lower', 200, 'upper', 400)), ...
    'scalars', struct('q', struct('units', '1', 'model', 'fit', 'output', 'q')));
s.addModel('fit', testmodels.Stored('nearest', struct('columns', {{'wall'}}, 'lower', 200, ...
    'upper', 400, 'widths', 3, 'x', [300 300 300], 'outputs', struct('q', 1))), {'wall'});
s.close();
ok(isempty(gamut.validate(op)), 'a one-point nearest table of one array validates');
r = gamut.open(op);
numbers = r.modelNumbers('fit');
r.close();
ok(isequal(numbers.x, [300 300 300]) && isequal(numbers.widths, int64(3)), ...
    'a one-point nearest table keeps x as one row');
ok(isempty(gamut.internal.registry('nearest')), 'no test registered a nearest type');
fprintf('%d checks, %d failures\n', checks, failures);
if failures > 0, error('gamut:tests', '%d failures', failures); end
end

% --- MATLAB only: Octave has no string arrays or tables, and saves no objects ----

function check_strings(tmp, ok, refuses)
% Strings wherever text goes: arrays, and scalars in a cell array.
p = fullfile(tmp, 'string_text.gamut');
s = gamut.create(p, 'writer', 'tests', 'parameters', struct('x', 'm'), ...
    'labels', struct('g', struct('role', 'status', 'categories', ["converged" "failed" "running"])));
s.addRun(struct('x', 1, 'g', "converged"));
s.addRuns(struct('x', [2; 3], 'g', {{"failed"; "running"}}));
s.close();
r = gamut.open(p);
ok(isequal(reshape(r.categories('g'), 1, []), {'converged', 'failed', 'running'}), ...
    'categories given as a string array');
ok(isequal(r.getLabel('g'), {'converged'; 'failed'; 'running'}), 'labels in a cell array of strings');
r.close();
q = {fullfile(tmp, 'string_a.gamut'), fullfile(tmp, 'string_b.gamut')};
gamut.extract(p, q{1}, 1);
gamut.extract(p, q{2}, 2);
ok(gamut.append(p, {string(q{1}), string(q{2})}) == 2, 'append takes files in a cell array of strings');
bad = fullfile(tmp, 'string_bad.gamut');
refuses(@() gamut.create(bad, 'writer', 'tests', 'parameters', struct('x', 'm'), ...
    'labels', struct('g', struct('role', 'categorical', 'categories', ["a" missing]))), ...
    'gamut:usage', 'a missing string among categories');
ok(~isfile(bad), 'the refused file is removed');
m = model_of_x(bad);
refuses(@() m.addModel('fit', testmodels.Stored('test_stored', struct('names', ["a" missing])), {'x'}), ...
    'gamut:usage', 'a missing string in model numbers');
m.addModel('fit', testmodels.Stored('test_stored', struct('k', 1, 'names', ["one" "three"], 'only', "single")), ...
    {"x"});
m.close();
add_number(bad, 'x-mean', 2.5);                     % as another language may name one
r = gamut.open(bad);
n = r.modelNumbers('fit');
r.close();
ok(isequal(reshape(n.names, 1, []), {'one', 'three'}) && isequal(n.only, 'single'), ...
    'strings in model numbers are kept whole');
values = struct2cell(n);
at = strcmp(fieldnames(n), 'x-mean');
ok(any(at) && isequal(values{at}, 2.5) && n.k == 1, 'a model number whose name is no MATLAB name');
end

function add_number(path, name, value)
% A number of the model 'fit' under a name no struct in MATLAB source can have.
file = H5F.open(path, 'H5F_ACC_RDWR', 'H5P_DEFAULT');
group = H5G.open(file, '/models/fit');
type = H5T.copy('H5T_NATIVE_DOUBLE');
space = H5S.create('H5S_SCALAR');
attribute = H5A.create(group, name, type, space, 'H5P_DEFAULT');
H5A.write(attribute, 'H5ML_DEFAULT', value);
H5A.close(attribute); H5S.close(space); H5T.close(type); H5G.close(group); H5F.close(file);
end

function m = model_of_x(path)
m = gamut.createModel(path, 'writer', 'tests', ...
    'parameters', struct('x', struct('units', '1', 'lower', 0, 'upper', 1)), ...
    'scalars', struct('y', struct('units', '1', 'model', 'fit', 'output', 'y')));
end

function check_unset(tmp, ok, ~)
% A field that one struct of an array was never given has no value at all
% for the gateway, or an empty one.
fits = struct('k', {1, 2});
fits(2).bias = 0.5;
m = model_of_x(fullfile(tmp, 'unset.gamut'));
try
    m.addModel('fit', testmodels.Stored('test_stored', fits(1)), {'x'});
    ok(true, 'a model number never given a value taken as empty');
catch err
    ok(strcmp(err.identifier, 'gamut:usage') && contains(err.message, 'bias'), ...
        ['a model number never given a value: ' err.message]);
end
m.abandon(true);
end

function check_unicode(tmp, ok, ~)
% Accents, Greek and an emoji, in text and in a path.
words = {['caf' char(233)]; char([945 946 32 916 84]); char([55357 56898])};
folder = fullfile(tmp, ['r' char(233) 'sultats ' char([945 946])]);
mkdir(folder);
p = fullfile(folder, [words{1} '.gamut']);
s = gamut.create(p, 'writer', words{1}, 'title', words{2}, 'parameters', struct('x', 'm'), ...
    'labels', struct('g', struct('role', 'categorical', 'categories', {words(1:2)'})));
s.addRuns(struct('x', [1; 2; 3], 'g', {words}));
s.close();
ok(isfile(p), 'a path with accents is written');
r = gamut.open(p);
d = r.describe();
t = r.table();
ok(strcmp(d.writer, words{1}) && strcmp(d.title, words{2}), 'a writer and a title with accents');
ok(isequal(r.getLabel('g'), words) && isequal(reshape(r.categories('g'), [], 1), words), 'labels with accents');
ok(isequal(cellstr(t.g), words), 'labels with accents in a table');
ok(isequal(r.select(['g == "' words{1} '"']), 1), 'a condition with accents');
r.close();
found = gamut.validate(p);
ok(isempty(found) || ~any(strcmp({found.severity}, 'error')), 'a file at a path with accents validates');
try
    gamut.open(fullfile(folder, [words{2} '.gamut']));
    ok(false, 'a file that is not there refused');
catch err
    ok(contains(err.message, words{2}), ['an error names a path with accents: ' err.message]);
end
end

function check_tables(tmp, ok, refuses)
% Tables given and made, and what only looks like one.
p = fullfile(tmp, 'tables.gamut');
s = gamut.create(p, 'writer', 'tests', 'arrays', struct('u', struct('units', '1', 'length', 3)));
s.addRuns(table([1 2 3], 'VariableNames', {'u'}));
s.close();
r = gamut.open(p);
ok(isequal(r.getArray('u'), [1 2 3]) && isempty(r.table()), 'one run of an array, from a table');
r.close();
delete(p);
% Names a table keeps for itself, and one that is no MATLAB name: every
% value is right, or the table is refused.
for name = {'Variables', 'Row', 'x-mean'}
    s = gamut.create(p, 'writer', 'tests', 'parameters', struct('A', 'm'));
    gamut_mex('declare_parameter', s.Handle, name{1}, 'design', 'm', 0, 0, NaN, NaN, '');
    gamut_mex('batch_begin', s.Handle, 2);
    gamut_mex('batch_values', s.Handle, 'A', [1; 2]);
    gamut_mex('batch_values', s.Handle, name{1}, [10; 20]);
    gamut_mex('batch_commit', s.Handle);
    s.close();
    r = gamut.open(p);
    try
        t = r.table();
        ok(isequal(t{:, 'A'}, [1; 2]) && isequal(t{:, name{1}}, [10; 20]), ['a table with a column ' name{1}]);
    catch err
        ok(~strcmp(name{1}, 'x-mean'), ['a table with a column ' name{1} ': ' err.message]);
    end
    r.close();
    delete(p);
end
s = gamut.create(p, 'writer', 'tests', 'parameters', struct('x', 'm'));
try
    s.addRuns(table([1; 2], datetime(2026, 1, [1; 2]), 'VariableNames', {'x', 'measured'}));
    ok(false, 'a column of dates refused');
catch err
    ok(startsWith(err.identifier, 'gamut:') && contains(err.message, 'measured'), ...
        ['a column of dates: ' err.message]);
end
refuses(@() s.addRuns(timetable(seconds([0; 1]), [1; 2], 'VariableNames', {'x'})), 'gamut:usage', 'a timetable');
s.abandon(true);
end

function check_saved(tmp, ok, ~)
% A study loaded from a MAT-file holds no file: it neither reads nor closes
% another, and goes without a warning.
kept = fullfile(tmp, 'saved.mat');
p = {fullfile(tmp, 'saved_1.gamut'), fullfile(tmp, 'saved_2.gamut')};
for k = 1:2
    s = gamut.create(p{k}, 'writer', 'tests', 'parameters', struct('x', 'm'));
    s.addRun(struct('x', k));
    if k == 1, save(kept, 's'); end
    if k == 1
        [printed, wrong] = load_and_clear(kept);
        ok(isempty(printed) && ~wrong, ['a study loaded while the first is open: ' printed]);
    end
    s.addRun(struct('x', k + 10));                  % the loaded copy closed nothing
    s.close();
end
other = gamut.open(p{2});
[printed, wrong] = load_and_clear(kept);
ok(isempty(printed) && ~wrong, ['a study loaded once its file is closed: ' printed]);
ok(isequal(other.getParameter('x'), [2; 12]), 'the file opened since stays open');
other.close();
end

function [printed, wrong] = load_and_clear(kept)
% What loading a saved study and clearing it prints, and whether it reads.
wrong = true;
loaded = struct();
printed = evalc('loaded = load(kept);');
try
    loaded.s.rowCount();
catch err
    wrong = ~strcmp(err.identifier, 'gamut:usage');
end
printed = [printed evalc('clear loaded')];
end

function held = registered_after_clear_all()
gamut.internal.registry('test.kept', 'testmodels.Echo');
clear all %#ok<CLALL>
held = strcmp(gamut.internal.registry('test.kept'), 'testmodels.Echo');
gamut.internal.registry('test.kept', '');
end

function unregister(types)
% Removes the test types this session registered.
for k = 1:numel(types)
    gamut.internal.registry(types{k}, '');
end
end

function out = run_example(example, folder)
% Runs an example script in its own workspace and folder; returns what it
% printed.
old = cd(folder);
restore = onCleanup(@() cd(old));
copyfile(example, folder);
[~, name] = fileparts(example);
out = evalc('alone(name)');
keep = getenv('EXAMPLE_OUTPUT');
if ~isempty(keep)
    fid = fopen(fullfile(keep, [name '.txt']), 'w');
    fwrite(fid, out);
    fclose(fid);
end
end

function alone(varargin)
% The script's variables are its own, whatever it calls them.
eval(varargin{1});
end
