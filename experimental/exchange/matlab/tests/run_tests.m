function run_tests(receiverDir)
% MATLAB tests of the exchange package over an installed core. After
% build_exchange, run with
%   matlab -batch "addpath('<abs>/experimental/exchange/matlab/tests'); run_tests"
% With the folder exchange_receiver NEW_DIR wrote, the tests also read its
% runs.nc, model.nc and prediction.nc:
%   matlab -batch "addpath('<abs>/experimental/exchange/matlab/tests'); run_tests('<abs>/NEW_DIR')"
here = fileparts(mfilename('fullpath'));
addpath(fileparts(here));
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

    % f fails with an error identifier beginning with id.
    function refused(f, id, what)
        checks = checks + 1;
        try
            f();
            failures = failures + 1;
            fprintf(2, 'FAIL: %s (not refused)\n', what);
        catch err
            if ~startsWith(err.identifier, id)
                failures = failures + 1;
                fprintf(2, 'FAIL: %s (%s: %s)\n', what, err.identifier, err.message);
            end
        end
    end

    function a = answer(x, units, entities, values)
        a = struct('result', x.result, 'units', units, 'dimensions', x.dimensions, ...
            'entities', entities, 'values', values);
    end

    % c is the plate's cells exactly: every class, value and order.
    function same = isPlate(c)
        same = isstruct(c) && isequal(c, plate) && isa(c.ids, 'int64') && isa(c.types, 'uint8') ...
            && isa(c.offsets, 'int64') && isa(c.nodeIds, 'int64');
    end

    % Rows 5, 6 and 7 on a plate of the cells c, the solver in the codes given.
    function st = plateQuery(c, codes)
        st = gamutexchange.newStudy();
        st.setText('file_id', 'plate-runs');
        st.setRevision(1);
        st.setText('marking', marking);
        st.setRows(int64([5; 6; 7]));
        st.addSupport('plate', 'm', plateSites, platePoints);
        st.setCells('plate', c.ids, c.types, c.offsets, c.nodeIds);
        st.addRowLabel('solver', 'categorical', solvers, codes);
        st.addRowLabel('fold', 'split', {'train', 'test'}, int32([0; 1; 0]));
        st.addCellQuantity('load', 'N', plateLoad, 'plate');
    end

ok(strcmp(gamutexchange.format(), 'gamut-draft/2'), 'the gateway calls an exchange core');

% Row and site IDs above 2^53 stay exact: big is not a double.
big = int64(9007199254740992) + int64(1);
ok(int64(double(big)) ~= big, 'big has no double');

% --- a field of 2 rows x 3 sites x 4 frequencies, with reasons ---------------

s = gamutexchange.newStudy();
s.setText('file_id', 'bench');
s.setRevision(1);
s.setText('title', 'removed below');
s.setText('title', []);
rows = [big; int64(5)];
s.setRows(rows);
siteIds = [int64(40); big + int64(2); int64(7)];
points = [0 0; 1 0; 0.5 2];
s.addSupport('probes', 'm', siteIds, points);
s.addCoordinateAxis('frequency', 'Hz', [10; 20; 40; 80]);
V = single(reshape(1:24, 2, 3, 4));   % V(row, site, frequency): no two extents equal
R = zeros(2, 3, 4, 'uint8');
V(2, 3, 4) = NaN; R(2, 3, 4) = 3;    % withheld
V(1, 2, 1) = NaN; R(1, 2, 1) = 1;    % not observed
field = {'support', 'probes', 'axes', {'frequency'}};
refused(@() s.addTypedQuantity('response', 'mm', permute(V, [3 2 1]), field{:}, ...
    'reasons', permute(R, [3 2 1])), 'gamutexchange:usage', '4x3x2 for 2x3x4 refused');
refused(@() s.addTypedQuantity('response', 'mm', permute(V, [1 3 2]), field{:}, ...
    'reasons', permute(R, [1 3 2])), 'gamutexchange:usage', '2x4x3 for 2x3x4 refused');
refused(@() s.addTypedQuantity('response', 'mm', V, field{:}, 'reasons', permute(R, [1 3 2])), ...
    'gamutexchange:usage', 'reasons of another size refused');
