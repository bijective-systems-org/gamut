function check_shared_calls(tmp, ok)
% The calls that studies of both formats share: gamut.open, gamut.create, gamut.Mesh
% and what reads and writes with them. What is written is read back as given, and
% what cannot be stored or answered is refused, in MATLAB's words. run_tests runs it.
tmp = fullfile(tmp, 'shared calls');
mkdir(tmp);
for check = {@runs, @refused_declarations, @older_create, @several_meshes, @columns, @small, @odd_names, @versions, @opening, @meshes, ...
        @nothing_of_a_refused_run, @whole_labels, @units_of_a_mesh, @runs_added, @both_ways_to_add, @vectors_by_column, @types_of_points, ...
        @what_matlab_would_change, @ended_studies, @runs_that_miss_values, @columns_that_miss_values, @runs_without_a_mesh, ...
        @meshes_that_some_rows_lack, @notes_of_a_study_that_grows, @shapes_that_runs_share, @joined_markings}
    check{1}(tmp, ok);
end
end

% f is refused with a message that has these words, and names no other language.
function [id, own] = refused(ok, words, f)
said = '';
id = '';
try
    f();
catch err
    said = err.message;
    id = err.identifier;
end
own = regexprep(said, {'"[^"]*"', '\S+ is spelled'}, '');        % the caller's words, which are named
other = regexp(own, ['gamut_|\<(row|shape|cell|point)_ids?\>|long_name|run_group|with_respect_to|version_id|' ...
    '\<supports?\>|\<instances?\>'], 'once');
ok(startsWith(id, 'gamut:') && contains(said, words) && isempty(other), ['expected "' words '"; got ' id ' ' said]);
end

function said = warned(f)
lastwarn('');
evalc('f();');
said = lastwarn();
end

% What f shows, warnings included, without the line breaks that MATLAB puts in.
function said = printed(f) %#ok<INUSD>
said = regexprep(evalc('f();'), '\s+', ' ');
end

% The same value and the same class.
function yes = same(value, want)
yes = isequal(value, want) && strcmp(class(value), class(want));
end

% Two triangles, their third coordinate moved.
function p = corners(moved)
p = [0 0 moved; 1 0 moved; 0 1 moved; 1 1 moved];
end
function m = bare(moved)
m = gamut.Mesh(corners(moved), {[5 5], [1 4 7], [1 2 3 2 4 3]});
end
function m = wing(moved, p)
m = bare(moved);
m.cellData = struct('pressure', [p; p + 1]);
m.pointData = struct('velocity', [1 2; 3 4; 5 6; 7 8]);
end

function joined_markings(tmp, ok)
paths = {fullfile(tmp, 'first.nc'), fullfile(tmp, 'second.nc')};
marks = {'First', 'Second'};
names = {'lift', 'drag'};
for k = 1:2
    study = gamut.create(paths{k}, results=struct(names{k}, 'N'), portionMarking=marks{k});
    study.addRun(struct(names{k}, k), rowId=k);
    study.close();
end
refused(ok, 'nonblank', @() gamut.append(paths{:}, 'Marking', ''));
refused(ok, 'marking', @() gamut.append(paths{:}, 'MarkingFrom', ""));
refused(ok, 'fill missing results', @() gamut.append(paths{:}, 'MarkingFrom', 'source'));
[n, lines] = gamut.append(paths{:}, 'MarkingFrom', 'source', 'FillMissingResults', true, 'Strict', true);
ok(n == 1, 'take the source marking');
ok(numel(lines) == 2 && contains(lines{1}, 'drag') && contains(lines{2}, 'lift'), 'report both absent columns');
study = gamut.open(paths{1});
ok(strcmp(study.describe().portionMarking, 'Second'), 'the selected marking');
ok(isequaln(study.values('lift'), [1; NaN]) && isequaln(study.values('drag'), [NaN; 2]), 'only absent results filled');
study.close();
end