refused(@() s.addTypedQuantity('response', 'mm', V, field{:}, 'reasons', double(R)), ...
    'gamutexchange:usage', 'reasons that are not uint8 refused');
refused(@() s.addTypedQuantity('response', 'mm', int32(V), field{:}), ...
    'gamutexchange:usage', 'int32 values refused');
s.addTypedQuantity('response', 'mm', V, field{:}, 'reasons', R);   % the refusals left nothing
refused(@() s.addTypedQuantity('speed', 'm/s', [2.5 4]), 'gamutexchange:usage', ...
    'a row of values for a column per row refused');
s.addTypedQuantity('speed', 'm/s', [2.5; 4]);
s.addTypedQuantity('count', '1', [big; int64(3)]);
s.addConstant('area', 'm2', 0.25);
t = gamutexchange.newStudy();
refused(@() t.setRows([7; 9]), 'gamutexchange:usage', 'double row IDs refused');
% IDs are a vector: a 0 x n or n x 0 matrix is refused, not read as one.
refused(@() t.setRows(zeros(0, 3, 'int64')), 'gamutexchange:usage', '0 x 3 row IDs refused');
refused(@() t.setRows(zeros(3, 0, 'int64')), 'gamutexchange:usage', '3 x 0 row IDs refused');
refused(@() t.addSupport('flat', 'm', zeros(0, 2, 'int64'), zeros(0, 2)), 'gamutexchange:usage', ...
    '0 x 2 site IDs refused');
t.setRows(zeros(1, 0, 'int64'));
ok(isempty(t.rows()) && isequal(size(t.rows()), [0 1]), 'an empty row of IDs is no rows');
t.release();

p = fullfile(tmp, 'bench.nc');
ok(isempty(s.create(p)), 'created without a notice');
refused(@() s.create(p), 'gamutexchange:', 'an existing file is never replaced');
ok(strcmp(gamutexchange.identify(p), 'study'), 'identified as a study');
s.release();

r = gamutexchange.openStudy(p);
[fileId, present] = r.text('file_id');
ok(present && strcmp(fileId, 'bench'), 'file_id');
[title, present] = r.text('title');
ok(~present && isempty(title), 'a removed key is absent');
[revision, parent] = r.revision();
ok(isa(revision, 'int64') && revision == 1 && isempty(parent), 'revision, no parent');
ok(isequal(r.rows(), rows), 'row IDs exact above 2^53');
d = r.describe('response');
ok(strcmp(d.units, 'mm') && strcmp(d.support, 'probes') && strcmp(d.dtype, 'single') ...
    && isequal(d.size, [2 3 4]) && isequal({d.dimensions.role}, {'row', 'sites', 'axis'}) ...
    && isequal({d.dimensions.name}, {'row', 'probes', 'frequency'}) ...
    && isequal([d.dimensions.extent], [2 3 4]), 'description of the field');
[v, why] = r.values('response');
ok(isa(v, 'single') && isequal(size(v), [2 3 4]) && isequaln(v, V) && isequal(why, R), ...
    'values and reasons, 2 x 3 x 4');
% A block of the second row alone shows the order in the file, which a
% round trip through a mistaken order in both directions would not.
[v, why] = r.block('response', int64(5));
ok(isequaln(v, V(2, :, :)) && isequal(why, R(2, :, :)), 'the second row, from the file in C order');
ok(isequaln(r.block('response', [int64(5); big]), V([2 1], :, :)), 'rows in the requested order');
refused(@() r.block('response', [5; 1]), 'gamutexchange:usage', 'double row IDs refused for a block');
ok(isequal(r.values('count'), [big; int64(3)]), 'int64 values exact');
ok(isequal(r.values('speed'), [2.5; 4]), 'a column per row');
ok(isequal(r.constant('area'), 0.25), 'constant');
sp = r.support('probes');
ok(strcmp(sp.units, 'm') && sp.dimensions == 2 && isequal(sp.siteIds, siteIds) ...
    && isequal(sp.points, points), 'support: site IDs and points');
ax = r.axis('frequency');
ok(strcmp(ax.kind, 'coordinates') && strcmp(ax.units, 'Hz') && ax.length == 4 ...
    && isequal(ax.coordinates, [10; 20; 40; 80]), 'coordinate axis');
ok(isequal(r.names('axes'), {'frequency'}) && isequal(r.names('supports'), {'probes'}), 'names');
ok(isempty(r.attribution()), 'a study claims no prediction');
refused(@() r.setText('title', 'x'), 'gamutexchange:', 'an opened study refuses the builders');
r.release();
refused(@() r.rows(), 'gamutexchange:usage', 'a released study refuses reads');

% --- a mixed contract: row scalars, an array and fields ----------------------
% It takes a speed per row, a wall temperature at 2 stations and an inlet
% temperature at 4 probes, and supplies an outlet temperature at the probes
% and a heat flux per row.

marking = 'Example data for the design team';
probeIds = [int64(81); big; int64(14); int64(62)];
probePoints = [0 0 0; 0 1 0; 1 0 0; 1 1 0.5];
layout = gamutexchange.newStudy();
layout.setText('marking', marking);
layout.addSupport('probes', 'm', probeIds, probePoints);
layout.addIndexAxis('station', 2);
layout.addTypedQuantity('speed', 'm/s', zeros(0, 1));
layout.declareInput('speed', 'condition', [0.5 50]);
layout.addTypedQuantity('wall', 'K', zeros(0, 2), 'axes', {'station'});
layout.declareInput('wall', 'condition', [280 500]);
layout.addTypedQuantity('T_in', 'K', zeros(0, 4), 'support', 'probes');
layout.addTypedQuantity('T_out', 'K', zeros(0, 4), 'support', 'probes');
layout.addTypedQuantity('heat_flux', 'W m-2', zeros(0, 1));
cooling = struct('name', 'cooling', 'type', 'example.mixed/1', ...
    'inputs', {{'speed', 'wall', 'T_in'}}, ...
    'results', {{'T_out', 'temperature'; 'heat_flux', 'flux'}}, ...
    'numbers', struct('conductance', [2; 1.5], 'order', int64(2), ...
                      'calibration', uint8([0 128 255]), 'fit', struct('note', 'bench fit'), ...
                      'mask', logical([1 0 0; 1 1 0]), 'no_flags', false(0, 3), ...
                      'no_bytes', zeros(3, 0, 'uint8'), 'no_row', zeros(1, 0, 'uint8')));
modelPath = fullfile(tmp, 'model.nc');
wrong = cooling;
wrong.numbers.weights = single([1 2; 3 4]);
refused(@() layout.createContract('duct-model', 1, wrong, modelPath), 'gamutexchange:usage', ...
    'single operation data refused, not converted');
ok(isempty(layout.createContract('duct-model', 1, cooling, modelPath)), 'contract created');
ok(strcmp(gamutexchange.identify(modelPath), 'contract'), 'identified as a contract');
layout.release();

runs = gamutexchange.newStudy();
runs.setText('file_id', 'duct-runs');
runs.setRevision(1);
runs.setText('marking', marking);
runs.setRows([int64(7); big; int64(12)]);
runs.addSupport('probes', 'm', probeIds, probePoints);
runs.addIndexAxis('station', 2);
wall = [310 312; 305 306; 320 318];                          % rows x stations
Tin = [300 301 302 303; 304 305 306 307; 308 309 310 311];   % rows x probes
runs.addTypedQuantity('speed', 'm/s', [2.5; 4; 3]);
runs.addTypedQuantity('wall', 'K', wall, 'axes', {'station'});
runs.addTypedQuantity('T_in', 'K', Tin, 'support', 'probes');
runsPath = fullfile(tmp, 'runs.nc');
runs.create(runsPath);
runs.release();