function runs(tmp, ok)
velocity = [1 2; 3 4; 5 6; 7 8];
for format = {'gamut/1', 'gamut/2'}
    one = strcmp(format{1}, 'gamut/1');
    name = 'wing';
    if one, name = 'mesh'; end
    in = @(what) [what ' in ' format{1}];
    no = @(words, f) refused(ok, words, f);
    path = fullfile(tmp, ['shared' format{1}(end) '.gamut']);
    study = gamut.create(path, 'format', format{1}, 'title', "Wing", 'source', 'tests', ...
        'inputs', struct('angle', struct('units', 'degree', 'role', 'condition', 'lower', 0, 'upper', 9), ...
            'count', struct('units', '1', 'role', 'design', 'dtype', 'int64')), ...
        'results', struct('cl', '1', 'cl_std', struct('units', '1', 'of', 'cl', 'statistic', 'std'), ...
            'pressure', struct('units', 'Pa', 'at', 'cell'), ...
            'velocity', struct('units', 'm s-1', 'at', 'node', 'vector', ["x" "y"])), ...
        'labels', struct('ok', 'categorical', 'status', struct('role', 'status', 'categories', "converged")), ...
        'constants', struct('area', {{2.5, 'm2'}}, 'blades', {{int64(3), '1'}}), ...
        'meshes', struct(name, struct('units', 'm', 'varies', 'points')), 'notes', struct('solver', "a", 'n', int64(3)));
    ok(isa(study, 'gamut.NewStudy') && strcmp(study.format, format{1}), in('a new study'));
    run = struct('angle', 1, 'count', int64(2)^53 + 1, 'cl', 0.5, 'cl_std', 0.1, 'ok', true, 'status', "converged");
    with = @(field, value) setfield(run, field, value); %#ok<SFLD>
    ids = zeros(1, 3, 'int64');
    for k = 1:3
        r = run;
        r.angle = k;
        r.count = int64(2)^53 + k;
        r.ok = k == 1;
        if k == 2 && one, r.cl = NaN; elseif k == 2, r.cl = 'failed'; end
        ids(k) = study.addRun(r, 'mesh', wing(0.5 * k, 10 * k));
    end
    ok(same(ids, int64(0:2)), in('row IDs'));
    no('run 4: ', @() study.addRun(run));
    no('mach', @() study.addRun(with('mach', 0.3), 'mesh', wing(0, 0)));
    no('given twice', @() study.addRun(with('pressure', [1 2]), 'mesh', wing(0, 0)));
    for odd = {NaN, true, [1 2], 1i, 'fast', {1}}
        no('angle', @() study.addRun(with('angle', odd{1}), 'mesh', wing(0, 0)));
    end
    no('angle', @() study.addRun(rmfield(run, 'angle'), 'mesh', wing(0, 0)));
    no('count', @() study.addRun(with('count', 0.5), 'mesh', wing(0, 0)));
    no('broken', @() study.addRun(with('cl', 'broken'), 'mesh', wing(0, 0)));
    no('negative', @() study.addRun(with('cl_std', -0.1), 'mesh', wing(0, 0)));
    if one, no('"failed"', @() study.addRun(with('cl', 'failed'), 'mesh', wing(0, 0))); end
    no('point 5', @() study.addRun(run, 'mesh', gamut.Mesh(zeros(4, 3), {5, [1 4], [1 2 5]})));
    no('from 1 on', @() study.addRun(run, 'mesh', gamut.Mesh(zeros(4, 3), {5, [0 3], [1 2 3]})));
    no('not a struct', @() study.addRun(run, 'mesh', struct('points', 1)));
    no('has no setting "row_id"', @() study.addRun(run, 'row_id', 1));
    no('not both', @() study.addRun(run, 'mesh', bare(0), 'meshes', struct(name, bare(0))));
    no('names tail', @() study.addRun(run, 'mesh', bare(0), 'shapeId', struct('tail', 7)));
    no('nRows or rowIds', @() study.addQuantity('x', '1', 1));
    extra = wing(2, 40);
    extra.cellData.Normals = zeros(2, 3);
    extra.cellData.odd = {1, 'x'};                     % one that is left out can be anything
    ok(contains(warned(@() study.addRun(run, 'mesh', extra)), 'not declared, so not stored: Normals'), in('an array left out'));
    ok(isempty(warned(@() study.addRun(run, 'mesh', extra))), in('one left out is named once'));
    extra.pointData.velocity = velocity(:, 1);
    no('velocity', @() study.addRun(run, 'mesh', extra));
    ok(contains(evalc('disp(study)'), '5 runs so far'), in('a study being written says so'));
    study.close();
    study.close();
    no('is closed', @() study.addRun(run));
    findings = gamut.validate(path);
    ok(~any(strcmp({findings.severity}, 'error')), in('a valid file'));

    study = gamut.open(path);
    want = {'gamut.OpenStudy', 'gamut.Study'};
    ok(isa(study, want{1 + one}) && strcmp(study.format, format{1}) && study.nRows == 5 && same(study.rowIds, int64(0:4).'), ...
        in('a study opened'));
    ok(isequal(sort(study.names('inputs')), {'angle'; 'count'}) && isequal(study.names("meshes"), {name}), in('names'));
    ok(same(study.values('angle'), [1; 2; 3; 1; 1]) && study.values("angle", 'rows', 2) == 2 && ...
        same(study.values('count', 'rows', [3 1]), int64(2)^53 + int64([3; 1])), in('one value per row'));
    ok(study.values('area') == 2.5 && same(study.values('blades'), 3), in('constants'));
    ok(same(study.values('ok'), ["true"; "false"; "false"; "true"; "true"]) && study.values('status', 'rows', 1) == "converged", ...
        in('labels'));
    why = ["failed" "unspecified"];
    cl = study.values('cl');
    ok(isnan(cl(2)) && same(study.reasons('cl', 'rows', 1:2), [""; why(1 + one)]), in('a missing value'));
    p = [10 11; 20 21; 30 31; 40 41; 40 41];
    ok(isequal(study.values('pressure'), p) && isequal(study.values('pressure', 'rows', ':', 'cells', ':'), p), in('a field'));
    ok(isequal(study.values('pressure', 'rows', [3 2], 'cells', [2 1]), [31 30; 21 20]) && ...
        study.values('pressure', 'rows', 3, 'cells', 2) == 31, in('a part of a field'));
    ok(isequal(study.values('pressure', 'rows', 2), [20; 21]) && isequal(study.values('pressure', 'cells', 2), p(:, 2)), ...
        in('a single row or cell has no dimension'));
    ok(isequal(study.values('pressure', 'rows', p(:, 1) == 30), [30 31]) && ...
        isequal(study.values('pressure', 'cells', [false true]), p(:, 2)), in('a mask keeps its dimension'));
    ok(isequal(size(study.values('pressure', 'rows', [])), [0 2]) && isequal(study.values('pressure', 'rows', 5:-1:3), p(5:-1:3, :)), ...
        in('no rows, and a range'));
    ok(isequal(study.values('velocity', 'rows', 1), velocity) && isequal(size(study.values('velocity')), [5 4 2]) && ...
        isequal(study.values('velocity', 'rows', 2:3, 'nodes', 4), [7 8; 7 8]), in('a vector'));
    m = study.mesh('row', 2);
    given = wing(1, 20);
    ok(isa(m, 'gamut.Mesh') && same(m.points, given.points) && same(m.celltypes, given.celltypes) && ...
        same(m.cellOffsets, given.cellOffsets) && same(m.cellConnectivity, given.cellConnectivity) && ...
        isequal(m.cellData, given.cellData) && isequal(m.pointData, given.pointData), in('the mesh of a row'));
    shape = {int64(1), []};
    ok(strcmp(m.name, name) && strcmp(m.units, 'm') && m.nPoints == 4 && m.nCells == 2 && isequal(m.shapeId, shape{1 + one}) && ...
        same(m.pointIds, int64(0:3).'), in('what the mesh says of itself'));
    ok(isempty(fieldnames(study.mesh(name, 'rowId', 1, 'data', false).cellData)), in('a mesh without its data'));
    d = study.describe('angle');
    ok(strcmp(d.role, 'condition') && isequal(d.bounds, [0 9]) && strcmp(d.units, 'degree') && isempty(d.mesh) && strcmp(d.at, 'row'), ...
        in('an input described'));
    d = study.describe("cl_std");
    ok(strcmp(d.relation.of, 'cl') && strcmp(d.relation.statistic, 'std') && isempty(d.relation.withRespectTo) && ...
        strcmp(d.role, 'result'), in('a relation described'));
    d = study.describe(name);
    ok(strcmp(d.varies, 'points') && d.nPoints == 4 && d.nCells == 2 && d.dimensions == 3, in('a mesh described'));
    ok(isequal(study.describe('velocity').components, {'velocity_x'; 'velocity_y'}) && ...
        strcmp(study.describe('velocity_x').component, 'x'), in('a vector described'));
    ok(strcmp(study.describe().title, 'Wing') && study.notes.Count == 2 && strcmp(study.notes('solver'), 'a') && ...
        same(study.notes('n'), int64(3)), in('the file described'));
    text = evalc('disp(study)');
    ok(startsWith(text, sprintf('Study ''%s'' (%s)\n  rows ', path, format{1})) && contains(text, '4 points, 2 cells'), in('what it holds'));
    no('nope', @() study.values('nope'));
    no('no row 6', @() study.values('cl', 'rows', 6));
    no('no row 0', @() study.values('cl', 'rows', 0));
    no('no cell 3', @() study.values('pressure', 'cells', 3));
    no('cell', @() study.values('pressure', 'nodes', 1));
    no('area', @() study.values('area', 'rows', 1));
    no('not both', @() study.values('cl', 'rows', 1, 'rowIds', 0));
    no('not both', @() study.values('pressure', 'nodes', 1, 'cells', 1));
    no('1 true or false given for 5', @() study.values('cl', 'rows', true));
    no('3 true or false given for 2', @() study.values('pressure', 'cells', [true true false]));
    no('whole numbers', @() study.values('cl', 'rows', 1.5));
    no('one list', @() study.values('cl', 'rows', [1 2; 3 4]));
    no('one list', @() study.values('cl', 'rows', true(5, 2)));
    no('rows: a position', @() study.values('cl', 'rows', 'all'));
    no('no setting "row"', @() study.values('cl', 'row', 1));
    no('given twice', @() study.values('cl', 'rows', 1, 'rows', 2));
    no('row', @() study.mesh());
    no('one row', @() study.mesh('row', 1:2));
    no('one row', @() study.mesh('row', []));
    no('one of row, rowId', @() study.mesh('row', 1, 'reference', true));
    no('reference', @() study.mesh('reference', true));
    no('inputs', @() study.names('input'));
    study.close();
    study.close();
    no('open', @() study.values('cl'));
    ok(contains(evalc('disp(study)'), 'closed') && m.nPoints == 4, in('a closed study says so, and its mesh stays'));
end
end

function refused_declarations(tmp, ok)
s = @(varargin) struct(varargin{:});
bad = fullfile(tmp, 'refused.gamut');
for format = {'gamut/1', 'gamut/2'}
    one = strcmp(format{1}, 'gamut/1');
    name = 'wing';
    if one, name = 'mesh'; end
    for given = {{'"unit" is none of', 'results', s('cl', s('units', '1', 'unit', '1'))}, ...
            {'units is missing', 'results', s('cl', s('at', 'node'))}, ...
            {'varies', 'results', s('cl', '1'), 'meshes', s(name, s('units', 'm', 'varies', 'point'))}, ...
            {'grup', 'labels', s('case', 'grup')}, {'"category"', 'labels', s('case', s('role', 'group', 'category', 'a'))}, ...
            {'its value and its units', 'constants', s('k', 3)}, {'edge', 'results', s('p', s('units', 'Pa', 'at', 'edge'))}, ...
            {'scalars belongs to the older way', 'results', s('cl', '1'), 'scalars', s('cl', '1')}, ...
            {'no setting "sizes"', 'results', s('cl', '1'), 'sizes', 3}, ...
            {'cd', 'results', s('cl_std', s('units', '1', 'of', 'cd', 'statistic', 'std'))}, ...
            {'0 to 9', 'results', s('cl', '1'), 'compression', 12}, {'0 to 9', 'results', s('cl', '1'), 'compression', 'all'}, ...
            {'lower and upper', 'inputs', s('a', s('units', '1', 'role', 'design', 'lower', 1))}, {'float16', 'results', s('cl', s('units', '1', 'dtype', 'float16'))}, ...
            {'spelled withRespectTo', 'results', s('cl', s('units', '1', 'with_respect_to', 'a'))}, ...
            {'withRespectTo', 'results', s('cl', s('units', '1', 'withRespecTo', 'a'))}, ...
            {'spelled runGroup', 'inputs', s('t', s('units', 's', 'role', 'time', 'run_group', 'a'))}, ...
            {'a: say its role: "design" for what is built', 'inputs', s('a', '1')}, ...
            {'the role of an input is', 'inputs', s('a', s('units', '1', 'role', 'result'))}, ...
            {'zone', 'meshLabels', s('zone', s('categories', 'a')), 'meshes', s(name, 'm')}, ...
            {'length', 'inputs', s('w', s('units', 'K', 'role', 'condition', 'length', 2.5))}, ...
            {'one list', 'labels', s('g', s('role', 'group', 'categories', ["a" "b"; "c" "d"]))}, ...
            {'twice', 'results', s('cl', '1'), 'inputs', s('cl', s('units', '1', 'role', 'design'))}, {'one struct', 'results', 'cl'}, ...
            {'the note', 'results', s('cl', '1'), 'notes', s('n', [1 2])}, ...
            {'double braces', 'constants', s('k', {2.5, 'm2'})}}
        refused(ok, given{1}{1}, @() gamut.create(bad, 'format', format{1}, given{1}{2:end}));
        ok(~isfile(bad), ['no file after: ' given{1}{1}]);
    end

    % Clearing the study saves the runs that were accepted.
    study = gamut.create(bad, 'format', format{1}, 'inputs', s('a', s('units', '1', 'role', 'design')));
    study.addRun(s('a', 1));
    said = warned(@() delete(study));
    ok(isfile(bad) && ~contains(said, 'are lost'), ['a study that was not closed: ' said]);
    r = gamut.open(bad);
    ok(r.values('a') == 1, 'its run is in the file');
    r.close();
    delete(bad);
    writelines("mine", bad);
    refused(ok, 'refused.gamut', @() gamut.create(bad, 'format', format{1}, 'inputs', s('a', s('units', '1', 'role', 'design'))).close());
    ok(readlines(bad, 'EmptyLineRule', 'skip') == "mine", 'a file that is there stays');
    delete(bad);
end

% A new declaration uses the same default as the other languages.
study = gamut.create(bad, results=struct('cl', '1'));
study.addRun(struct('cl', 0.25));
study.close();
study = gamut.open(bad);
ok(strcmp(study.format, 'gamut/2') && study.values('cl') == 0.25, 'the new calls write gamut/2');
study.close();
delete(bad);

% What a format has no place for.
results = {'results', s('y', '1')};
refused(ok, 'wing', @() gamut.create(bad, 'format', 'gamut/1', results{:}, 'meshes', s('wing', 'm')));
refused(ok, 'writer', @() gamut.create(bad, 'scalars', s('y', '1')));
refused(ok, 'gamut/3', @() gamut.create(bad, 'format', 'gamut/3', results{:}));
refused(ok, 'gamut/2', @() gamut.create(bad, 'format', 'gamut/1', 'nRows', 3));
refused(ok, 'no setting "forReader"', @() gamut.create(bad, results{:}, 'forReader', '3.0'));
refused(ok, 'longName', @() gamut.create(bad, 'format', 'gamut/1', 'results', s('y', s('units', '1', 'longName', 'Y'))));
two = {'format', 'gamut/2'};
refused(ok, 'one list', @() gamut.create(bad, two{:}, 'rowIds', [1 2; 3 4]));
refused(ok, 'nRows is 3 and rowIds has 2', @() gamut.create(bad, two{:}, 'nRows', 3, 'rowIds', [1 2]));
refused(ok, 'one list', @() gamut.create(bad, two{:}, results{:}, 'axes', s('f', {{[1 2; 3 4], 'Hz'}})));
refused(ok, 'an axis is', @() gamut.create(bad, two{:}, results{:}, 'axes', s('f', [1 2])));
refused(ok, 'order', @() gamut.create(bad, two{:}, 'meshes', s('w', 'm'), ...
    'results', s('u', s('units', '1', 'at', 'node', 'vector', ["y" "x"]))));
study = gamut.create(bad, 'format', 'gamut/1', results{:});
refused(ok, 'leave rowId out', @() study.addRun(s('y', 1), 'rowId', 7));
study.close();
delete(bad);
end

function older_create(tmp, ok)
% The older create and createModel say which words have no effect, and go on, as a
% program that Gamut 3.0 ran has to.
bad = fullfile(tmp, 'refused.gamut');
s = @(varargin) struct(varargin{:});
shared = {'mesh', 'shared', 'per', 'fixed'};
for given = {{'"unit"', 'scalars', s('y', s('units', '1', 'unit', '1'))}, {'"at"', 'scalars', s('y', s('units', '1', 'at', 'cell'))}, ...
        {'"unit"', 'parameters', s('b', s('units', '1', 'unit', '1'))}, {'its type is its "precision"', 'scalars', s('y', s('units', '1', 'dtype', 'single'))}, ...
        {'its type is its "dtype"', 'parameters', s('b', s('units', '1', 'precision', 'int64'))}, ...
        {'"on"', 'fields', s('q', s('units', '1', 'on', 'cell')), shared{:}}, ...
        {'"dims"', 'coordinates', s('units', 'm', 'dims', 2), shared{:}}, ...
        {'"len"', 'arrays', s('w', s('units', '1', 'length', 2, 'len', 2))}, {'"category"', 'labels', s('g', s('role', 'group', 'category', 'a'))}, ...
        {'"names"', 'meshLabels', s('z', s('at', 'cell', 'names', 'a')), shared{:}}, ...
        {'a double has no effect', 'labels', s('g', 3)}, {'not declared', 'precision', s('z', 'single')}}
    for make = {@gamut.create, @gamut.createModel}
        lastwarn('');
        study = [];
        try                      % a model file goes on to ask which model gives a result
            evalc("study = make{1}(bad, 'writer', 't', given{1}{2:end});");
        catch err
            ok(isequal(make{1}, @gamut.createModel) && strcmp(err.identifier, 'gamut:E16'), ['goes on: ' err.message]);
        end
        [said, id] = lastwarn();
        ok(strcmp(id, 'gamut:noEffect') && contains(said, given{1}{1}) && contains(said, 'no effect'), ...
            ['a word without effect: ' given{1}{1} '; got ' id ' ' said]);
        if ~isempty(study), study.abandon(true); end
    end
end
refused(ok, 'not as a double', @() gamut.create(bad, 'writer', 't', 'scalars', s('y', 3)));
ok(~isfile(bad), 'no file after a refused declaration');
refused(ok, '0 to 9', @() gamut.create(bad, 'writer', 't', 'scalars', s('y', '1'), 'compression', 10));
sizes = [0 0];
for level = [1 9]
    study = gamut.create(bad, 'writer', 't', 'parameters', s('a', '1'), 'compression', level);
    study.addRuns(s('a', mod((1:200000).^2, 97).'));
    study.close();
    sizes(1 + (level == 9)) = dir(bad).bytes;
    delete(bad);
end
ok(sizes(2) < sizes(1), 'a level of compression is used');
study = gamut.create(bad, 'writer', 't', 'mesh', 'shared', 'per', 'run', 'coordinates', s('units', 'm', 'axes', 2), ...
    'precision', s('coordinates', 'single', 'p', 'single'), 'fields', s('p', 'Pa'));
study.setMesh([], {5, [0 3], [0 1 2]}, struct(), 3);
study.addRun(s(), 'fields', s('p', [1 2 3]), 'points', [0 0; 1 0; 0 1]);
study.close();
study = gamut.open(bad);
ok(isa(study.getPoints(1), 'single') && isa(study.values('p'), 'single'), 'the precision of the coordinates is kept');
% The calls that a gamut/1 study had, beside the shared ones.
d = study.describe('p');
ok(strcmp(d.kind, 'field') && strcmp(d.location, 'node') && strcmp(d.at, 'node') && ~isfield(d, 'vector') && isempty(d.bounds), ...
    'what the file says of a name, and what every study says');
ok(isequal(study.names('node_fields'), {'p'}) && isequal(study.values('p', 'rows', 1), study.getField('p', 'rows', 1).'), ...
    'the older calls agree');
ok(isfield(study.describe('coordinates'), 'axes') && isequal(study.mesh('row', 1).points, study.getPoints(1)), 'the older points');
study.close();
refused(ok, 'threads', @() gamut.open(bad, 'mode', 'a', 'threads', 2));
study = gamut.open(bad, 'mode', 'a');
refused(ok, 'open to write', @() study.nRows);
study.close();
delete(bad);
end

function several_meshes(tmp, ok)
path = fullfile(tmp, 'ids.gamut');
study = gamut.create(path, format="gamut/2", ...
    results=struct('q', struct('units', 'Pa', 'at', 'cell', 'mesh', 'wing'), 'p', struct('units', 'Pa', 'mesh', 'duct')), ...
    meshes=struct('wing', struct('units', 'm', 'varies', 'points'), 'duct', struct('units', 'mm', 'varies', 'mesh', 'longName', 'Duct')), ...
    meshLabels=struct('zone', struct('mesh', 'duct', 'at', 'node', 'categories', ["in" "out"])));
moved = [0 1 0];
shapes = [7 9 7];
for k = 1:3
    w = bare(moved(k));
    w.cellData.q = [k k + 0.5];
    duct = gamut.Mesh(rand(k, 2), [], pointData=struct('p', 1:k, 'zone', [repmat("in", 1, k - 1) "out"]));   % one point first
    ok(study.addRun([], meshes=struct('wing', w, 'duct', duct), rowId=30 - k, shapeId=struct('wing', shapes(k), 'duct', k)) == 30 - k, ...
        'a run with its own ID');
end
other = struct('wing', bare(5), 'duct', gamut.Mesh(rand(1, 2), [], pointData=struct('zone', "in", 'p', 1)));
other.wing.cellData.q = [1 2];
refused(ok, 'differs from the shape 7', @() study.addRun([], meshes=other, rowId=1, shapeId=struct('wing', 7, 'duct', 9)));
refused(ok, 'names tail', @() study.addRun([], meshes=struct('wing', bare(0)), shapeId=struct('tail', 7)));
refused(ok, 'one for each mesh name', @() study.addRun([], meshes=other, shapeId=7));
other.duct.pointData.zone = "inn";
refused(ok, 'inn', @() study.addRun([], meshes=other, rowId=1, shapeId=struct('wing', 8, 'duct', 9)));
study.close();
study = gamut.open(path);
ok(same(study.rowIds, int64([29; 28; 27])) && isequal(study.values('q', rowIds=27), [3; 3.5]) && ...
    isequal(study.values('q', rowIds=[27 29], cells=1), [3; 1]), 'rows by their IDs');
refused(ok, '77', @() study.values('q', rowIds=77));
ok(study.describe('wing').nShapes == 2 && study.mesh('wing', rowId=28).shapeId == 9 && ...
    study.mesh('wing', shapeId=9).points(1, 3) == 1, 'shapes that rows share');
ok(isequal(study.values('p', rows=2), [1; 2]) && isequal(study.mesh('duct', row=3).pointData.zone, ["in"; "in"; "out"]) && ...
    study.values('zone', rows=2, nodes=2) == "out" && study.values('p', rows=1) == 1, 'a mesh of its own in each row');
ok(isempty(study.describe('duct').nPoints) && strcmp(study.describe('duct').longName, 'Duct'), 'what differs from row to row is []');
refused(ok, 'one row at a time', @() study.values('p'));
refused(ok, 'wing and duct', @() study.mesh(row=1));
study.close();
end

function columns(tmp, ok)
path = fullfile(tmp, 'columns.gamut');
no = @(words, f) refused(ok, words, f);
spectrum = reshape(1:12, 3, 2, 2);
position = zeros(3, 4, 3);
for k = 1:3, position(k, :, :) = corners(k); end
study = gamut.create(path, format="gamut/2", rowIds=[7 3 5], labels=struct('case', 'group'), ...
    axes=struct('frequency', {{[10 20], 'Hz'}}, 'part', ["re" "im"], 'mode', 2), constants=struct('area', {{single(1.5), 'm2'}}));
study.addMesh('wing', bare(0), units='m');
study.addQuantity('angle', 'degree', [1 2 3], role='condition', lower=0, upper=5);
study.addQuantity("p", "Pa", @(k) single([k 0.5]), mesh="wing", at="cell", role="result");
study.addQuantity('spectrum', 'Pa', spectrum, axes=["frequency" "part"], role='result');
study.addQuantity('cl', '1', [1 NaN 3], role='result', reasons=["" "failed" ""]);
study.addQuantity('cl_std', '1', [0.1; 0.2; 0.3], of='cl', statistic='std', role='result');
study.addMesh('jet', [bare(0) bare(1)], units='m', varies='mesh', shapeIds=[40 30], shapeOfRow=[2 1 2]);
study.addQuantity('j', 'Pa', {1:4, 5:8, {[9 NaN 11 12], ["" "withheld" "" ""]}}, mesh='jet');
study.addMesh('late', bare(0), units='m', positions='at');
study.addQuantity('at', 'm', position, mesh='late', vector=["x" "y" "z"], role='result');
study.addLabel('case', {'a', 'a', 'b'});
study.addMesh('member', {bare(2), bare(3)}, units='m', varies='points', group='case');
study.addLabel('patch', [4 5], mesh='wing', at='cell');
study.addLabel('side', categorical(["left" "left" "right" "right"]), mesh='wing', at='node');
no('infinity in row 2', @() study.addQuantity('x', '1', [1 Inf 3]));
no('rows', @() study.addQuantity('x', '1', [1 2]));
no('the reason "lost"', @() study.addQuantity('x', '1', [1 NaN 3], reasons=["" "lost" ""]));
no('missing string', @() study.addQuantity('x', '1', [1 NaN 3], reasons=["" missing ""]));
no('reasons are 1 x 2', @() study.addQuantity('x', '1', [1 NaN 3], reasons=["" "failed"]));
no('uint8 codes', @() study.addQuantity('x', '1', [1 NaN 3], reasons=[0 2 0]));
no('add it first', @() study.addQuantity('x', '1', [1 2 3], of='cd', statistic='std'));
no('negative', @() study.addQuantity('x', '1', [0.1 -0.1 0], of='cl', statistic='std', method='m'));
no('role', @() study.addQuantity('x', '1', [1 2 3], role='res'));
no('belong to an input', @() study.addQuantity('x', '1', [1 2 3], lower=0, upper=1));
no('wung', @() study.addQuantity('x', '1', ones(3, 4), mesh='wung'));
no('one row at a time', @() study.addQuantity('x', '1', ones(3, 4), mesh='jet'));
no('3 rows, and 2 were given', @() study.addQuantity('x', '1', {ones(1, 4), ones(1, 4)}, mesh='wing'));
no('with each part', @() study.addQuantity('x', '1', {1, 2, 3}, reasons=["" "" ""]));
no('no setting "unit"', @() study.addQuantity('x', '1', [1 2 3], unit='1'));
no('2 shapes for 3 rows', @() study.addMesh('x', [bare(0) bare(1)], units='m', varies='points', shapeIds=[1 2]));
no('shapeIds has 3 for 2 shapes', @() study.addMesh('x', [bare(0) bare(1)], units='m', varies='points', shapeIds=1:3));
no('one list', @() study.addMesh('x', [bare(0) bare(1)], units='m', varies='points', shapeIds=[1 2; 3 4]));
no('counting from 1', @() study.addMesh('x', [bare(0) bare(1)], units='m', varies='points', shapeOfRow=[0 1 1]));
no('counts is', @() study.addMesh('x', @(k) bare(k), units='m', varies='points', counts={[4 4 4], [2 2 2], 18}));
no('counts has 3 for 2', @() study.addMesh('x', @(k) bare(k), units='m', varies='mesh', shapeOfRow=[1 2 3], counts={[4 4], [2 2 2], 18}));
no('say with varies', @() study.addMesh('x', [bare(0) bare(1)], units='m'));
no('what varies', @() study.addMesh('x', bare(0), units='m', shapeOfRow=[1 1 1]));
no('until varies says what differs', @() study.addMesh('x', bare(0), units='m', group='case'));
no('units is missing', @() study.addMesh('x', bare(0)));
no('one for each category', @() study.addMesh('x', @(k) bare(k), units='m', varies='points', group='case'));
no('beside positions', @() study.addMesh('x', bare(0), units='m', reference=false));
no('use addQuantity', @() study.addRun([]));
no('one list', @() study.addLabel('x', ["a" "b" "c"; "a" "b" "c"]));
study.addMesh('x', @(k) bare(k), units='m', varies='mesh', counts={[4 4 4], [2 2 2], 18});    % nothing of the refused stayed
study.addQuantity('y', '1', int32([1 2 3]), longName='Why', description='No reason');
study.addQuantity('z', '1', [1 2 3], dtype='int64');
study.close();
study = gamut.open(path);
ok(study.values('angle', rowIds=3) == 2 && same(study.values('p'), single([1 0.5; 2 0.5; 3 0.5])), 'columns');
ok(isequal(study.values('spectrum'), spectrum) && isequal(study.values('spectrum', rows=2), squeeze(spectrum(2, :, :))) && ...
    isequal(study.describe('spectrum').axes, {'frequency'; 'part'}), 'axes');
ok(isequal(study.reasons('cl'), [""; "failed"; ""]) && same(study.values('area'), single(1.5)) && isequal(study.values('part'), ["re"; "im"]) ...
    && isequal(study.values('frequency'), [10; 20]) && study.describe('mode').length == 2, 'reasons, constants and axes');
[~, codes] = study.reasons('cl');
ok(same(codes, uint8([0; 2; 0])), 'reasons as codes');
ok(study.mesh('jet', row=1).shapeId == 30 && isequal(study.mesh('jet', row=2).points, corners(0)) && ...
    isequal(study.reasons('j', rows=3), [""; "withheld"; ""; ""]), 'shapes by column');
ok(isequal(study.mesh('late', row=3).points, corners(3)) && isequal(study.mesh('late', reference=true).points, corners(0)) && ...
    strcmp(study.describe('late').positions, 'at'), 'points that are a result');
ok(isequal(study.mesh('member', row=3).points, corners(3)) && strcmp(study.describe('member').group, 'case') && ...
    isequal(study.mesh('x', row=2).points, corners(2)), 'one shape for each member, and meshes made one by one');
ok(same(study.values('patch'), int64([4; 5])) && isequal(study.values('side', nodes=[4 1]), ["right"; "left"]) && ...
    isequal(study.values('case'), ["a"; "a"; "b"]) && isequal(study.names('other'), {'j'; 'y'; 'z'}), 'labels by column');
ok(same(study.values('y'), [1; 2; 3]) && same(study.values('z'), int64([1; 2; 3])) && strcmp(study.describe('y').longName, 'Why'), ...
    'the types of whole numbers');
study.close();
end

function small(tmp, ok)
% One row, one point, an axis of one: MATLAB drops or keeps such extents as it likes.
path = fullfile(tmp, 'single.gamut');
study = gamut.create(path, format="gamut/2", nRows=1, axes=struct('f', 1, 'g', 2));
study.addMesh('probe', gamut.Mesh([1 2 3]), units='m');
study.addQuantity('u', 'm s-1', reshape([4 5 6], 1, 1, 3), mesh='probe', vector=["x" "y" "z"]);
study.addQuantity('h', '1', [7 8], axes=["g" "f"]);
study.addQuantity('k', '1', {[7; 8]}, axes=["g" "f"]);
refused(ok, 'k2', @() study.addQuantity('k2', '1', {[7 8]}, axes=["g" "f"]));
study.close();
study = gamut.open(path);
ok(isequal(study.values('u', rows=1), [4 5 6]) && isequal(study.mesh('probe', row=1).pointData.u, [4 5 6]) && ...
    isequal(study.values('h', rows=1), [7; 8]) && isequal(study.values('k'), [7 8]), 'extents of 1');
study.close();
path = fullfile(tmp, 'single run.gamut');
study = gamut.create(path, format="gamut/2", meshes=struct('probe', 'm'), ...
    results=struct('u', struct('units', 'm s-1', 'at', 'node', 'vector', ["x" "y" "z"]), 't', struct('units', 'K', 'at', 'node')));
study.addRun(struct('u', [4 5 6], 't', 300), mesh=gamut.Mesh([1 2 3]));
study.close();
study = gamut.open(path, check="all", memory=1e8);
ok(isequal(study.values('u', rows=1), [4 5 6]) && study.values('t') == 300, 'a mesh of one point');
study.close();
end

function odd_names(tmp, ok)
% Names that no MATLAB field can have.
path = fullfile(tmp, 'names.gamut');
study = gamut.create(path, format="gamut/2", results=containers.Map({'p-mean'}, {struct('units', 'Pa', 'at', 'node')}), ...
    meshes=struct('wing', 'm'), notes=containers.Map({'run-by'}, {'me'}));
study.addRun(containers.Map({'p-mean'}, {1:4}), mesh=bare(0));
study.setNote('later', 2.5);
study.close();
study = gamut.open(path);
data = study.mesh(row=1).pointData;
ok(isequal(fieldnames(data), {'p-mean'}) && isequal(struct2cell(data), {(1:4).'}) && strcmp(study.notes('run-by'), 'me') && ...
    study.notes('later') == 2.5, 'names that are no fields');
study.close();
end

function versions(tmp, ok)
% Where a study comes from, another path, and later versions of it.
first = fullfile(tmp, 'version 1.gamut');
s = @(varargin) struct(varargin{:});
declared = {'format', 'gamut/2', 'inputs', s('a', s('units', '1', 'role', 'design')), 'results', s('y', '1')};
study = gamut.create(first, declared{:}, 'fileId', 'sweep', 'revision', 1);
study.addRun(s('a', 1, 'y', 'not observed'));
taken = fullfile(tmp, 'version 1 again.gamut');
writelines("mine", first);
refused(ok, 'version 1.gamut', @() study.close());
study.close(taken);
ok(isfile(taken) && strcmp(study.Path, taken) && readlines(first, 'EmptyLineRule', 'skip') == "mine", 'closed at another path');
base = gamut.open(taken);
d = base.describe();
ok(strcmp(d.fileId, 'sweep') && d.revision == 1 && isempty(d.parentRevision) && strcmp(d.kind, 'study'), 'where it comes from');

path = fullfile(tmp, 'batch.gamut');
batch = gamut.create(path, declared{:});
batch.addRun(s('a', 2, 'y', 20), 'rowId', 9);
batch.close();
batch = gamut.open(path);
later = fullfile(tmp, 'version 2.gamut');
ok(base.createRevision(batch, 2, later) == 1, 'rows added in a new file');
two = gamut.open(later);
ok(isequal(two.values('a'), [1; 2]) && isequal(two.rowIds, int64([0; 9])) && two.describe().revision == 2, 'the later version');
refused(ok, 'revision', @() two.createRevision(batch, 1, fullfile(tmp, 'version 0.gamut')));
refused(ok, 'not a double', @() two.createRevision(3, 3, fullfile(tmp, 'version 0.gamut')));
ok(contains(evalc('disp(base)'), 'identity  sweep revision 1') && contains(evalc('disp(two)'), 'revision 2, parent revision 1') && ...
    ~contains(evalc('disp(batch)'), 'identity'), 'a study shows which revision it is');
two.close();
batch.close();

path = fullfile(tmp, 'late.gamut');
late = gamut.create(path, 'format', 'gamut/2', 'results', s('y', '1'), 'computedFromVersionId', d.versionId);
late.addRun(s('y', 10));
late.close();
late = gamut.open(path);
ok(strcmp(late.describe().computedFromVersionId, d.versionId), 'what late results are for');
later = fullfile(tmp, 'filled in.gamut');
added = base.addResults(late, 2, later);
ok(added.values == 1, 'a value filled in');
two = gamut.open(later);
ok(two.values('y') == 10, 'and read');
two.close();
late.close();
base.close();
refused(ok, 'is closed', @() base.createRevision(late, 3, path));
refused(ok, 'whole number', @() gamut.create(path, declared{:}, 'revision', 1.5));
path = fullfile(tmp, 'derived.gamut');
study = gamut.create(path, declared{:}, 'derivedFromVersionIds', [string(d.versionId) "12345678-1234-4234-8234-123456789abc"]);
study.addRun(s('a', 1, 'y', 1));
study.close();
study = gamut.open(path);
ok(contains(strjoin(string(study.describe().derivedFromVersionIds)), "123456789abc"), 'the files it was made from');
study.close();
end

function opening(tmp, ok)
% gamut.open says which file it does not read, and refuses what a format does not have.
path = fullfile(tmp, 'single.gamut');
refused(ok, 'threads', @() gamut.open(path, 'threads', 2));
refused(ok, 'for reading', @() gamut.open(path, 'mode', 'a', 'check', 'all'));
one = fullfile(tmp, 'shared1.gamut');
id = refused(ok, 'studies of the same format', @() gamut.append(one, path));
ok(strcmp(id, 'gamut:E1'), 'appending studies of different formats has rule E1');
dst = fullfile(tmp, 'x.gamut');
[id, advice] = refused(ok, 'cannot write selected rows to a new gamut/2 study', @() gamut.extract(path, dst, 1));
ok(strcmp(id, 'gamut:E1'), 'extracting rows from a gamut/2 study has rule E1');
ok(contains(advice, 'gamut get with --rows') && ~contains(advice, {'createRevision', 'repack'}), ...
    'the advice exports selected values without adding or copying all rows');
ok(~isfile(dst), 'a refused extraction leaves no file');
% A scalar and a length-one axis both appear as 1-by-1 numbers to MATLAB.
more = fullfile(tmp, 'resumed.gamut');
study = gamut.create(more, format="gamut/2", axes=struct('sample', 1), ...
    results=struct('y', struct('units', '1', 'axes', {{'sample'}})));
big = int64(2^53) + int64(1);
study.addRun(struct('y', 1), rowId=big);
study.close();
study = gamut.open(more, mode="a");
ok(isequal(study.rowIds, big), 'the original row ID survives reopening');
refused(ok, 'rowId', @() study.addRun(struct('y', 2)));
ok(study.addRun(struct('y', 2), rowId=big + 1) == big + 1 && isequal(study.rowIds, [big; big + 1]), 'row IDs include pending runs');
study.close();
study = gamut.open(more);
ok(isequal(study.values('y'), [1; 2]), 'a singleton axis survives reopening');
study.close();
refused(ok, 'gamut/1', @() gamut.open(one, 'check', 'all'));
refused(ok, '"some"', @() gamut.open(path, 'check', 'some'));
refused(ok, 'gamut.open(path) opens a file', @() gamut.OpenStudy(path));
study = gamut.open(path);
saved = fullfile(tmp, 'study.mat');
save(saved, 'study');
loaded = load(saved);
refused(ok, 'is closed', @() loaded.study.nRows);
ok(study.nRows == 1, 'the study that was saved stays open');
study.close();
text = fullfile(tmp, 'text.gamut');
writelines("mine", text);
refused(ok, 'HDF5', @() gamut.open(text));
% A file of a later version says so, and is not called one that is not of gamut/1.
newer = fullfile(tmp, 'newer.gamut');
copyfile(path, newer);
h = H5F.open(newer, 'H5F_ACC_RDWR', 'H5P_DEFAULT');
H5A.delete(h, 'NEEDS_GAMUT_3.1_OR_LATER');
H5F.close(h);
h5writeatt(newer, '/', 'NEEDS_GAMUT_3.9_OR_LATER', 'something new');
refused(ok, '3.9', @() gamut.open(newer));
% One that is damaged says what is wrong with it.
h = H5F.open(path, 'H5F_ACC_RDWR', 'H5P_DEFAULT');
k = H5D.open(h, 'k');
H5A.delete(k, 'units');
H5D.close(k);
H5F.close(h);
refused(ok, 'units', @() gamut.open(path));
end

function meshes(tmp, ok)
for given = {{'points are', zeros(3, 4)}, {'points are', 'p'}, {'points are', zeros(3, 2, 2)}, {'cells are', zeros(3, 2), {5, [1 4]}}, ...
        {'cell type', zeros(3, 2), {300, [1 4], [1 2 3]}}, {'whole numbers', zeros(3, 2), {5, [1 4], [1.5 2 3]}}, ...
        {'whole numbers', zeros(3, 2), {5, [1 4], [1 2; 3 1]}}, {'pointIds: 1 given for 3', zeros(3, 2), [], 'pointIds', 1}, ...
        {'no setting "point_data"', zeros(3, 2), [], 'point_data', 1}, {'pointData is a struct', zeros(3, 2), [], 'pointData', 1}}
    refused(ok, given{1}{1}, @() gamut.Mesh(given{1}{2:end}));
end
m = wing(0, 0);
ok(strcmp(strtrim(evalc('disp(m)')), sprintf(['Mesh\n  points      4, 3 coordinates each\n  cells       2\n  point data  velocity\n' ...
    '  cell data   pressure'])), 'a mesh shows what is on it');
bad = fullfile(tmp, 'refused.gamut');
study = gamut.create(bad, format="gamut/2", meshes=struct('wing', 'm'), results=struct('cl', '1'));
m.cellOffsets = int64([1; 4]);
refused(ok, 'one more entry than there are cells', @() study.addRun(struct('cl', 1), mesh=m));
m = gamut.Mesh(zeros(3, 2), [], pointIds=[5 6 7]);
m.points(4, :) = [1 1];
refused(ok, 'pointIds has 3 for 4', @() study.addRun(struct('cl', 1), mesh=m));
m.pointIds = [];
ok(isequal(m.pointIds, int64(0:3).') && isa(m.pointIds, 'int64'), 'IDs that are counted follow the points');
ok(same(gamut.Mesh(int32([1 2])).points, [1 2]) && same(gamut.Mesh(single([1 2])).points, single([1 2])), 'the type of points');
delete(study);
ok(~isfile(bad), 'a study without a run leaves nothing');

% The faces that the help of gamut.Mesh draws.
f = figure('Visible', 'off');
m = wing(0, 3);
h = patch(Faces=reshape(m.cellConnectivity, 3, []).', Vertices=m.points, FaceVertexCData=m.cellData.pressure, FaceColor="flat");
ok(isequal(double(h.Faces), [1 2 3; 2 4 3]), 'a mesh indexes its own points');
close(f);
end

function nothing_of_a_refused_run(tmp, ok)
% Whatever refuses a run, this layer or the core, the study is as it was, and is
% finished without it.
quad = @(moved) gamut.Mesh([0 0; 1 0; 0 1; 1 1] + [moved 0], {[5 5], [1 4 7], [1 2 3 2 4 3]});
path = fullfile(tmp, 'nothing.gamut');
for format = {'gamut/1', 'gamut/2'}
    for varies = {'', 'points', 'mesh'}
        in = @(what) sprintf('%s in %s, varies "%s"', what, format{1}, varies{1});
        shape = struct('units', 'm');
        if ~isempty(varies{1}), shape.varies = varies{1}; end
        study = gamut.create(path, format=format{1}, results=struct('cl', '1', 'p', struct('units', 'Pa', 'at', 'node')), ...
            labels=struct('s', 'status'), meshes=struct('mesh', shape), ...
            meshLabels=struct('z', struct('at', 'cell', 'categories', ["wall" "inlet"])));
        for k = 1:3
            moved = k * ~isempty(varies{1});
            own = quad(moved);
            own.pointData.p = k * [1 1 1 1];
            own.cellData.z = ["wall" "inlet"];
            other = own;
            other.cellData.z = ["wall" "sky"];
            text = own;
            text.cellOffsets = [1 4];
            zone = own;
            zone.cellData = struct('z', {{1, 2}});
            good = struct('cl', k, 's', 'a');
            for odd = {{setfield(good, 'cl', [1 2]), own}, {setfield(good, 'cl', @sin), own}, {setfield(good, 'cl', 'good'), own}, ...
                    {setfield(good, 's', ["a" "b"]), own}, {setfield(good, 'q', 2), own}, {rmfield(good, 'cl'), own}, ...
                    {setfield(good, 'cl', {1}), own}, {good, other}, {good, text}, {good, zone}, {good, 7}} %#ok<SFLD>
                refused(ok, '', @() study.addRun(odd{1}{1}, mesh=odd{1}{2}));
            end
            refused(ok, 'whole', @() study.addRun(good, mesh=own, rowId=1.5));
            good.s = char('a' + mod(k - 1, 2));
            ok(study.addRun(good, mesh=own) == k - 1, in('the ID of a run after refused ones'));
        end
        refused(ok, 'numbers are needed', @() study.addRun(struct('cl', @sin, 's', 'a')));
        study.close();                       % the last refusal has not left a run begun
        study = gamut.open(path);
        ok(isequal(study.values('cl'), [1; 2; 3]) && isequal(study.values('s'), ["a"; "b"; "a"]) && ...
            isequal(study.describe('s').categories, {'a'; 'b'}), in('the runs that were accepted'));
        for k = 1:3
            m = study.mesh(row=k);
            ok(m.points(1, 1) == k * ~isempty(varies{1}) && isequal(m.pointData.p, k * ones(4, 1)) && ...
                isequal(m.cellData.z, ["wall"; "inlet"]), in('their meshes'));
        end
        study.close();
        delete(path);
    end
end
end

function whole_labels(tmp, ok)
% Whole numbers on a mesh are doubles as MATLAB writes them, and in the order given.
for format = {'gamut/1', 'gamut/2'}
    path = fullfile(tmp, ['whole labels ' format{1}(end) '.gamut']);
    study = gamut.create(path, format=format{1}, results=struct('p', struct('units', 'Pa', 'at', 'node')), meshes=struct('mesh', 'm'), ...
        meshLabels=struct('zone', struct('at', 'node'), 'patch', struct('at', 'cell')));
    last = 9;
    if strcmp(format{1}, 'gamut/2'), last = int64(2)^53 + 1; end      % gamut/1 keeps them as int32
    m = bare(0);
    m.pointData = struct('zone', [3 1 2 last], 'p', 1:4);
    m.cellData.patch = [4 5];
    study.addRun([], mesh=m);
    m.cellData.patch = [4 5.5];
    refused(ok, 'patch must be whole numbers', @() study.addRun([], mesh=m));
    study.close();
    if strcmp(format{1}, 'gamut/1')
        study = gamut.open(path, mode="a");
        m.cellData.patch = [4 5];
        study.addRun([], mesh=m);
        study.close();
    end
    study = gamut.open(path);
    ok(same(study.values('zone'), int64([3; 1; 2; last])) && same(study.values('patch'), int64([4; 5])) && ...
        isequal(fieldnames(study.mesh(row=1).pointData), {'p'; 'zone'}), ['whole numbers on a mesh in ' format{1}]);
    study.close();
end
end

function units_of_a_mesh(tmp, ok)
path = fullfile(tmp, 'mm.gamut');
study = gamut.create(path, format="gamut/2", results=struct('cl', '1'), meshes=struct('w', 'mm'));
study.addRun(struct('cl', 1), mesh=bare(0));
study.close();
study = gamut.open(path);
given = study.mesh('w');
study.close();
metres = given;
metres.points = given.points / 1000;
metres.units = "m";
for format = {'gamut/1', 'gamut/2'}
    path = fullfile(tmp, ['m' format{1}(end) '.gamut']);
    study = gamut.create(path, format=format{1}, results=struct('cl', '1'), meshes=struct('mesh', 'm'));
    refused(ok, 'its points are in mm, and it is declared in m', @() study.addRun(struct('cl', 1), mesh=given));
    study.addRun(struct('cl', 1), mesh=metres);
    study.close();
end
study = gamut.create(fullfile(tmp, 'units by column.gamut'), format="gamut/2", nRows=1);
refused(ok, 'in mm', @() study.addMesh('w', given, units='m'));
refused(ok, 'in mm', @() study.addMesh('w', given, units='m', varies='mesh'));
study.addMesh('w', metres, units='m');
study.close();
given.units = 3;
study = gamut.create(fullfile(tmp, 'units.gamut'), results=struct('cl', '1'), meshes=struct('mesh', 'm'));
refused(ok, 'units must be text', @() study.addRun(struct('cl', 1), mesh=given));
end

function runs_added(tmp, ok)
% gamut.open(path, mode="a") takes a run as the study that wrote the file did.
s = @(varargin) struct(varargin{:});
for varies = {'', 'points', 'mesh'}
    in = @(what) sprintf('%s where varies is "%s"', what, varies{1});
    shape = s('units', 'm');
    if ~isempty(varies{1}), shape.varies = varies{1}; end
    declared = {'inputs', s('a', s('units', '1', 'role', 'design'), 'n', s('units', '1', 'role', 'design', 'dtype', 'int64'), ...
        'w', s('units', 'K', 'role', 'condition', 'length', 3)), ...
        'results', s('cl', '1', 'p', s('units', 'Pa', 'at', 'node'), 'u', s('units', 'm s-1', 'at', 'node', 'vector', ["x" "y"])), ...
        'labels', s('s', 'status'), 'meshes', s('mesh', shape), 'meshLabels', s('z', s('at', 'cell', 'categories', ["wall" "inlet"]))};
    path = fullfile(tmp, 'added.gamut');
    whole = fullfile(tmp, 'whole.gamut');
    values = @(k) s('a', k, 'n', int64(2)^53 + k, 'w', k * [1 2 3], 'cl', k, 's', sprintf('s%d', k));
    study = gamut.create(path, 'format', 'gamut/1', declared{:});
    for k = 0:1
        study.addRun(values(k), mesh=moving(k, varies{1}));
        copyfile(path, whole);               % each run is on the disk, whatever ends the program
        seen = gamut.open(whole);
        ok(seen.nRows == k + 1 && isequal(seen.values('cl'), (0:k).'), in('a run on the disk'));
        seen.close();
        delete(whole);
    end
    study.close();
    study = gamut.open(path, mode="a");
    ok(study.addRun(values(2), mesh=moving(2, varies{1})) == 2, in('a run added with its mesh'));
    refused(ok, 'run 4: cl is missing', @() study.addRun(rmfield(values(3), 'cl'), mesh=moving(3, varies{1})));
    odd = moving(3, varies{1});
    odd.pointData.p = 1e39 * ones(4, 1);
    refused(ok, 'too large for float32', @() study.addRun(values(3), mesh=odd));
    refused(ok, 'numbers are needed', @() study.addRun(setfield(values(3), 'cl', @sin), mesh=moving(3, varies{1}))); %#ok<SFLD>
    refused(ok, 'not both', @() study.addRun(values(3), 'mesh', odd, 'fields', s('p', 1:4)));
    refused(ok, 'a mesh is a gamut.Mesh', @() study.addRun(values(3), 'mesh', 5));
    refused(ok, 'given twice', @() study.addRun(values(3), 'mesh', odd, 'mesh', odd));
    last = moving(3, varies{1});
    run = values(3);
    run.cl = 'unspecified';
    if isempty(varies{1})
        odd = moving(3, 'points');
        refused(ok, 'moved', @() study.addRun(run, mesh=odd));
        run.p = last.pointData.p;            % the mesh is in the file
        run.u = last.pointData.u;
        ok(study.addRun(run) == 3, in('a run on the mesh of the file'));
    else
        ok(study.addRun(run, mesh=last) == 3, in('a second run added'));
    end
    said = warned(@() study.addRun(values(4), mesh=with_extra(moving(4, varies{1}))));
    ok(contains(said, 'not stored: extra'), in('an array left out is named'));
    said = warned(@() study.addRun(values(5), mesh=with_extra(moving(5, varies{1}))));
    ok(isempty(said), in('and named once'));
    study.close();
    study.close();
    refused(ok, '', @() study.addRun(values(6), mesh=moving(6, varies{1})));
    study = gamut.create(whole, 'format', 'gamut/1', declared{:});
    for k = 0:5
        run = values(k);
        if k == 3, run.cl = NaN; end
        study.addRun(run, mesh=moving(k, varies{1}));
    end
    study.close();
    a = gamut.open(path);
    b = gamut.open(whole);
    ok(strcmp(strrep(evalc('disp(a)'), 'added.gamut', 'whole.gamut'), evalc('disp(b)')), in('the file is as if written at once'));
    for name = {'a', 'n', 'w', 'cl', 's'}
        ok(isequaln(a.values(name{1}), b.values(name{1})) && strcmp(class(a.values(name{1})), class(b.values(name{1}))), in(name{1}));
    end
    for k = 1:6
        x = a.mesh(row=k);
        y = b.mesh(row=k);
        ok(same(x.points, y.points) && isequal(x.pointData, y.pointData) && isequal(x.cellData, y.cellData) && ...
            isequal(x.pointData.u, (k - 1) * [1 2; 3 4; 5 6; 7 8]), in('the mesh of a row'));
    end
    refused(ok, 'mode="a"', @() a.addRun(values(7), mesh=moving(7, varies{1})));
    a.close();
    b.close();
    ok(isempty(errors_in(path)), in('a valid file'));
    delete(path);
    delete(whole);
end
end
function m = moving(k, varies)
m = gamut.Mesh([0 0; 1 0; 0 1; 1 1] + [k * ~isempty(varies) 0], {[5 5], [1 4 7], [1 2 3 2 4 3]}, ...
    pointData=struct('p', single(k) * ones(4, 1, 'single'), 'u', k * [1 2; 3 4; 5 6; 7 8]), cellData=struct('z', ["wall" "inlet"]));
if strcmp(varies, 'mesh')
    m = gamut.Mesh(m.points, {9, [1 5], [1 2 4 3]}, pointData=m.pointData, cellData=struct('z', "wall"));
end
end
function m = with_extra(m)
m.pointData.extra = 1:4;
end
function found = errors_in(path)
found = gamut.validate(path);
found = found(strcmp({found.severity}, 'error'));
end

function both_ways_to_add(tmp, ok)
% The older and the present form of addRun write to one file.
s = @(varargin) struct(varargin{:});
path = fullfile(tmp, 'both.gamut');
quad = gamut.Mesh([0 0; 1 0; 0 1; 1 1], {[5 5], [1 4 7], [1 2 3 2 4 3]});
study = gamut.create(path, 'writer', 't', 'scalars', s('cl', '1'), 'labels', s('s', 'status'), 'fields', s('p', 'Pa'), ...
    'mesh', 'shared', 'per', 'fixed', 'coordinates', s('units', 'm', 'axes', 2));
refused(ok, 'declared by its parts', @() study.addRun(s('cl', 1, 's', 'a'), 'mesh', quad));
study.setMesh(quad.points, {[5 5], [0 3 6], [0 1 2 1 3 2]});
study.addRun(s('cl', 1, 's', 'a'), 'fields', s('p', [1 1 1 1]));
study.close();
study = gamut.open(path, 'mode', 'a');
quad.pointData.p = [2 2 2 2];
study.addRun(s('cl', 2, 's', "b"), mesh=quad);
study.addRun(s('cl', 3, 's', 'c'), 'fields', s('p', [3 3 3 3]));
study.addRun(s('cl', 'unspecified', 's', 'b', 'p', 4 * [1 1 1 1]));
study.addRuns(s('cl', [5; 6], 's', {{'a'; 'b'}}), 'fields', s('p', [5 5 5 5; 6 6 6 6]));
study.addRun(containers.Map({'cl', 's', 'p'}, {7, 'a', 7 * [1 1 1 1]}));
study.close();
study = gamut.open(path);
ok(isequal(study.values('s'), ["a"; "b"; "c"; "b"; "a"; "b"; "a"]) && isequal(study.values('p', nodes=1), (1:7).'), ...
    'runs added in both ways');
ok(isequal(study.reasons('cl'), [""; ""; ""; "unspecified"; ""; ""; ""]), 'and one without a value');
study.close();
study = gamut.open(path, mode="a");       % ended without close, it keeps what it was given
study.addRun(s('cl', 8, 's', 'a'), mesh=quad);
clear study
study = gamut.open(path);
ok(study.nRows == 8, 'a study that is cleared keeps its runs');
study.close();
end

function vectors_by_column(tmp, ok)
path = fullfile(tmp, 'vectors.gamut');
quad = gamut.Mesh([0 0; 1 0; 0 1; 1 1], {[5 5], [1 4 7], [1 2 3 2 4 3]});
one = gamut.Mesh([0 0; 1 0; 0 1], {5, [1 4], [1 2 3]});
u = {[0 1; 2 3; 4 5; 6 7], [10 11; 12 13; 14 NaN]};
study = gamut.create(path, format="gamut/2", nRows=2);
study.addMesh('w', [quad one], units='m', varies='mesh');
study.addMesh('f', quad, units='m');
refused(ok, '4 x 2', @() study.addQuantity('u', 'm s-1', u([2 1]), mesh='w', vector=["x" "y"]));
study.addQuantity('u', 'm s-1', {u{1}, {u{2}, ["" ""; "" ""; "" "failed"]}}, mesh='w', vector=["x" "y"], role='result');
study.addQuantity('v', 'm s-1', @(k) u{1} + k, mesh='f', vector=["x" "y"]);
study.addQuantity('c', '1', {[1 2], 3}, mesh='w', at='cell');       % one cell is one number
study.close();
study = gamut.open(path, check="all");
ok(isequal(study.names('vectors'), {'u'; 'v'}) && isequal(study.values('u', rows=1), u{1}) && ...
    isequaln(study.values('u', rows=2), u{2}) && isequal(study.values('v', rows=2), u{1} + 2), 'vectors in parts');
ok(isequal(study.reasons('u', rows=2), ["" ""; "" ""; "" "failed"]) && isequal(study.values('c', rows=2), 3) && ...
    isequal(study.mesh('w', row=1).cellData.c, [1; 2]), 'on a mesh of each row');
study.close();
end

function types_of_points(tmp, ok)
quad = @(moved, type) gamut.Mesh(cast([0 0; 1 0; 0 1; 1 1] + [moved 0], type));
for given = {{'', 'single', false}, {'', 'double', true}, {'double', 'single', true}, {'single', 'single', true}}
    [type, first, holds] = given{1}{:};
    path = fullfile(tmp, 'points.gamut');
    shape = struct('units', 'm', 'varies', 'points');
    if ~isempty(type), shape.dtype = type; end
    study = gamut.create(path, format="gamut/1", results=struct('cl', '1'), meshes=struct('mesh', shape));
    study.addRun(struct('cl', 1), mesh=quad(0, first));
    if holds
        study.addRun(struct('cl', 1), mesh=quad(0.1, 'double'));
    else
        refused(ok, 'Declare the dtype of the mesh', @() study.addRun(struct('cl', 1), mesh=quad(0.1, 'double')));
    end
    study.close();
    study = gamut.open(path);
    want = 'double';
    if strcmp(type, 'single') || ~holds, want = 'single'; end
    if holds, ok(isequal(double(study.mesh(row=2).points), double(cast(quad(0.1, 'double').points, want))), 'the type of the points'); end
    study.close();
    delete(path);
end
refused(ok, 'float64', @() gamut.create(path, format="gamut/2", meshes=struct('w', struct('units', 'm', 'dtype', 'single'))));
end

function what_matlab_would_change(tmp, ok)
s = @(varargin) struct(varargin{:});
for format = {'gamut/1', 'gamut/2'}
    path = fullfile(tmp, 'types.gamut');
    make = @(varargin) gamut.create(path, 'format', format{1}, varargin{:});
    % Nothing that is given is dropped or read as something else.
    for given = {{'title must be text', 'title', 3}, {'list of texts', 'labels', s('g', s('categories', [2 1]))}, ...
            {'a text is missing', 'labels', s('g', s('categories', ["a" missing]))}, {'value is a number', 'constants', s('k', {{true, '1'}})}, ...
            {'value is one number', 'constants', s('k', {{[1 2], '1'}})}, {'above int64', 'constants', s('k', {{intmax('uint64'), '1'}})}, ...
            {'format must be text', 'format', 2}, {'one struct per cell', 'labels', s('g', s('categories', {'a', 'b'}))}}
        if strcmp(given{1}{2}, 'format'), f = @() gamut.create(path, given{1}{2:end}); else, f = @() make(given{1}{2:end}); end
        refused(ok, given{1}{1}, f);
        ok(~isfile(path), 'no file after a refusal');
    end
    study = make('results', s('sigma', s('units', '1', 'of', 'y', 'statistic', 'std'), 'y', '1', 'f', '1'), ...   % what it is of comes later
        'inputs', s('n', s('units', '1', 'role', 'design', 'dtype', 'int64'), 'x', s('units', '1', 'role', 'condition')), 'labels', s('ok', s('categories', [false true])), ...
        'constants', s('narrow', {{single(0.1), '1'}}, 'count', {{uint8(200), '1'}}));
    run = s('sigma', 0.5, 'y', 1, 'f', single(0.1), 'n', 1, 'x', 1, 'ok', true);
    kinds = {'int8', 'uint8', 'int16', 'uint16', 'int32', 'uint32', 'int64', 'uint64', 'single', 'double'};
    for k = 1:numel(kinds)
        run.n = cast(100 + k, kinds{k});
        run.x = run.n;
        run.y = run.n;
        run.ok = mod(k, 2) == 0;
        study.addRun(run);
    end
    for odd = {uint64(2)^63, int64(2)^53 + 1, true, "1", '1', 1i, sparse(1), [], missing, seconds(1), {1}, @sin}
        refused(ok, 'x', @() study.addRun(setfield(run, 'x', odd{1}))); %#ok<SFLD>
    end
    for odd = {0.5, NaN, uint64(2)^63, 2^63}
        refused(ok, 'n', @() study.addRun(setfield(run, 'n', odd{1}))); %#ok<SFLD>
    end
    for odd = {1, string(missing), ["a" "b"], ['a'; 'b'], categorical("a", "b"), []}
        refused(ok, 'ok', @() study.addRun(setfield(run, 'ok', odd{1}))); %#ok<SFLD>
    end
    refused(ok, 'not a table', @() study.addRun(struct2table(run)));
    refused(ok, 'one struct is needed', @() study.addRun([run run]));
    study.close();
    study = gamut.open(path);
    ok(same(study.values('n'), int64(101:110).') && same(study.values('x'), (101:110).') && same(study.values('y'), (101:110).'), ...
        ['every class of number in ' format{1}]);
    ok(isequal(study.values('ok'), repmat(["false"; "true"], 5, 1)) && isequal(study.describe('ok').categories, {'false'; 'true'}), 'logicals');
    ok(same(study.values('narrow'), single(0.1)) && same(study.values('count'), 200), 'constants of a type');
    ok(isequal(study.values('x', rows=uint8([2 1])), [102; 101]) && isequal(study.values('x', rows=[]), zeros(0, 1)) && ...
        isequal(study.values('x', rows=[2 2]), [102; 102]), 'positions of any class');
    study.close();
    delete(path);
end
end

function ended_studies(tmp, ok)
% A handle, a copy of one, or the gateway: none is used after its end.
path = fullfile(tmp, 'ended.gamut');
study = gamut.create(path, format="gamut/2", results=struct('y', '1'));
copy = study;
study.addRun(struct('y', 1));
clear gamut_mex                              % held while a study is open
copy.addRun(struct('y', 2));
saved = [tempname(tmp) '.mat'];
save(saved, 'study');
loaded = load(saved);
refused(ok, 'is closed', @() loaded.study.addRun(struct('y', 3)));
clear loaded
writelines("mine", path);
refused(ok, 'ended.gamut', @() study.close());
said = warned(@() delete(study));
ok(isempty(said), 'a study whose close was refused does not say it again');
ok(strcmp(id_of(@() copy.addRun(struct('y', 3))), 'MATLAB:class:InvalidHandle'), 'a copy is the same study');
ok(readlines(path, 'EmptyLineRule', 'skip') == "mine", 'the file at the path is untouched');
delete(path);
study = gamut.open(path, mode="a");
ok(isequal(study.rowIds, int64([0; 1])), 'recovered IDs after a refused close');
study.close();
study = gamut.open(path);
ok(isequal(study.values('y'), [1; 2]), 'closing without adding runs saves the recovered values');
study.close();
% Clearing without an explicit close must also say where to find the runs.
path = fullfile(tmp, 'cleared.gamut');
study = gamut.create(path, format="gamut/2", results=struct('y', '1'));
study.addRun(struct('y', 3));
writelines("mine", path);
said = warned(@() delete(study));
ok(contains(said, 'cleared.gamut.unfinished') && readlines(path, 'EmptyLineRule', 'skip') == "mine", ...
    'clearing reports a failed save without replacing the other file');
delete(path);
study = gamut.open(path, mode="a");
study.close();
study = gamut.open(path);
ok(study.values('y') == 3, 'the run from the cleared study can be recovered');
study.close();
path = fullfile(tmp, 'ended-columns.gamut');
study = gamut.create(path, format="gamut/2", nRows=2);
seen = 0;
refused(ok, 'is closed', @() study.addQuantity('y', '1', @(k) closes(study, k)));
ok(seen == 0 && ~isvalid(study), 'a study that ends while a column is written');
study = gamut.create(path, format="gamut/2", nRows=2);
ok(strcmp(id_of(@() study.addQuantity('y', '1', @stops)), 'my:own'), 'an error of the caller''s own function');
study.addQuantity('y', '1', [1 2]);
study.close();
study = gamut.open(path);
again = study;
study.close();
refused(ok, 'closed', @() again.values('y'));
end

% n triangles in a row, which have n + 2 points.
function m = strip(n)
k = (0:n + 1)';
m = gamut.Mesh([floor(k / 2) mod(k, 2)], {5 * ones(1, n), 1:3:3 * n + 1, reshape([1; 2; 3] + (0:n - 1), 1, [])});
end

function runs_that_miss_values(tmp, ok)
path = fullfile(tmp, 'taps.gamut');
no = @(words, f) refused(ok, words, f);
square = gamut.Mesh([0 0; 1 0; 0 1; 1 1], {[5 5], [1 4 7], [1 2 3 2 4 3]});
cp = [0; NaN; 2; NaN];
u = reshape(1:8, 4, 2);
u(3, 2) = NaN;
full = struct('cl', 0.5, 'cp', 0:3, 'u', reshape(1:8, 4, 2), 'peaks', 1:3);
with = @(varargin) cell2struct([struct2cell(rmfield(full, varargin(1:2:end))); varargin(2:2:end)'], ...
    [fieldnames(rmfield(full, varargin(1:2:end))); varargin(1:2:end)']);
declared = {'format', 'gamut/2', 'results', struct('cl', '1', 'cp', struct('units', '1', 'at', 'node'), ...
    'u', struct('units', 'm s-1', 'at', 'node', 'vector', ["x" "y"]), 'peaks', struct('units', 'Hz', 'axes', "mode")), ...
    'axes', struct('mode', 3), 'meshes', struct('wing', 'm')};
study = gamut.create(path, declared{:});
why = repmat("", 4, 2);
why(3, 2) = "not observed";
study.addRun(with('cp', cp, 'u', u, 'peaks', [1 NaN NaN]), mesh=square, ...
    reasons=struct('cp', ["" "failed" "" "withheld"], 'u', why, 'peaks', uint8([0 5 5])));
study.addRun(with('cl', NaN, 'cp', single(cp), 'u', u), reasons=struct('cp', 'failed', 'u', "withheld", 'cl', 'not applicable'));
tapped = square;
tapped.pointData = struct('cp', cp);
study.addRun(rmfield(full, 'cp'), mesh=tapped, reasons=struct('cp', {{'', 'failed', '', 'withheld'}}));
run = with('cp', cp);
for c = {{'holds NaN at node 2, and its reasons have none there', run, struct('cp', ["" "" "failed" ""])}, ...
        {'and a reason why it is missing. A missing value is NaN', run, struct('cp', ["failed" "failed" "" "withheld"])}, ...
        {'an array of 3 numbers and its values an array of 4 numbers', run, struct('cp', ["" "failed" ""])}, ...
        {'an array of 2 x 4 and its values an array of 4 x 2', run, struct('u', repmat("", 2, 4))}, ...
        {'lost', run, struct('cp', 'lost')}, {'the reason "lost" is none of', run, struct('cp', ["" "lost" "" ""])}, ...
        {'missing string', run, struct('cp', ["" missing "" ""])}, {'uint8 codes', run, struct('cp', [0 2 0 2])}, ...
        {'cq has reasons and is no declared result', run, struct('cq', 'failed')}, ...
        {'has reasons too', with('cl', 'failed'), struct('cl', 'withheld')}, {'reasons: give one struct', run, 'failed'}}
    no(c{1}{1}, @() study.addRun(c{1}{2}, reasons=c{1}{3}));
end
said = evalc('study.close();');
ok(~contains(said, 'gamut'), ['each has its reason, so there is nothing to say: ' said]);
study = gamut.open(path, check="all");
f = "failed"; w = "withheld"; x = "unspecified";
ok(isequal(study.reasons('cp'), ["" f "" w; "" f "" f; "" f "" w]) && isequaln(study.values('cp', rows=1), cp), 'why some values of a run are missing');
ok(isequal(study.reasons('u', rows=1), why) && isequaln(study.values('u', rows=1), u) && ...
    isequal(study.reasons('u', rows=2), ["" ""; "" ""; "" w; "" ""]), 'reasons turn around as the values do');
ok(isequal(study.reasons('peaks', rows=1), [""; "not applicable"; "not applicable"]) && isequal(study.reasons('cl'), [""; "not applicable"; ""]), ...
    'reasons as codes, and of one number');
study.close();
delete(path);
% NaN alone is taken too, and counted once when the study is closed.
study = gamut.create(path, declared{:});
study.addRun(with('cl', NaN, 'cp', cp), mesh=square);
said = evalc('study.addRun(with(''cp'', NaN));');
ok(isempty(said), 'a run with NaN is taken without a word');
said = printed(@() study.close());
ok(count(said, '7 values of cl and cp are NaN without a reason, first in run 1') == 1, ...
    ['the NaN without a reason are counted once: ' said]);
study = gamut.open(path);
ok(isequal(study.reasons('cp'), ["" x "" x; x x x x]) && isequal(study.reasons('cl'), [x; ""]), 'and are unspecified');
study.close();
study = gamut.create([path '1'], format="gamut/1", results=struct('cl', '1'));
no('gamut/1 has no place for why a value is missing', @() study.addRun(struct('cl', NaN), reasons=struct('cl', 'failed')));
study.addRun(struct('cl', NaN));
study.close();
% An axis of one is one number in MATLAB.
study = gamut.create([path '2'], format="gamut/2", results=struct('y', struct('units', '1', 'axes', "k")), axes=struct('k', 1));
study.addRun(struct('y', NaN), reasons=struct('y', uint8(2)));
study.addRun(struct('y', 3), reasons=struct('y', uint8(0)));
study.addRun(struct('y', NaN), reasons=struct('y', "withheld"));
study.close();
study = gamut.open([path '2']);
ok(isequal(study.reasons('y'), [f; ""; w]), 'a reason for one number of an axis');
study.close();
end

function columns_that_miss_values(tmp, ok)
path = fullfile(tmp, 'gaps.gamut');
no = @(words, f) refused(ok, words, f);
a = [0 NaN; 1 2; NaN NaN];
f = "failed"; w = "withheld"; x = "unspecified";
study = gamut.create(path, format="gamut/2", nRows=3, axes=struct('k', 2));
said = printed(@() study.addQuantity('a', '1', a, axes="k", role="result"));
ok(isempty(said), ['close says it of all columns: ' said]);
said = evalc(['study.addQuantity(''b'', ''1'', a, axes="k", reasons="failed");' ...
    'study.addQuantity(''c'', ''1'', @(k) a(k, :), axes="k", reasons=''failed'');' ...
    'study.addQuantity(''d'', ''1'', {{a(1:2, :), "withheld"}, {a(3, :), ["failed" "not observed"]}}, axes="k");']);
ok(isempty(said), ['nothing where each has its reason: ' said]);
no('e holds NaN in row 1', @() study.addQuantity('e', '1', [NaN 1 2], role='design'));
no('its reasons have none there', @() study.addQuantity('e', '1', [NaN 1 2], reasons=["" "" ""]));
no('lost', @() study.addQuantity('e', '1', [NaN 1 2], reasons='lost'));
no('lost', @() study.addQuantity('e', '1', {{1, 'lost'}, 1, 2}));
study.addQuantity('e', '1', [NaN 1 2], reasons='not applicable');
study.close();
study = gamut.open(path, check="all");
ok(isequal(study.reasons('a'), ["" x; "" ""; x x]) && isequal(study.reasons('b'), ["" f; "" ""; f f]) && ...
    isequal(study.reasons('c'), study.reasons('b')) && isequal(study.reasons('d'), ["" w; "" ""; f "not observed"]) && ...
    isequal(study.reasons('e'), ["not applicable"; ""; ""]), 'one reason for all of a column, or of a part');
study.close();
end

function runs_without_a_mesh(tmp, ok)
path = fullfile(tmp, 'failed.gamut');
no = @(words, f) refused(ok, words, f);
study = gamut.create(path, format="gamut/2", results=struct('mass', 'kg', 'p', struct('units', 'Pa', 'at', 'node'), ...
    'q', struct('units', '1', 'at', 'cell'), 'flap', 'degree'), meshes=struct('part', struct('units', 'm', 'varies', 'mesh')), ...
    meshLabels=struct('patch', struct('at', 'node', 'categories', ["wall" "hole"])));
% The first run is one of them: nothing is known of the mesh yet.
study.addRun(struct('mass', 'failed', 'flap', 5), mesh='failed');
run = struct('mass', 1, 'flap', "not applicable");
study.addRun(run, mesh=solved(3));
study.addRun(run, meshes=struct('part', "withheld"));
no('not "meshing failed"', @() study.addRun(run, mesh="meshing failed"));
no('part is missing', @() study.addRun(run));
no('or as text the reason why there is none, not a double', @() study.addRun(run, mesh=3));
no('p is given, and the run has no part', @() study.addRun(setfield(run, 'p', ones(4, 1)), mesh='failed')); %#ok<SFLD>
study.addRun(run, mesh=solved(1));
study.close();
study = gamut.open(path, check="all");
ok(isequal(study.reasons('part'), ["failed"; ""; "withheld"; ""]) && isequal(study.reasons('part', rows=3), "withheld"), 'why a run has no mesh');
ok(isempty(study.values('p', rows=1)) && isempty(study.reasons('q', rows=3)) && isequal(study.values('p', rows=4), [1; 2; 3]) && ...
    isequal(study.values('patch', rows=4), ["wall"; "wall"; "hole"]) && study.mesh(row=2).nCells == 3, 'and the runs that have one');
[why, codes] = study.reasons('flap');
ok(isequal(why, [""; "not applicable"; "not applicable"; "not applicable"]) && same(codes, uint8([0; 5; 5; 5])) && ...
    isnan(study.values('flap', rows=2)), 'what does not apply to a run');
no('row 1 (ID 0) has no part, for the reason "failed"', @() study.mesh(row=1));
study.close();

% Several runs can share a shape that is missing.
path = fullfile(tmp, 'shared failures.gamut');
study = gamut.create(path, format="gamut/2", results=struct('y', '1'), meshes=struct('part', struct('units', 'm', 'varies', 'mesh')));
study.addRun(struct('y', 1), mesh='failed', shapeId=0);
study.addRun(struct('y', 2), mesh='failed', shapeId=0);
study.addRun(struct('y', 3), mesh=strip(2), shapeId=1);
no('the shape 0 has points in this run', @() study.addRun(struct('y', 4), mesh=strip(2), shapeId=0));
study.close();
study = gamut.open(path);
ok(isequal(study.reasons('part'), ["failed"; "failed"; ""]) && study.describe('part').nShapes == 2, 'a shape that is missing, once');
study.close();

% Where each run has the same mesh, or the file no place for the reason, the core says so.
for c = {{'gamut/2', [], 'the same in every run'}, {'gamut/2', 'points', 'Declare varies as "mesh"'}, ...
        {'gamut/1', 'mesh', 'gamut/1 has no place for a run without a mesh'}}
    path = [tempname(tmp) '.gamut'];
    study = gamut.create(path, format=c{1}{1}, results=struct('y', '1'), meshes=struct('mesh', struct('units', 'm', 'varies', c{1}{2})));
    no(c{1}{3}, @() study.addRun(struct('y', 1), mesh='failed'));
    study.addRun(struct('y', 1), mesh=strip(2));
    study.close();
end
study = gamut.open(path, mode="a");
no('gamut/1 has no place for a run without a mesh', @() study.addRun(struct('y', 1), mesh='failed'));
study.close();
end
function m = solved(n)
m = strip(n);
m.pointData = struct('p', n + (0:n + 1)', 'patch', [repmat("wall", n + 1, 1); "hole"]);
m.cellData = struct('q', 0.5 * (1:n));
end

function meshes_that_some_rows_lack(tmp, ok)
no = @(words, f) refused(ok, words, f);
meshes = {'failed', strip(3), "withheld", strip(1)};
for given = {{meshes}, {@(k) meshes{k}}, {@(k) meshes{k}, 'counts', {[0 5 0 3], [0 3 0 1], 12}}}
    path = [tempname(tmp) '.gamut'];
    study = gamut.create(path, format="gamut/2", nRows=4);
    study.addMesh('part', given{1}{1}, 'units', 'm', 'varies', 'mesh', given{1}{2:end});
    study.addQuantity('p', 'Pa', {zeros(0, 1), ones(5, 1), zeros(0, 1), ones(3, 1)}, mesh='part', role='result');
    study.close();
    study = gamut.open(path, check="all");
    ok(isequal(study.reasons('part'), ["failed"; ""; "withheld"; ""]) && study.mesh(row=4).nCells == 1 && ...
        study.describe('part').dimensions == 2, 'why some rows have no mesh, by column');
    study.close();
end
path = fullfile(tmp, 'none.gamut');
study = gamut.create(path, format="gamut/2", nRows=2);
no('give one gamut.Mesh', @() study.addMesh('part', 'failed', units='m'));
no('a gamut.Mesh for each row', @() study.addMesh('part', 'failed', units='m', varies='mesh'));
no('have the same points', @() study.addMesh('part', {'failed', strip(1)}, units='m', varies='points'));
no('lost', @() study.addMesh('part', {'lost', strip(1)}, units='m', varies='mesh'));
study.addMesh('part', {'failed', 'failed'}, units='m', varies='mesh');
study.close();
study = gamut.open(path);
ok(isequal(study.reasons('part'), ["failed"; "failed"]) && study.describe('part').dimensions == 3, 'no row has the mesh');
study.close();
end

function notes_of_a_study_that_grows(tmp, ok)
no = @(words, f) refused(ok, words, f);
at = @(name) fullfile(tmp, ['note ' name '.gamut']);
base = night(at('a'), 0, struct('solver', 'v1', 'setup', "coarse", 'tolerance', 0.5));
said = printed(@() base.createRevision(night(at('b'), 2, []), 2, at('two'), notes=struct('setup', 'fine from run 2', 'checked_by', "L", 'n', int64(3))));
ok(count(said, 'the note "setup" was "coarse" and is now "fine from run 2"') == 1 && ~contains(said, 'the note "checked_by"'), ['what is replaced is told: ' said]);
two = gamut.open(at('two')).notes;
ok(isequal(keys(two), {'checked_by', 'n', 'setup', 'solver', 'tolerance'}) && strcmp(two('setup'), 'fine from run 2') && ...
    strcmp(two('solver'), 'v1') && same(two('n'), int64(3)) && two('tolerance') == 0.5, 'notes are added and replaced');
% The same notes contradict nothing, and what the added file alone says is asked for.
base.createRevision(night(at('c'), 4, struct('solver', 'v1', 'tolerance', 0.5)), 2, at('three'));
ok(isequal(values(gamut.open(at('three')).notes), values(base.notes)), 'the same notes stay');
other = night(at('d'), 6, struct('solver', 'v2'));
no('of the file that is added says "v2", and that of the study "v1"', @() base.createRevision(other, 2, at('four')));
no('notes must be one struct', @() base.createRevision(other, 2, at('four'), notes='later runs'));
no('notes are an option of a call that joins two studies', @() ours(@() gamutexchange.repack(at('d'), at('four'), 'notes', struct('solver', 'v3'))));
ok(~isfile(at('four')), 'a refused revision leaves no file');
base.createRevision(other, 2, at('four'), 'notes', {'solver', 'v1, and v2 from run 6'; 'mesh.size', 2});     % as setNotes takes them
four = gamut.open(at('four')).notes;
ok(strcmp(four('solver'), 'v1, and v2 from run 6') && four('mesh.size') == 2, 'notes in pairs');
% Late results in the same way.
late = gamut.create(at('late'), format="gamut/2", rowIds=[0 1], computedFromVersionId=base.describe().versionId, notes=struct('loads', 'solver C'));
late.addQuantity('a', '1', [0 1], role='design');
late.addQuantity('load', 'N', [3 4], role='result');
late.close();
late = gamut.open(at('late'));
no('says "solver C", and the study has none', @() base.addResults(late, 2, at('five')));
base.addResults(late, 2, at('five'), notes=struct('loads', 'solver C'));
five = gamut.open(at('five')).notes;
ok(strcmp(five('loads'), 'solver C') && five.Count == 4, 'a note with late results');
end
function study = night(path, first, notes)
study = gamut.create(path, format="gamut/2", inputs=struct('a', struct('units', '1', 'role', 'design')), results=struct('y', '1'), notes=notes);
for k = first:first + 1, study.addRun(struct('a', k, 'y', 2 * k), rowId=k); end
study.close();
study = gamut.open(path);
end
function ours(f)
% The error of the other package, as this one names it.
try, f(); catch err, throw(gamut.internal.ours(err, 'gamut')); end
end

function shapes_that_runs_share(tmp, ok)
for c = {{'gamut/1', 'points'}, {'gamut/1', 'mesh'}, {'gamut/2', 'points'}, {'gamut/2', 'mesh'}}
    [format, varies] = c{1}{:};
    one = strcmp(format, 'gamut/1');
    in = @(what) [what ' in ' format ' where ' varies ' varies'];
    no = @(words, f) refused(ok, words, f);
    path = [tempname(tmp) '.gamut'];
    label = 'group';
    if ~one, label = struct('role', 'group', 'categories', {{'c', 'b', 'a'}}); end
    study = gamut.create(path, format=format, inputs=struct('alpha', struct('units', 'degree', 'role', 'condition')), ...
        results=struct('p', struct('units', 'Pa', 'at', 'node')), labels=struct('case', label), ...
        meshes=struct('mesh', struct('units', 'm', 'varies', varies, 'group', 'case')));
    given = @(name, alpha) struct('alpha', alpha, 'case', name, 'p', alpha + (1:member(name, varies).nPoints));
    names = {'b', 'a', 'b', 'a'};
    for k = 1:4, study.addRun(given(names{k}, k), mesh=member(names{k}, varies)); end
    other = member('a', varies);
    other.points(1, 1) = other.points(1, 1) + 1e-9;
    words = 'one shape';
    if one, words = 'one geometry'; end
    no(words, @() study.addRun(given('a', 5), mesh=other));
    no('give the mesh of its case with every run', @() study.addRun(given('a', 5)));
    no('the label case says which shape each run has', @() study.addRun(given('a', 5), mesh=member('a', varies), shapeId=0));
    study.close();
    if one                       % a new member brings its shape
        names = [names {'a', 'c'}]; %#ok<AGROW>
        study = gamut.open(path, mode="a");
        for k = 5:6, study.addRun(given(names{k}, k), mesh=member(names{k}, varies)); end
        no('already has other geometry', @() study.addRun(given('a', 7), mesh=other));
        study.close();
    end
    study = gamut.open(path);
    if ~one, ok(isequal(study.describe('case').withoutRows, {'c'}), in('category without rows')); end
    ok(isequal(study.values('case'), string(names')) && strcmp(study.describe('mesh').group, 'case') && ...
        study.describe('mesh').nShapes == numel(unique(names)), in('each shape is stored once'));
    for k = 1:numel(names)
        m = study.mesh(row=k);
        want = member(names{k}, varies);
        ok(isequal(m.points, want.points) && isequal(m.cellConnectivity, want.cellConnectivity) && ...
            isequal(m.pointData.p, k + (1:want.nPoints)'), in(sprintf('the shape of run %d', k)));
    end
    study.close();
end
end
function m = member(name, varies)
% The cells of three members are the same where only the points vary.
k = name - 'a';
if strcmp(varies, 'mesh'), m = strip(2 + k); return; end
m = strip(2);
m.points(:, 2) = m.points(:, 2) + k;
end

function v = closes(study, k)
v = k;
if k == 2, delete(study); end
end
function v = stops(k) %#ok<INUSD,STOUT>
error('my:own', 'the solver stopped');
end
function id = id_of(f)
id = '';
try, f(); catch err, id = err.identifier; end
end