model = gamutexchange.openContract(modelPath);
query = gamutexchange.openStudy(runsPath);
id = model.identity();
ok(strcmp(id.fileId, 'duct-model') && isa(id.revision, 'int64') && id.revision == 1, 'contract identity');
ok(isempty(model.parentRevision()), 'no parent revision');
ops = model.operations();
ok(isscalar(ops) && strcmp(ops.name, 'cooling') && strcmp(ops.type, 'example.mixed/1') ...
    && isequal(ops.inputs, {'speed'; 'wall'; 'T_in'}) ...
    && isequal(sortrows(ops.results), sortrows({'T_out', 'temperature'; 'heat_flux', 'flux'})), ...
    'operation: inputs in order, results with output keys');
n = model.numbers('cooling');
ok(isequal(n.conductance, [2; 1.5]) && isa(n.order, 'int64') && n.order == 2 ...
    && isequal(n.calibration, uint8([0; 128; 255])) && strcmp(n.fit.note, 'bench fit'), ...
    'operation data as stored');
ok(islogical(n.mask) && isequal(n.mask, logical([1 0 0; 1 1 0])), 'logical data of 2 x 3 as stored');
ok(islogical(n.no_flags) && isequal(size(n.no_flags), [0 3]), 'logical data of 0 x 3 keeps its extents');
ok(isa(n.no_bytes, 'uint8') && isequal(size(n.no_bytes), [3 0]), 'bytes of 3 x 0 keep their extents');
ok(isa(n.no_row, 'uint8') && isequal(size(n.no_row), [0 1]), 'an empty row of bytes is one axis');
L = model.layout();
d = L.describe('T_in');
ok(strcmp(d.support, 'probes') && isequal(d.size, [0 4]) && isequal({d.dimensions.role}, {'row', 'sites'}), ...
    'layout: a field of no rows');
d = L.describe('wall');
ok(isequal(d.size, [0 2]) && isequal({d.dimensions.role}, {'row', 'axis'}), 'layout: an array of no rows');
in = L.input('wall');
ok(strcmp(in.role, 'condition') && isequal(in.bounds, [280 500]), 'input role and bounds');
ok(isempty(L.input('T_in')), 'a field input declares no role');
[said, present] = L.text('marking');
ok(present && strcmp(said, marking), 'the model marking on the layout');
refused(@() L.setText('title', 'x'), 'gamutexchange:usage', 'a layout is read-only');

refused(@() model.prepareRequest(query, [12; 7], 'duct-pred', 1), 'gamutexchange:usage', ...
    'double row IDs refused for a request');
refused(@() model.prepareRequest(query, [int64(12); int64(99)], 'duct-pred', 1), 'gamutexchange:P3', ...
    'a row the query lacks refused');
want = [int64(12); big];
request = model.prepareRequest(query, want, 'duct-pred', 1);
% The request is a snapshot: it outlives both sources.
model.release();
query.release();
refused(@() L.describe('wall'), 'gamutexchange:usage', 'a released contract''s layout refuses reads');
ok(isequal(request.rows(), want), 'request rows after the sources are released');
inputs = request.inputs();
ok(isequal(inputs.rows(), want), 'selected rows in the requested order');
ok(isequal(inputs.block('wall', want), wall([3 2], :)), 'selected array');
ok(isequal(inputs.values('T_in'), Tin([3 2], :)), 'selected field');
m = request.model(); q = request.query(); res = request.result();
ok(strcmp(m.fileId, 'duct-model') && m.revision == 1 && strcmp(q.fileId, 'duct-runs') ...
    && q.revision == 1 && strcmp(res.fileId, 'duct-pred') && res.revision == 1, 'request identities');
x = request.expected();
ok(numel(x) == 2 && isequal(sort({x.result}), sort({'T_out', 'heat_flux'})), 'two results expected');
xo = x(strcmp({x.result}, 'T_out'));
xh = x(strcmp({x.result}, 'heat_flux'));
ok(strcmp(xo.units, 'K') && strcmp(xo.dtype, 'double') && isequal(xo.entities, probeIds) ...
    && isequal(xo.size, [2 4]) && isequal({xo.dimensions.role}, {'row', 'sites'}) ...
    && isequal({xo.dimensions.name}, {'row', 'probes'}), 'expected field, site IDs in order');
ok(strcmp(xh.units, 'W m-2') && isempty(xh.entities) && isa(xh.entities, 'int64') ...
    && isequal(xh.size, [2 1]), 'expected row result');

% The library checks declarations; these numbers stand in for a model.
Tout = inputs.values('T_in') + 1;
flux = inputs.block('speed', want) .* ((inputs.block('wall', want) - 300) * n.conductance);
good = [answer(xo, 'K', probeIds, Tout), answer(xh, 'W m-2', [], flux)];
predPath = fullfile(tmp, 'prediction.nc');
for bad = {{want, [answer(xo, 'mK', probeIds, Tout), good(2)], 'other units'}, ...
           {want, [answer(xo, 'K', probeIds([2 1 3 4]), Tout), good(2)], 'site IDs in another order'}, ...
           {want, [answer(xo, 'K', probeIds, single(Tout)), good(2)], 'another element type'}, ...
           {want, good(2), 'a result unanswered'}, ...
           {want([2 1]), good, 'rows in another order'}}
    [rowsGiven, answers, says] = bad{1}{:};
    refused(@() request.publish(rowsGiven, answers, predPath), 'gamutexchange:P9', ['refused: ' says]);
end
refused(@() request.publish(want, [answer(xo, 'K', probeIds, Tout'), good(2)], predPath), ...
    'gamutexchange:usage', 'a transposed answer refused');
refused(@() request.publish(want, [good(1), answer(xh, 'W m-2', zeros(0, 3, 'int64'), flux)], predPath), ...
    'gamutexchange:usage', 'entity IDs of 0 x 3 refused');
ok(~isfile(predPath), 'nothing published after the refusals');
ok(isempty(request.publish(want, good, predPath)), 'published after the refusals');

pred = gamutexchange.openStudy(predPath);
a = pred.attribution();
ok(strcmp(a.model.fileId, 'duct-model') && a.model.revision == 1 && strcmp(a.query.fileId, 'duct-runs') ...
    && a.query.revision == 1 && isscalar(a.operations) && strcmp(a.operations.type, 'example.mixed/1'), ...
    'attribution names both sources and the binding');
ok(isequal(pred.rows(), want), 'prediction rows in the requested order');
ok(isequal(pred.values('T_out'), Tout) && isequal(pred.values('heat_flux'), flux), 'answers stored exactly');
d = pred.describe('T_out');
ok(strcmp(d.units, 'K') && strcmp(d.support, 'probes'), 'answer declaration');
request.release();
refused(@() inputs.rows(), 'gamutexchange:usage', 'a released request''s inputs refuse reads');

% --- cells and a categorical label through a request --------------------------
% A plate of four sites and two triangles, stored as cell 7 then a cell of a
% large ID. The model takes a solver, a categorical label of int64 codes,
% and a load on each cell, in that order, and supplies a single-precision
% stress on each cell.

solvers = {'implicit'; 'explicit'; 'spare'};
plateSites = [int64(10); int64(11); int64(12); big];
platePoints = [0 0; 1 0; 1 1; 0 1];
plate = struct('ids', [int64(7); big + int64(4)], 'types', uint8([5; 5]), 'offsets', int64([0; 3; 6]), ...
    'nodeIds', [int64(10); int64(11); int64(12); int64(10); int64(12); big]);
plateLoad = [51 52; 61 62; 71 72];   % rows x cells

layout = gamutexchange.newStudy();
layout.setText('marking', marking);
layout.addSupport('plate', 'm', plateSites, platePoints);
ok(isempty(layout.cells('plate')), 'a point set has no cells');
refused(@() layout.setCells('plate', double(plate.ids), plate.types, plate.offsets, plate.nodeIds), ...
    'gamutexchange:usage', 'double cell IDs refused');
refused(@() layout.setCells('plate', plate.ids, double(plate.types), plate.offsets, plate.nodeIds), ...
    'gamutexchange:usage', 'cell types that are not uint8 refused');
refused(@() layout.setCells('plate', plate.ids, plate.types, double(plate.offsets), plate.nodeIds), ...
    'gamutexchange:usage', 'double offsets refused');
refused(@() layout.setCells('plate', plate.ids, plate.types, plate.offsets, double(plate.nodeIds)), ...
    'gamutexchange:usage', 'double node IDs refused');
layout.setCells('plate', plate.ids, plate.types, plate.offsets, plate.nodeIds);
refused(@() layout.addRowLabel('solver', 'categorical', solvers, []), 'gamutexchange:usage', ...
    'double codes refused');
refused(@() layout.addRowLabel('solver', 'categorical', solvers, zeros(0, 3, 'int64')), ...
    'gamutexchange:usage', 'codes of 0 x 3 refused');
refused(@() layout.addRowLabel('solver', 'categorical', solvers, int64(0)), 'gamutexchange:X5', ...
    'a code for a layout of no rows refused');
layout.addRowLabel('solver', 'categorical', solvers, zeros(0, 1, 'int64'));
refused(@() layout.addCellQuantity('load', 'N', zeros(0, 4), 'plate'), 'gamutexchange:usage', ...
    'a load on the plate''s sites refused as a cell field');
layout.addCellQuantity('load', 'N', zeros(0, 2), 'plate');
layout.addCellQuantity('stress', 'Pa', zeros(0, 2, 'single'), 'plate');
solve = struct('name', 'solve', 'type', 'plate.fem/1', 'inputs', {{'solver', 'load'}}, ...
    'results', {{'stress', 's'}});
plateModelPath = fullfile(tmp, 'plate-model.nc');
ok(isempty(layout.createContract('plate-model', 1, solve, plateModelPath)), 'plate contract created');
layout.release();

plateRunsPath = fullfile(tmp, 'plate-runs.nc');
q1 = plateQuery(plate, int64([1; 0; 0]));
q1.create(plateRunsPath);
q1.release();
plateRuns = gamutexchange.openStudy(plateRunsPath);
ok(isPlate(plateRuns.cells('plate')), 'cells read back: IDs exact, in stored order');
l = plateRuns.rowLabel('solver');
ok(strcmp(l.role, 'categorical') && isequal(l.categories, solvers) && isa(l.codes, 'int64') ...
    && isequal(l.codes, int64([1; 0; 0])), 'a label: its role, every category in order, int64 codes');
l = plateRuns.rowLabel('fold');
ok(isa(l.codes, 'int32') && isequal(l.codes, int32([0; 1; 0])), 'int32 codes keep their width');
ok(isequal(plateRuns.names('row_labels'), {'fold'; 'solver'}), 'row label names');
d = plateRuns.describe('load');
ok(isequal(d.size, [3 2]) && isequal({d.dimensions.role}, {'row', 'cells'}) ...
    && strcmp(d.dimensions(2).name, 'plate'), 'a cell field: rows x cells');
ok(isequal(plateRuns.cellBlock('load', 'plate', int64([7; 5])), plateLoad([3 1], :)), ...
    'a cell block in the requested row order');
refused(@() plateRuns.cellBlock('load', 'plate', [7; 5]), 'gamutexchange:usage', ...
    'double row IDs refused for a cell block');
refused(@() plateRuns.block('load', int64(7)), 'gamutexchange:', 'a cell field is not read as sites');

plateModel = gamutexchange.openContract(plateModelPath);
plateLayout = plateModel.layout();
ok(isPlate(plateLayout.cells('plate')), 'layout: the cells');
l = plateLayout.rowLabel('solver');
ok(isa(l.codes, 'int64') && isequal(size(l.codes), [0 1]) && isequal(l.categories, solvers), ...
    'layout: a label of no rows keeps its width and dictionary');
d = plateLayout.describe('stress');
ok(strcmp(d.dtype, 'single') && isequal(d.size, [0 2]) && isequal({d.dimensions.role}, {'row', 'cells'}), ...
    'layout: a cell field of no rows');
% Matched exactly, never by counts: the same codes in another width, or as
% many cells with other IDs.
other = plateQuery(plate, int32([1; 0; 0]));
refused(@() plateModel.prepareRequest(other, int64(7), 'plate-stress', 1), 'gamutexchange:P2', ...
    'the codes in another width refused');
other.release();
renumbered = plate;
renumbered.ids = [int64(7); int64(4)];
other = plateQuery(renumbered, int64([1; 0; 0]));
refused(@() plateModel.prepareRequest(other, int64(7), 'plate-stress', 1), 'gamutexchange:P2', ...
    'as many cells with other IDs refused');
other.release();
plateRows = [int64(7); int64(5)];
plateRequest = plateModel.prepareRequest(plateRuns, plateRows, 'plate-stress', 1);
plateModel.release();
plateRuns.release();

inputs = plateRequest.inputs();
ok(isequal(inputs.rows(), plateRows), 'plate inputs in the requested order');
ok(isequal(inputs.names('row_labels'), {'solver'}), 'the split is no input');
l = inputs.rowLabel('solver');
ok(isa(l.codes, 'int64') && isequal(l.codes, int64([0; 1])), 'the label selected in the requested order');
ok(isPlate(inputs.cells('plate')), 'the cells carried with the request');
ok(isequal(inputs.cellBlock('load', 'plate', plateRows), plateLoad([3 1], :)), ...
    'the load selected in the requested order');
x = plateRequest.expected();
ok(isscalar(x) && strcmp(x.result, 'stress') && strcmp(x.dtype, 'single') ...
    && isequal({x.dimensions.role}, {'row', 'cells'}) && isequal(x.size, [2 2]) ...
    && isequal(x.entities, plate.ids), 'expected stress per cell, cell IDs in stored order');

stress = single([710 730; 510 530]);   % rows 7 and 5 x cells
asSites = x;
asSites.dimensions(2).role = 'sites';
platePredPath = fullfile(tmp, 'plate-prediction.nc');
refused(@() plateRequest.publish(plateRows, answer(asSites, 'Pa', plate.ids, stress), platePredPath), ...
    'gamutexchange:P9', 'refused: cells answered as sites');
refused(@() plateRequest.publish(plateRows, answer(x, 'Pa', plate.ids([2 1]), stress), platePredPath), ...
    'gamutexchange:P9', 'refused: cell IDs in another order');
ok(~isfile(platePredPath), 'no plate prediction after the refusals');
ok(isempty(plateRequest.publish(plateRows, answer(x, 'Pa', plate.ids, stress), platePredPath)), ...
    'the plate prediction published after the refusals');
plateRequest.release();

platePred = gamutexchange.openStudy(platePredPath);
ok(isequal(platePred.rows(), plateRows), 'plate prediction rows in the requested order');
[v, why] = platePred.cellBlock('stress', 'plate', int64([5; 7]));
ok(isa(v, 'single') && isequal(v, stress([2 1], :)) && isequal(why, zeros(2, 2, 'uint8')), ...
    'the stress stored exactly, read in another row order');
l = platePred.rowLabel('solver');
ok(isa(l.codes, 'int64') && isequal(l.codes, int64([0; 1])) && isequal(l.categories, solvers), ...
    'the label carried to the prediction');
ok(isPlate(platePred.cells('plate')), 'the cells carried to the prediction');
platePred.release();

% --- files another client wrote -----------------------------------------------

if nargin > 0 && ~isempty(receiverDir)
    receiverDir = char(receiverDir);
    runs = gamutexchange.openStudy(fullfile(receiverDir, 'runs.nc'));
    [fileId, ~] = runs.text('file_id');
    [said, present] = runs.text('marking');
    revision = runs.revision();
    ok(strcmp(fileId, 'duct-runs') && revision == 1 && present && strcmp(said, marking), ...
        'receiver study: identity and marking');
    ok(isequal(runs.rows(), [int64(7); big; int64(12)]), 'receiver study: row IDs exact');
    ok(isequal(runs.values('speed'), [2.5; 4; 3]), 'receiver study: speed');
    ok(isequal(runs.values('wall'), [310 312 315; 305 306 308; 320 318 316]), ...
        'receiver study: wall, rows x stations');
    d = runs.describe('wall');
    ok(strcmp(d.units, 'K') && isequal({d.dimensions.role}, {'row', 'axis'}) ...
        && strcmp(d.dimensions(2).name, 'station'), 'receiver study: wall declaration');
    model = gamutexchange.openContract(fullfile(receiverDir, 'model.nc'));
    ops = model.operations();
    ok(isscalar(ops) && strcmp(ops.type, 'example.duct/1') && isequal(ops.inputs, {'speed'; 'wall'}) ...
        && isequal(ops.results, {'heat_flux', 'flux'}), 'receiver contract: binding');
    n = model.numbers('cooling');
    ok(isequal(n.conductance, [2; 1.5; 1]), 'receiver contract: conductances');
    L = model.layout();
    in = L.input('wall');
    ok(strcmp(in.role, 'condition') && isequal(in.bounds, [280 500]), 'receiver contract: wall bounds');
    request = model.prepareRequest(runs, [int64(12); big], 'duct-flux-matlab', 1);
    model.release();
    runs.release();
    inputs = request.inputs();
    got = request.rows();
    flux = inputs.block('speed', got) .* ((inputs.block('wall', got) - 300) * n.conductance);
    ok(isequal(flux, [249; 108]), 'receiver: the flux from its files');
    x = request.expected();
    p = fullfile(tmp, 'receiver-prediction.nc');
    request.publish(got, answer(x, 'W m-2', [], flux), p);
    pred = gamutexchange.openStudy(p);
    ok(isequal(pred.values('heat_flux'), [249; 108]) && isequal(pred.rows(), got), ...
        'receiver: published from MATLAB');
    written = fullfile(receiverDir, 'prediction.nc');
    if isfile(written)
        pred = gamutexchange.openStudy(written);
        a = pred.attribution();
        ok(~isempty(a) && strcmp(a.model.fileId, 'duct-model') && strcmp(a.query.fileId, 'duct-runs') ...
            && isequal(pred.rows(), [int64(12); big]) && isequal(pred.values('heat_flux'), [249; 108]), ...
            'receiver prediction: rows, values and attribution');
    end
end

% --- handles across a reload of the gateway -----------------------------------
% A reloaded gateway numbers its objects from 1 again. A view reads its
% owner's handle on every call and nothing saved keeps one, so neither can
% reach an object made after its owner was released.

request.release();
pred.release();
ok(~mislocked('gamutexchange_mex'), 'with every object released the gateway is unlocked');
clear('gamutexchange_mex');
model = gamutexchange.openContract(modelPath);   % the first object of this load
L = model.layout();
live = gamutexchange.openStudy(fullfile(tmp, 'bench.nc'));
refused(@() live.Handle, 'MATLAB:class:', 'a handle is not readable');
saved = fullfile(tmp, 'handles.mat');
save(saved, 'model', 'L', 'live');
loaded = load(saved);
refused(@() loaded.live.rows(), 'gamutexchange:usage', 'a loaded study holds no handle');
refused(@() loaded.model.identity(), 'gamutexchange:usage', 'a loaded contract holds no handle');
refused(@() loaded.L.rows(), 'gamutexchange:usage', 'a loaded layout holds no handle');
loaded.live.release();
loaded.model.release();
loaded = [];
d = L.describe('wall');
ok(isequal(live.rows(), rows) && isequal(d.size, [0 2]), 'releasing loaded copies leaves the originals');
live.release();
model.release();
ok(~mislocked('gamutexchange_mex'), 'the last release unlocks the gateway');
clear('gamutexchange_mex');
fresh = gamutexchange.newStudy();   % numbered as the contract was
refused(@() L.rows(), 'gamutexchange:usage', 'a released contract''s layout reads nothing after a reload');
refused(@() L.setRows(int64(3)), 'gamutexchange:usage', 'nor builds');
L.release();   % a late release, which releases nothing of the new study
delete(L);
ok(isempty(fresh.rows()), 'the new study is untouched');
fresh.setRows(int64(3));
ok(isequal(fresh.rows(), int64(3)), 'the new study builds');
delete(fresh);
ok(~mislocked('gamutexchange_mex'), 'an explicit delete releases');

fprintf('%d checks, %d failures\n', checks, failures);
if failures > 0, error('gamutexchange:tests', '%d failures', failures); end
end
