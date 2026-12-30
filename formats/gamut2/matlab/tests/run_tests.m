function run_tests(receiverDir)
% MATLAB tests of the gamutexchange package over the gateway build_mex
% built in matlab/. Run with
%   matlab -batch "addpath('<abs>/formats/gamut2/matlab/tests'); run_tests"
% With the folder exchange_receiver NEW_DIR wrote, the tests also read its
% runs.nc, model.nc and prediction.nc:
%   matlab -batch "addpath('<abs>/formats/gamut2/matlab/tests'); run_tests('<abs>/NEW_DIR')"
here = fileparts(mfilename('fullpath'));
package = fileparts(here);
addpath(package, fullfile(fileparts(fileparts(fileparts(package))), 'matlab'));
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

    % c is the cells want exactly: types uint8, every other field int64.
    function same = sameCells(c, want)
        same = isstruct(c) && isequal(c, want) && isa(c.types, 'uint8') ...
            && all(structfun(@(f) isa(f, 'int64'), rmfield(c, 'types')));
    end

    % A study of the rows ids that declares nothing yet: two supports of
    % three sites and an axis of three positions, so no declaration can be
    % matched by its size, a group and a status label, and a time and a
    % condition input.
    function st = undeclared(ids)
        nr = numel(ids);
        st = gamutexchange.newStudy();
        st.setText('marking', marking);
        st.setRows(ids);
        st.addRowLabel('batch', 'group', {'a', 'b'}, mod(int64(1:nr)', 2));
        st.addRowLabel('outcome', 'status', {'ok'}, zeros(nr, 1, 'int64'));
        st.addSupport('inner', 'm', [int64(1); int64(2); big], [0 0; 1 0; 0 1]);
        st.addSupport('outer', 'm', [big; int64(4); int64(6)], [0 0; 2 0; 0 2]);
        st.addIndexAxis('k', 3);
        st.addTypedQuantity('time', 's', (1:nr)');
        st.declareInput('time', 'time');
        st.addTypedQuantity('speed', 'm/s', (1:nr)');
        st.declareInput('speed', 'condition');
        for qn = {'p', 'p_std', 'p_q90'}
            st.addTypedQuantity(qn{1}, 'Pa', ones(nr, 3), 'axes', {'k'});
        end
        st.addTypedQuantity('dp_dspeed', 'Pa s m-1', ones(nr, 3), 'axes', {'k'});
        st.addTypedQuantity('p_node', 'Pa', ones(nr, 3), 'support', 'inner');
        st.addTypedQuantity('u', 'm/s', ones(nr, 3), 'support', 'inner');
        st.addTypedQuantity('v', 'm/s', ones(nr, 3), 'support', 'inner');
    end

    % Declares on st what src declares, from what src's readers give;
    % correspondence pairs in reverse order, as a batch may list them.
    function copyDeclarations(st, src)
        st.setGeneralisationGroup(src.generalisationGroup());
        for qn = src.names('quantities')'
            qname = qn{1};
            bits = src.roundBits(qname);
            if ~isempty(bits), st.setRoundBits(qname, bits); end
            rel = src.relation(qname);
            if ~isempty(rel)
                st.setRelation(qname, rel.of, 'statistic', rel.statistic, 'q', rel.q, ...
                    'method', rel.method, 'withRespectTo', rel.withRespectTo);
            end
            part = src.component(qname);
            if ~isempty(part), st.setComponent(qname, part.vector, part.axis); end
            label = src.runGroup(qname);
            if ~isempty(label), st.setRunGroup(qname, label); end
        end
        for cn = src.names('correspondences')'
            cor = src.correspondence(cn{1});
            st.addCorrespondence(cn{1}, cor.fromSupport, cor.toSupport, flipud(cor.fromSites), ...
                flipud(cor.toSites));
        end
    end

    % got is the notes declared below exactly: keys in byte order, empty
    % text kept as text, each number in its class.
    function same = isDeclaredNotes(got)
        same = iscell(got) && isequal(size(got), [6 2]) ...
            && isequal(got(:, 1), {'2nd-pass'; 'count'; 'empty'; 'gain.dB'; 'marking'; 'operator'}) ...
            && ischar(got{1, 2}) && isempty(got{1, 2}) && ischar(got{3, 2}) && isempty(got{3, 2}) ...
            && isa(got{2, 2}, 'int64') && got{2, 2} == big && isa(got{4, 2}, 'double') && got{4, 2} == 0.1 ...
            && strcmp(got{5, 2}, 'a key, not the marking') && strcmp(got{6, 2}, 'rig 2');
    end

    % Rows big, 3 and 8 on the plate and the changing pipe, each with its
    % cells and more sites than cells, and no mesh label yet.
    function st = unlabelled()
        st = gamutexchange.newStudy();
        st.setText('marking', marking);
        st.setRows(geoRows);
        st.addSupport('plate', 'm', plateSites, platePoints);
        st.setCells('plate', plate.ids, plate.types, plate.offsets, plate.nodeIds);
        st.addChangingSupport('pipe', 'm', pipeIds, pipeGeometry, pipeSites, pipePoints, pipeSelectors);
        st.setChangingCells('pipe', pipeCells.instanceOffsets, pipeCells.ids, pipeCells.types, ...
            pipeCells.offsets, pipeCells.nodeIds);
    end

ok(strcmp(gamutexchange.format(), 'gamut/2'), 'the gateway calls a gamut/2 core');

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
% The same study under the draft's root attribute.
old = fullfile(tmp, 'draft.nc');
copyfile(p, old);
fid = H5F.open(old, 'H5F_ACC_RDWR', 'H5P_DEFAULT');
H5A.delete(fid, 'format');
H5F.close(fid);
h5writeatt(old, '/', 'gamut_draft', 'gamut-draft/2');
refused(@() gamutexchange.openStudy(old), 'gamutexchange:', 'a gamut-draft/2 file refused');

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
                      'names', {{'mean', 'std'}}, 'words', ["a", "b"], 'no_names', {{}}, 'offset', missing, ...
                      'mask', logical([1 0 0; 1 1 0]), 'no_flags', false(0, 3), ...
                      'no_bytes', zeros(3, 0, 'uint8'), 'no_row', zeros(1, 0, 'uint8')));
modelPath = fullfile(tmp, 'model.nc');
wrong = cooling;
wrong.numbers.weights = [missing missing];
refused(@() layout.createContract('duct-model', 1, wrong, modelPath), 'gamutexchange:usage', 'an array of missing');
wrong.numbers.weights = ["a" missing];
refused(@() layout.createContract('duct-model', 1, wrong, modelPath), 'gamutexchange:usage', 'missing among texts');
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

refused(@() gamutexchange.openStudy(runsPath, 'marking', 'Other'), 'gamutexchange:', 'no output marking on a study read');
refused(@() gamutexchange.openContract(modelPath, 'marking', 'Other', 'markingFrom', 'model'), ...
    'gamutexchange:', 'no marking choice on a model read');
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
ok(isequal(n.names, {'mean'; 'std'}) && isequal(n.words, {'a'; 'b'}) && iscell(n.no_names) && isempty(n.no_names), ...
    'lists of text as stored');
ok(isa(n.offset, 'missing'), 'null is no array');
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
refused(@() model.prepareRequest(query, want, 'duct-pred', 1, 'markingFrom', 'batch'), ...
    'gamutexchange:P4', 'a prediction takes its marking from the model or query');
request = model.prepareRequest(query, want, 'duct-pred', 1, 'markingFrom', 'query');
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
request.setText('source', 'Duct solver 3');
request.setNotes({'iterations', int64(12)});
ok(isempty(request.publish(want, good, predPath)), 'published after the refusals');

pred = gamutexchange.openStudy(predPath);
ok(strcmp(pred.text('source'), 'Duct solver 3') && isequal(size(pred.notes()), [1 2]) && strcmp(gamut.OpenStudy(pred).describe('T_out').role, 'result'), ...
    'a prediction in words');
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
% large ID. The model takes the solver, a categorical label of int64 codes,
% then a load on each cell, and supplies a single-precision stress on each
% cell.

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
ok(isequal(plateRuns.names('row_labels'), {'solver'; 'fold'}), 'row labels in the order they were added');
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
% Categories are matched by name, whatever the width of their codes; cells exactly,
% never by their count.
other = plateQuery(plate, int32([1; 0; 0]));
request = plateModel.prepareRequest(other, int64(7), 'plate-stress', 1);
ok(isequal(request.inputs().rowLabel('solver').codes, int64(0)), 'codes of another width');
request.release();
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

% --- moving and changing geometry ---------------------------------------------
% Rows big, 3 and 8 on a moving beam of two instances, four sites in three
% coordinates and two cells, and a changing pipe whose instances hold two
% and three sites in two coordinates, the first no cells, the second a line
% and a triangle. Rows big and 8 share an instance on each support; no two
% extents a transposition could swap are equal.

geoRows = [big; int64(3); int64(8)];
beamIds = int64([1; 0]);                        % catalog order is not ID order
beamSites = [int64(10); int64(15); int64(20); big];
beamPoints = reshape(1:24, 2, 4, 3);            % instances x sites x coordinates
beamSelectors = int64([0; 1; 0]);
beamCells = struct('ids', [int64(5); big], 'types', uint8([3; 1]), 'offsets', int64([0; 2; 3]), ...
    'nodeIds', [int64(20); int64(10); big]);
pipeIds = [big; int64(4)];
pipeGeometry = int64([0; 2; 5]);
pipeSites = int64([1; 2; 1; 2; 3]);             % local to each instance
pipePoints = [0 0; 2 0; 0 0; 1 0; 1 1];         % sites x coordinates
pipeSelectors = int64([1; 0; 1]);               % instances 4, big, 4
pipeCells = struct('instanceOffsets', int64([0; 0; 2]), 'ids', [int64(9); big], ...
    'types', uint8([3; 5]), 'offsets', int64([0; 2; 5]), 'nodeIds', int64([3; 1; 1; 2; 3]));
temperature = reshape(301:312, 3, 4);           % rows x beam sites
beamStress = single([1.5 2.5; 3.5 4.5; 5.5 6.5]);   % rows x beam cells
Tpipe = reshape(1:16, 8, 2);                    % samples (3 + 2 + 3) x k
pressure = [108; NaN; 114; NaN];                % cell samples (2 + 0 + 2)
pressureWhy = uint8([0; 2; 0; 3]);              % failed, withheld

geo = gamutexchange.newStudy();
geo.setText('file_id', 'geometry');
geo.setRevision(1);
geo.setRows(geoRows);
geo.addRowLabel('shape', 'group', {'straight', 'bent'}, int64([1; 0; 1]));
geo.addIndexAxis('k', 2);
addBeam = @(points, selectors) geo.addMovingSupport('beam', 'm', beamIds, beamSites, points, selectors, 'shape');
refused(@() addBeam(permute(beamPoints, [2 1 3]), beamSelectors), 'gamutexchange:usage', ...
    'beam points of sites x instances x coordinates refused');
refused(@() addBeam(reshape(beamPoints, 2, 12), beamSelectors), 'gamutexchange:usage', ...
    'beam points of 2 x 12 refused');
refused(@() addBeam(cat(4, beamPoints, beamPoints), beamSelectors), 'gamutexchange:usage', ...
    'beam points of rank 4 refused');
refused(@() addBeam(single(beamPoints), beamSelectors), 'gamutexchange:usage', 'single points refused');
refused(@() addBeam(beamPoints, double(beamSelectors)), 'gamutexchange:usage', 'double selectors refused');
refused(@() geo.addMovingSupport('beam', 'm', double(beamIds), beamSites, beamPoints, beamSelectors), ...
    'gamutexchange:usage', 'double instance IDs refused');
refused(@() addBeam(beamPoints, int64([1; 0; 1])), 'gamutexchange:X13', ...
    'instances other than the group codes refused');
ok(isempty(geo.names('supports')), 'the refused beams left nothing');
addBeam(beamPoints, beamSelectors);
geo.setCells('beam', beamCells.ids, beamCells.types, beamCells.offsets, beamCells.nodeIds);

addPipe = @(geometry, points, selectors) geo.addChangingSupport('pipe', 'm', pipeIds, geometry, ...
    pipeSites, points, selectors);
refused(@() addPipe(pipeGeometry, pipePoints', pipeSelectors), 'gamutexchange:usage', ...
    'pipe points of coordinates x sites refused');
refused(@() addPipe(pipeGeometry, pipePoints(1:4, :), pipeSelectors), 'gamutexchange:usage', ...
    'pipe points a site short refused');
refused(@() addPipe(double(pipeGeometry), pipePoints, pipeSelectors), 'gamutexchange:usage', ...
    'double geometry offsets refused');
refused(@() addPipe(int64([0; 5]), pipePoints, pipeSelectors), 'gamutexchange:X13', ...
    'geometry offsets for one instance of two refused');
refused(@() addPipe(pipeGeometry, pipePoints, pipeSelectors(1:2)), 'gamutexchange:X13', ...
    'a selector short refused');
ok(isequal(geo.names('supports'), {'beam'}), 'the refused pipes left nothing');
addPipe(pipeGeometry, pipePoints, pipeSelectors);
setPipeCells = @(instanceOffsets) geo.setChangingCells('pipe', instanceOffsets, pipeCells.ids, ...
    pipeCells.types, pipeCells.offsets, pipeCells.nodeIds);
refused(@() setPipeCells(double(pipeCells.instanceOffsets)), 'gamutexchange:usage', ...
    'double instance offsets refused');
refused(@() setPipeCells(int64([0; 2])), 'gamutexchange:X13', 'instance offsets for one instance of two refused');
refused(@() setPipeCells(int64([0; 2; 2])), 'gamutexchange:X14', 'cells on an instance without their sites refused');
refused(@() geo.setCells('pipe', pipeCells.ids, pipeCells.types, pipeCells.offsets, pipeCells.nodeIds), ...
    'gamutexchange:X14', 'shared cells on a changing support refused');
ok(isempty(geo.changingCells('pipe')), 'the refused cells left none');
setPipeCells(pipeCells.instanceOffsets);

refused(@() geo.addTypedQuantity('temperature', 'K', temperature', 'support', 'beam'), ...
    'gamutexchange:usage', 'a beam field of sites x rows refused');
geo.addTypedQuantity('temperature', 'K', temperature, 'support', 'beam');
refused(@() geo.addCellQuantity('stress', 'Pa', beamStress', 'beam'), 'gamutexchange:usage', ...
    'a beam cell field of cells x rows refused');
geo.addCellQuantity('stress', 'Pa', beamStress, 'beam');
pipeField = {'support', 'pipe', 'axes', {'k'}};
refused(@() geo.addTypedQuantity('T_pipe', 'K', Tpipe', pipeField{:}), 'gamutexchange:usage', ...
    'a pipe field of k x samples refused');
refused(@() geo.addTypedQuantity('T_pipe', 'K', Tpipe(1:7, :), pipeField{:}), 'gamutexchange:usage', ...
    'a pipe field a sample short refused');
refused(@() geo.addTypedQuantity('T_pipe', 'K', zeros(3, 3, 2), pipeField{:}), 'gamutexchange:usage', ...
    'a pipe field of rows x sites x k refused');
geo.addTypedQuantity('T_pipe', 'K', Tpipe, pipeField{:});
refused(@() geo.addCellQuantity('pressure', 'kPa', zeros(8, 1), 'pipe'), 'gamutexchange:usage', ...
    'a pipe cell field of node samples refused');
refused(@() geo.addCellQuantity('pressure', 'kPa', pressure, 'pipe', 'reasons', pressureWhy'), ...
    'gamutexchange:usage', 'reasons in a row refused');
refused(@() geo.addCellQuantity('pressure', 'kPa', pressure, 'pipe'), 'gamutexchange:', ...
    'NaN without its reason refused');
ok(numel(geo.names('quantities')) == 3, 'the refused pressures left nothing');
geo.addCellQuantity('pressure', 'kPa', pressure, 'pipe', 'reasons', pressureWhy);
geoPath = fullfile(tmp, 'geometry.nc');
ok(isempty(geo.create(geoPath)), 'geometry created');
geo.release();

g = gamutexchange.openStudy(geoPath);
info = g.supportInfo('beam');
ok(strcmp(info.kind, 'moving') && strcmp(info.units, 'm') && info.dimensions == 3 && info.instances == 2 ...
    && info.sites == 4 && info.samples == 0, 'moving support described');
info = g.supportInfo('pipe');
ok(strcmp(info.kind, 'changing') && info.dimensions == 2 && info.instances == 2 && info.sites == 5 ...
    && info.samples == 8, 'changing support described: 3 + 2 + 3 samples');
moving = g.movingSupport('beam');
ok(strcmp(moving.units, 'm') && isa(moving.instanceIds, 'int64') && isequal(moving.instanceIds, beamIds) ...
    && isequal(moving.siteIds, beamSites) && isequal(size(moving.points), [2 4 3]) ...
    && isequal(moving.points, beamPoints) && isa(moving.selectors, 'int64') ...
    && isequal(moving.selectors, beamSelectors) && strcmp(moving.group, 'shape'), ...
    'moving support: IDs exact, points instances x sites x coordinates, its group');
pc = g.catalog('pipe');
ok(strcmp(pc.units, 'm') && pc.dimensions == 2 && isequal(pc.instanceIds, pipeIds) ...
    && isa(pc.geometry, 'int64') && isequal(pc.geometry, pipeGeometry) && isequal(pc.siteIds, pipeSites) ...
    && isequal(pc.points, pipePoints) && isempty(pc.group), 'catalog: instances, geometry, local sites, points');
ok(sameCells(g.cells('beam'), beamCells), 'moving cells read back');
ok(sameCells(g.changingCells('pipe'), pipeCells), 'changing cells: an instance of none, then a line and a triangle');

[instances, offsets] = g.selection('pipe', [int64(8); big; int64(3)]);
ok(isa(instances, 'int64') && isequal(instances, [int64(4); int64(4); big]) && isa(offsets, 'int64') ...
    && isequal(offsets, int64([0; 3; 6; 8])), 'selection: one instance twice, rows in the requested order');
[instances, offsets] = g.selection('pipe', zeros(0, 1, 'int64'));
ok(isequal(size(instances), [0 1]) && isequal(offsets, int64(0)), 'an empty selection has one offset');
refused(@() g.selection('pipe', [int64(3); int64(3)]), 'gamutexchange:', 'a repeated row refused');
refused(@() g.selection('pipe', [3; 8]), 'gamutexchange:usage', 'double row IDs refused for a selection');

[v, why] = g.block('temperature', [int64(8); big]);
ok(isequal(v, temperature([3 1], :)) && isequal(why, zeros(2, 4, 'uint8')), ...
    'a moving field: rows on one instance, in the requested order');
ok(isequal(g.cellBlock('stress', 'beam', int64(3)), beamStress(2, :)), 'a moving cell field');
[v, why, instances, offsets] = g.changingBlock('T_pipe', 'pipe', [int64(8); big]);
ok(isequal(v, Tpipe([6 7 8 1 2 3], :)) && isa(why, 'uint8') && isequal(why, zeros(6, 2)) ...
    && isequal(instances, int64([4; 4])) && isa(offsets, 'int64') && isequal(offsets, int64([0; 3; 6])), ...
    'a changing field: one instance twice, rows in the requested order');
[v, ~, instances, offsets] = g.changingBlock('T_pipe', 'pipe', int64(3));
ok(isequal(v, Tpipe([4 5], :)) && isequal(instances, big) && isequal(offsets, int64([0; 2])), ...
    'a changing field: the other instance');
[v, why, instances, offsets] = g.changingBlock('T_pipe', 'pipe', zeros(0, 1, 'int64'));
ok(isa(v, 'double') && isequal(size(v), [0 2]) && isequal(size(why), [0 2]) ...
    && isequal(size(instances), [0 1]) && isequal(offsets, int64(0)), 'an empty request keeps the trailing axis');
[v, why, instances, offsets] = g.changingCellBlock('pressure', 'pipe', [int64(8); int64(3); big]);
ok(isequaln(v, pressure([3 4 1 2])) && isa(why, 'uint8') && isequal(why, pressureWhy([3 4 1 2])) ...
    && isequal(instances, [int64(4); big; int64(4)]) && isequal(offsets, int64([0; 2; 2; 4])), ...
    'a changing cell field: its reasons, and an instance of no cells an empty interval');
refused(@() g.changingBlock('pressure', 'pipe', int64(3)), 'gamutexchange:', 'a cell field is not read as nodes');
refused(@() g.changingCellBlock('T_pipe', 'pipe', int64(3)), 'gamutexchange:', 'a node field is not read as cells');
refused(@() g.changingBlock('T_pipe', 'beam', int64(3)), 'gamutexchange:', 'a field on another support refused');
refused(@() g.block('T_pipe', int64(3)), 'gamutexchange:', 'a changing field is not read densely');
refused(@() g.values('T_pipe'), 'gamutexchange:', 'nor whole');
refused(@() g.cellBlock('pressure', 'pipe', int64(3)), 'gamutexchange:', 'nor its cells as stable cells');
refused(@() g.changingBlock('T_pipe', 'pipe', [3; 8]), 'gamutexchange:usage', ...
    'double row IDs refused for a changing block');
refused(@() g.selection('beam', int64(3)), 'gamutexchange:', 'a moving support has no selection');
refused(@() g.movingSupport('pipe'), 'gamutexchange:', 'a changing support is not read as moving');
refused(@() g.catalog('beam'), 'gamutexchange:', 'nor a moving one as a catalog');
refused(@() g.support('beam'), 'gamutexchange:', 'nor either as fixed');
refused(@() g.cells('pipe'), 'gamutexchange:', 'changing cells are not read as stable');
refused(@() g.changingCells('beam'), 'gamutexchange:', 'nor stable cells as changing');
changing = g.changingCells('pipe');
g.release();

% What a reader gives, the builder takes.
again = gamutexchange.newStudy();
again.setRows(geoRows);
again.addRowLabel('shape', 'group', {'straight', 'bent'}, int64([1; 0; 1]));
again.addMovingSupport('beam', moving.units, moving.instanceIds, moving.siteIds, moving.points, ...
    moving.selectors, moving.group);
again.addChangingSupport('pipe', pc.units, pc.instanceIds, pc.geometry, pc.siteIds, pc.points, ...
    pipeSelectors, pc.group);
again.setChangingCells('pipe', changing.instanceOffsets, changing.ids, changing.types, changing.offsets, ...
    changing.nodeIds);
ok(isequal(again.movingSupport('beam'), moving) && isequal(again.catalog('pipe'), pc) ...
    && sameCells(again.changingCells('pipe'), pipeCells), 'the readers'' structs build the same geometry');
again.release();

% A catalog of no instances, which only a study of no rows holds, can
% declare cells of none; it reads back unlike a point set.
noIds = zeros(0, 1, 'int64');
empty = gamutexchange.newStudy();
empty.setRows(noIds);
empty.addChangingSupport('pipe', 'm', noIds, int64(0), noIds, zeros(0, 2), noIds);
ok(isempty(empty.changingCells('pipe')), 'an empty catalog declares no cells');
empty.setChangingCells('pipe', int64(0), noIds, zeros(0, 1, 'uint8'), int64(0), noIds);
ok(sameCells(empty.changingCells('pipe'), struct('instanceOffsets', int64(0), 'ids', noIds, ...
    'types', zeros(0, 1, 'uint8'), 'offsets', int64(0), 'nodeIds', noIds)), 'an empty catalog declares cells of none');
pc = empty.catalog('pipe');
ok(isequal(size(pc.points), [0 2]) && isequal(pc.geometry, int64(0)), 'an empty catalog keeps its coordinates');
empty.release();

% --- labels on sites and cells ------------------------------------------------
% Vertex IDs on the plate's sites and a patch on its cells; a segment on the
% pipe's catalog sites and end IDs on its cells. Repeated, negative and
% extreme codes keep their value and width.

patches = {'wall'; 'outlet'; 'inlet'};
vertexIds = [int64(-3); big; int64(-3); -big];      % plate sites 10, 11, 12, big
patchCodes = int32([2; 0]);                         % cell 7 the inlet, cell big + 4 a wall
segments = {'upstream'; 'downstream'};
segmentCodes = int64([0; 1; 1; 1; 0]);              % pipe catalog sites: instance big, then 4
endIds = [intmin('int32'); intmax('int32')];        % pipe cells 9 and big
% A label exactly: every field, and the class of its codes and dictionary.
isLabel = @(l, support, dimension, categories, codes) isequal(l, struct('support', support, ...
    'dimension', dimension, 'categories', {categories}, 'codes', codes)) && isa(l.codes, class(codes)) ...
    && isa(l.categories, class(categories));

lab = unlabelled();
refused(@() lab.addMeshLabel('vertex', 'plate', 'sites', double(vertexIds)), 'gamutexchange:usage', ...
    'double codes refused');
refused(@() lab.addMeshLabel('vertex', 'plate', 'sites', reshape(vertexIds, 2, 2)), 'gamutexchange:usage', ...
    'codes of 2 x 2 refused');
refused(@() lab.addMeshLabel('vertex', 'plate', 'site', vertexIds), 'gamutexchange:usage', ...
    'a dimension of no such name refused');
refused(@() lab.addMeshLabel('vertex', 'plate', 'row', vertexIds), 'gamutexchange:error', ...
    'a label on rows refused');
refused(@() lab.addMeshLabel('vertex', 'beam', 'sites', vertexIds), 'gamutexchange:X3', ...
    'a support the study lacks refused');
refused(@() lab.addMeshLabel('vertex', 'plate', 'cells', vertexIds), 'gamutexchange:X5', ...
    'a code per site refused on the cells');
refused(@() lab.addMeshLabel('vertex', 'plate', 'sites', [vertexIds(1:3); intmin('int64') + int64(2)]), ...
    'gamutexchange:X8', 'the int64 fill value refused');
refused(@() lab.addMeshLabel('end', 'pipe', 'cells', [endIds(1) + int32(1); endIds(2)]), 'gamutexchange:X8', ...
    'the int32 fill value refused');
ok(isempty(lab.names('mesh_labels')), 'the refused labels left none');
lab.addMeshLabel('vertex', 'plate', 'sites', vertexIds);
refused(@() lab.addMeshLabel('patch', 'plate', 'cells', patchCodes, {}), 'gamutexchange:error', ...
    'a dictionary of none refused, not read as identifiers');
refused(@() lab.addMeshLabel('patch', 'plate', 'cells', int32([2; 3]), patches), 'gamutexchange:X7', ...
    'a code past the dictionary refused');
refused(@() lab.addMeshLabel('patch', 'plate', 'sites', patchCodes, patches), 'gamutexchange:X5', ...
    'a code per cell refused on the sites');
ok(isequal(lab.names('mesh_labels'), {'vertex'}) && isLabel(lab.meshLabel('vertex'), 'plate', 'sites', [], ...
    vertexIds), 'the refused labels left the first as it was');
lab.addMeshLabel('patch', 'plate', 'cells', patchCodes, patches);
lab.addMeshLabel('segment', 'pipe', 'sites', segmentCodes, segments);
lab.addMeshLabel('end', 'pipe', 'cells', endIds, []);
labelsPath = fullfile(tmp, 'labels.nc');
ok(isempty(lab.create(labelsPath)), 'labels created');
lab.release();

m = gamutexchange.openStudy(labelsPath);
ok(isequal(sort(m.names('mesh_labels')), {'end'; 'patch'; 'segment'; 'vertex'}) ...
    && isempty(m.names('row_labels')), 'mesh label names, none a row label');
ok(isLabel(m.meshLabel('vertex'), 'plate', 'sites', [], vertexIds), ...
    'site IDs repeated, negative and beyond 2^53: exact, int64, no dictionary');
ok(isLabel(m.meshLabel('patch'), 'plate', 'cells', patches, patchCodes), ...
    'a patch per cell: every category in order, int32 codes in cell order');
ok(isLabel(m.meshLabel('segment'), 'pipe', 'sites', segments, segmentCodes), ...
    'a changing support: a code per catalog site');
ok(isLabel(m.meshLabel('end'), 'pipe', 'cells', [], endIds), ...
    'a changing support''s cells: the int32 extremes exact');
refused(@() m.meshLabel('plate'), 'gamutexchange:', 'a support is not a mesh label');
refused(@() m.addMeshLabel('more', 'plate', 'sites', vertexIds), 'gamutexchange:', ...
    'an opened study refuses a label');

% What a reader gives, the builder takes.
again = unlabelled();
for ln = m.names('mesh_labels')'
    l = m.meshLabel(ln{1});
    again.addMeshLabel(ln{1}, l.support, l.dimension, l.codes, l.categories);
    ok(isLabel(again.meshLabel(ln{1}), l.support, l.dimension, l.categories, l.codes), ...
        [ln{1} ': the reader''s struct builds the same label']);
end
again.release();
m.release();

% A catalog of no instances: codes of no sites are typed, and no cell label
% is taken before cells are declared.
bare = gamutexchange.newStudy();
bare.setRows(noIds);
bare.addChangingSupport('pipe', 'm', noIds, int64(0), noIds, zeros(0, 2), noIds);
refused(@() bare.addMeshLabel('tags', 'pipe', 'sites', []), 'gamutexchange:usage', '[] is not codes of no sites');
refused(@() bare.addMeshLabel('tags', 'pipe', 'sites', zeros(0, 3, 'int64')), 'gamutexchange:usage', ...
    'codes of 0 x 3 refused');
refused(@() bare.addMeshLabel('tags', 'pipe', 'cells', zeros(0, 1, 'int64')), 'gamutexchange:X14', ...
    'a cell label before any cells refused');
bare.addMeshLabel('tags', 'pipe', 'sites', zeros(0, 1, 'int32'), {'spare'});
ok(isLabel(bare.meshLabel('tags'), 'pipe', 'sites', {'spare'}, zeros(0, 1, 'int32')), ...
    'a label of no sites keeps its width and dictionary');
bare.release();

% --- declarations and a revision ----------------------------------------------
% Keyed notes, declared precision, relations, vector components, group links
% and a correspondence, read back from the file and carried to a revision.

declRows = [int64(5); big; int64(9)];
base = undeclared(declRows);
noNotes = base.notes();
ok(iscell(noNotes) && isequal(size(noNotes), [0 2]) && isempty(base.roundBits('p')) ...
    && isempty(base.relation('p_std')) && isempty(base.component('u')) && isempty(base.runGroup('time')) ...
    && isempty(base.generalisationGroup()) && isempty(base.names('correspondences')), ...
    'nothing declared until a builder declares it');

base.setNotes({'old', int64(1)});
base.setNotes({});
ok(isempty(base.notes()), 'an empty cell literal clears the notes');
base.setNotes({'old', int64(2)});
base.setNotes(cell(0, 2));
ok(isempty(base.notes()), 'zero key and value pairs clear the notes');
base.setNotes(struct('count', int64(3)));
ok(isequal(base.notes(), {'count', int64(3)}), 'notes as a struct');
base.setNotes({'operator', 'rig 2'; 'empty', ''; 'count', big; 'gain.dB', 0.1; ...
    'marking', 'a key, not the marking'; '2nd-pass', ""});   % the whole set replaced
refused(@() base.setNotes({'gain', single(0.1)}), 'gamutexchange:usage', 'a single note refused, not converted');
refused(@() base.setNotes({'gain', 1 + 2i}), 'gamutexchange:usage', 'a complex note refused');
refused(@() base.setNotes({'gain', int32(1)}), 'gamutexchange:usage', 'an int32 note refused');
refused(@() base.setNotes({'gain', [1 2]}), 'gamutexchange:usage', 'a vector note refused');
refused(@() base.setNotes({'gain', []}), 'gamutexchange:usage', '[] is no note, not empty text');
refused(@() base.setNotes({'gain', 1; 'gain', 2}), 'gamutexchange:usage', 'a key given twice refused');
refused(@() base.setNotes({'gain', 1, 2}), 'gamutexchange:usage', 'notes of 1 x 3 refused');
refused(@() base.setNotes(cell(2, 0)), 'gamutexchange:usage', 'two rows without key or value refused');
refused(@() base.setNotes(zeros(0, 3)), 'gamutexchange:usage', 'an empty numeric matrix cannot clear notes');
refused(@() base.setNotes([]), 'gamutexchange:usage', 'notes require a cell array');
refused(@() base.setNotes({'gamut_note', 'x'}), 'gamutexchange:X3', 'a reserved key refused');
ok(isDeclaredNotes(base.notes()), 'the refused notes left the set as it was');
[said, present] = base.text('marking');
ok(present && strcmp(said, marking), 'the key marking is not the marking');

refused(@() base.setRoundBits('p', 52), 'gamutexchange:X2', 'round_bits is at most 51 on float64');
refused(@() base.setRoundBits('speed', 20), 'gamutexchange:X2', 'an input declares no precision');
refused(@() base.setRoundBits('p', 20.5), 'gamutexchange:usage', 'a fractional count refused');
base.setRoundBits('p_node', 12);
refused(@() base.setRoundBits('p_node', zeros(0, 2)), 'gamutexchange:usage', ...
    'an empty row selection cannot clear a precision declaration');
ok(isequal(base.roundBits('p_node'), int64(12)), 'the refused precision left the declaration intact');
base.setRoundBits('p_node', []);
base.setRoundBits('p', 20);
refused(@() base.setRoundBits('p', zeros(2, 0)), 'gamutexchange:usage', ...
    'an empty column selection cannot clear the precision saved to disk');
ok(isa(base.roundBits('p'), 'int64') && base.roundBits('p') == 20 && isempty(base.roundBits('p_node')), ...
    'round_bits declared and cleared');

refused(@() base.setRelation('p_std', 'p_node', 'statistic', 'std'), 'gamutexchange:X3', ...
    'a relation to values of the same size on sites refused');
refused(@() base.setRelation('p_std', 'p', 'statistic', ''), 'gamutexchange:X2', ...
    'an empty statistic is text given, not none');
refused(@() base.setRelation('p_q90', 'p', 'statistic', 'quantile'), 'gamutexchange:X2', 'a quantile without q');
refused(@() base.setRelation('p_q90', 'p', 'statistic', 'quantile', 'q', single(0.9)), 'gamutexchange:usage', ...
    'a single q refused');
refused(@() base.setRelation('p_std', [], 'statistic', 'std'), 'gamutexchange:usage', ...
    'a cleared relation takes no part');
base.setRelation('p_std', 'p', 'statistic', 'std');
base.setRelation('p_std', []);
ok(isempty(base.relation('p_std')), 'a relation cleared');
base.setRelation('p_std', 'p', 'statistic', 'std');
base.setRelation('p_q90', 'p', 'statistic', 'quantile', 'q', 0.9, 'method', 'bootstrap');
base.setRelation('dp_dspeed', 'p', 'withRespectTo', 'speed');

refused(@() base.setComponent('u', 'velocity', 'z'), 'gamutexchange:X3', 'z on a plane support refused');
refused(@() base.setComponent('u', 'velocity', ''), 'gamutexchange:X2', 'an empty axis refused');
refused(@() base.setComponent('u', 'velocity', []), 'gamutexchange:usage', 'a vector without its axis refused');
refused(@() base.setComponent('p', 'velocity', 'x'), 'gamutexchange:X2', 'a component of no field refused');
base.setComponent('p_node', 'pressure', 'x');
base.setComponent('p_node', [], []);
ok(isempty(base.component('p_node')), 'a component cleared');
base.setComponent('u', 'velocity', 'x');
base.setComponent('v', 'velocity', 'y');

refused(@() base.setRunGroup('speed', 'batch'), 'gamutexchange:X2', 'a run group of no time input refused');
refused(@() base.setRunGroup('time', 'outcome'), 'gamutexchange:X3', 'a run group of no group label refused');
refused(@() base.setGeneralisationGroup(''), 'gamutexchange:X3', 'an empty label is text given, not none');
base.setRunGroup('time', 'batch');
base.setGeneralisationGroup('batch');
base.setGeneralisationGroup([]);
ok(isempty(base.generalisationGroup()), 'the generalisation group cleared');
base.setGeneralisationGroup('batch');

% Pairs by ID: inner's big is outer's 4, never outer's first site.
pairFrom = [big; int64(1); int64(2)];
pairTo = [int64(4); int64(6); big];
refused(@() base.addCorrespondence('same', 'inner', 'outer', pairFrom, pairTo(1:2)), 'gamutexchange:error', ...
    'three from sites for two to sites refused');
refused(@() base.addCorrespondence('same', 'inner', 'outer', double(pairFrom), pairTo), 'gamutexchange:usage', ...
    'double site IDs refused for a correspondence');
refused(@() base.addCorrespondence('same', 'inner', 'outer', int64(7), int64(4)), 'gamutexchange:X7', ...
    'a site the support lacks refused');
refused(@() base.addCorrespondence('same', 'inner', 'inner', pairFrom, pairFrom), 'gamutexchange:X7', ...
    'a support to itself refused');
ok(isempty(base.names('correspondences')), 'the refused correspondences left none');
base.addCorrespondence('same', 'inner', 'outer', pairFrom, pairTo);
base.setText('file_id', 'declared');
base.setRevision(1);
declPath = fullfile(tmp, 'declared.nc');
ok(isempty(base.create(declPath)), 'declarations created');
base.release();

decl = gamutexchange.openStudy(declPath);
ok(isDeclaredNotes(decl.notes()), 'notes reopened: empty text, an int64 above 2^53 and a double');
[said, present] = decl.text('marking');
ok(present && strcmp(said, marking), 'the marking reopened apart from the notes');
ok(isa(decl.roundBits('p'), 'int64') && decl.roundBits('p') == 20 && isempty(decl.roundBits('p_node')) ...
    && isempty(decl.roundBits('p_std')), 'the original precision survived refusal and reopening');
q90 = struct('of', 'p', 'statistic', 'quantile', 'q', 0.9, 'method', 'bootstrap', 'withRespectTo', []);
derivative = decl.describe('dp_dspeed');
ok(strcmp(derivative.units, 'Pa s m-1'), 'pressure derivative per unit speed');
ok(isequal(decl.relation('p_std'), struct('of', 'p', 'statistic', 'std', 'q', [], 'method', [], ...
    'withRespectTo', [])) && isequal(decl.relation('p_q90'), q90) ...
    && isequal(decl.relation('dp_dspeed'), struct('of', 'p', 'statistic', [], 'q', [], 'method', [], ...
    'withRespectTo', 'speed')) && isempty(decl.relation('p')), 'relations reopened, each part as declared');
ok(isequal(decl.component('u'), struct('vector', 'velocity', 'axis', 'x')) ...
    && isequal(decl.component('v'), struct('vector', 'velocity', 'axis', 'y')) ...
    && isempty(decl.component('p_node')), 'components reopened');
ok(strcmp(decl.runGroup('time'), 'batch') && isempty(decl.runGroup('speed')) ...
    && strcmp(decl.generalisationGroup(), 'batch'), 'group links reopened');
kept = decl.correspondence('same');
ok(isequal(decl.names('correspondences'), {'same'}) && strcmp(kept.fromSupport, 'inner') ...
    && strcmp(kept.toSupport, 'outer') && isa(kept.fromSites, 'int64') && isequal(kept.fromSites, pairFrom) ...
    && isa(kept.toSites, 'int64') && isequal(kept.toSites, pairTo), 'pairs reopened exact, in order');
refused(@() decl.correspondence('inner'), 'gamutexchange:', 'a support is not a correspondence');
refused(@() decl.setNotes({}), 'gamutexchange:', 'an opened study refuses new notes');

batchRows = [big + int64(1); int64(11)];
revPath = fullfile(tmp, 'declared-r2.nc');
batch = undeclared(batchRows);
copyDeclarations(batch, decl);
batch.setRoundBits('p', 21);
refused(@() decl.createRevision(batch, 2, revPath), 'gamutexchange:R3', 'a batch of other round_bits refused');
batch.release();
batch = undeclared(batchRows);
copyDeclarations(batch, decl);
refused(@() decl.createRevision(batch, 2, declPath), 'gamutexchange:', 'an occupied path is never replaced');
ok(~isfile(revPath), 'no revision after the refusals');
batch.setText('marking', 'Second batch');
[added, notice] = decl.createRevision(batch, 2, revPath, 'markingFrom', 'batch');
ok(isa(added, 'double') && added == 2 && isempty(notice), 'the revision appended the batch''s two rows');
batch.release();
decl.release();

rev = gamutexchange.openStudy(revPath);
ok(strcmp(rev.text('marking'), 'Second batch'), 'the batch marking on the revision');
[number, parentNumber] = rev.revision();
ok(number == 2 && parentNumber == 1 && isequal(rev.rows(), [declRows; batchRows]), ...
    'the revision: its parent, and the base''s rows then the batch''s');
ok(isDeclaredNotes(rev.notes()), 'the base''s notes carried to the revision');
kept = rev.correspondence('same');
ok(isequal(kept.fromSites, pairFrom) && isequal(kept.toSites, pairTo), 'the base''s pair order kept');
ok(rev.roundBits('p') == 20 && isequal(rev.relation('p_q90'), q90) && strcmp(rev.runGroup('time'), 'batch') ...
    && strcmp(rev.generalisationGroup(), 'batch') && isequal(rev.component('v'), ...
    struct('vector', 'velocity', 'axis', 'y')), 'the original precision and related declarations survived revision');
rev.release();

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

% --- what version 3.1 adds ------------------------------------------------------

partsPath = fullfile(tmp, 'parts.gamut');
triangle = struct('ids', int64(4), 'types', uint8(5), 'offsets', int64([0; 3]), 'nodeIds', int64([7; 8; 9]));
corners = [0 0; 1 0; 0 1];
shapes = {gamut.Mesh(corners, {5, [1 4], [1 2 3]}, 'pointIds', [7 8 9], 'cellIds', 4), ...
    gamut.Mesh([5 5; 6 6], [], 'pointIds', [7 1])};
s = gamutexchange.newStudy();
s.setText('file_id', 'parts');
s.setRevision(1);
s.setRows(int64([5; 9]));
statuses = {'converged'; ['stopped, limit (k-' char(969) ' SST)']};
s.addRowLabel('status', 'status', statuses, int32([0; 1]));
s.addTypedQuantity('lift_to_drag', '1', [10; 12]);
s.setLongName('lift_to_drag', 'L/D');
s.setDescription('lift_to_drag', 'trimmed, positive nose up');
shown = gamut.OpenStudy(s);
d = shown.describe('lift_to_drag');
ok(strcmp(d.longName, 'L/D') && strcmp(d.description, 'trimmed, positive nose up') && ...
    isempty(shown.describe('status').longName) && isempty(shown.describe('status').description), 'what a name is, for people');
s.addIndexAxis('part', 3);
sized = {'units', 'm', 'varies', 'mesh', 'shapeIds', [20 30], 'shapeOfRow', [2 1], 'counts', {[3 2], [1 0], 3}};
refused(@() s.addMesh('mesh', @(k) shapes{3 - k}, sized{:}), 'gamut:error', 'shapes in another order than their sizes');
refused(@() s.addMesh('mesh', @(k) shapes{max(k, (k > 1) * numel(s.rows()))}, sized{:}), 'gamutexchange:error', ...
    'a study with a mesh begun takes no other call');
s.addMesh('mesh', @(k) shapes{k}, sized{:});
s.addMesh('wing', @(k) gamut.Mesh([0.5; 0.5 + k], [], 'pointIds', [3 4]), 'units', 'm', 'varies', 'points');
s.addQuantity('p', 'Pa', {single([0; 1]), {single([2; NaN; 4]), uint8([0; 2; 0])}}, 'mesh', 'mesh');
refused(@() s.addQuantity('dropped', '1', @(k) corners(k + 2, 2)), 'MATLAB:', 'values that are not there');
refused(@() s.addQuantity('dropped', '1', {1, 'x'}), 'gamut:usage', 'values that are no numbers');
parts = [1 2; 3 4];
s.addQuantity('w', 'm', @(k) parts(k, :), 'mesh', 'wing');
blocks = permute(reshape(1:12, 3, 2, 2), [3 2 1]);                 % rows x nodes x parts
refused(@() s.addQuantity('blocks', 'm', permute(blocks, [1 3 2]), 'mesh', 'wing', 'axes', 'part'), 'gamut:error', ...
    'transposed values');
refused(@() s.addQuantity('blocks', 'm', @(k) blocks, 'mesh', 'wing', 'axes', 'part'), 'gamut:error', 'more rows than there are');
s.addQuantity('blocks', 'm', @(k) reshape(blocks(k, :, :), 2, 3), 'mesh', 'wing', 'axes', {'part'});
ok(isequal(s.block('blocks', s.rows()), blocks) && isequal(gamut.OpenStudy(s).values('blocks'), blocks), 'parts of several axes');
s.addSupport('floor', 'm', int64([1; 2]), [0 0; 1 0]);
ok(isequal(s.names('quantities'), {'lift_to_drag'; 'p'; 'w'; 'blocks'}), 'a refused quantity leaves nothing behind');
said = regexprep(evalc('s.addQuantity(''gap'', ''1'', [NaN; 1]);'), '\s+', ' ');
ok(count(said, '1 value of gap is NaN without a reason') == 1, 'a NaN without a reason is told once');
said = evalc('s.addQuantity(''none'', ''1'', [NaN; 1], ''reasons'', ''not applicable'');');
[~, codes] = s.reasons('none');
ok(isempty(said) && isequal(codes, uint8([5; 0])), 'one reason for all that are NaN');
flat = [0 0; 1 0; 0 1];
q = gamutexchange.newStudy();
q.setRows(int64([5; 9]));
q.addMesh('wing', gamut.Mesh(flat, [], 'pointIds', [7 8 9]), 'units', 'm', 'positions', 'position');
q.addQuantity('position', 'm', cat(3, [0 1 0; 0 2 0], [0 0.5 1; 0 0.25 1]), 'mesh', 'wing', 'vector', {'x', 'y'}, 'role', 'result');
q.addQuantity('y_std', 'm', [0 0.1 0; 0 0.2 0], 'mesh', 'wing', 'of', 'position_y', 'statistic', 'std');
q.addMesh('bare', shapes{1}, 'units', 'm', 'positions', 'other', 'reference', false);
q.addTypedQuantity('other_x', 'm', [0 1 0; 0 2 0], 'support', 'bare');
q.addTypedQuantity('other_y', 'm', [0 0 1; 0 0 1], 'support', 'bare');
q.setComponent('other_x', 'other', 'x');
q.setComponent('other_y', 'other', 'y');
shapesPath = [tempname '.gamut'];
q.create(shapesPath);
q.release();
q = gamutexchange.openStudy(shapesPath);
ok(strcmp(q.supportInfo('wing').kind, 'position_fields') && isequal(q.block('position_y', int64(9)), [0 0.25 1]), ...
    'a support whose positions are fields');
view = gamut.OpenStudy(q);
g = view.mesh('wing', 'rowId', 9);
ok(isempty(g.shapeId) && isequal(g.points, [0 0; 2 0.25; 0 1]) && g.nCells == 0 && isequal(g.pointIds, int64([7; 8; 9])) ...
    && isequal(g.pointData.y_std, [0; 0.2; 0]), 'the shape of a row');
ok(isequal(view.mesh('wing', 'reference', true).points, flat), 'the shape to compare with');
refused(@() view.mesh('wing'), 'gamut:error', 'a shape without a row');
refused(@() view.mesh('bare', 'reference', true), 'gamut:error', 'no reference shape');
refused(@() q.support('wing'), 'gamutexchange:', 'a reference shape read as a fixed support');
view.close();
ok(isequal(q.rows(), int64([5; 9])), 'a study outlives the view of it');
view = gamut.OpenStudy(q);
q.release();
refused(@() view.nRows, 'gamutexchange:usage', 'a view of a study that was released');
delete(shapesPath);

s.create(partsPath, 'compression', 1);
s.release();

s = gamutexchange.openStudy(partsPath, 'check', 'all');
ok(s.checked(), 'a study checked whole');
s.release();
s = gamutexchange.openStudy(partsPath);
ok(~s.checked() && strcmp(s.text('format_version'), '3.1'), 'a study left in its file');
view = gamut.OpenStudy(s);
g = view.mesh('mesh', 'row', 2);
ok(g.shapeId == 20 && isequal(g.pointIds, int64([7; 8; 9])) && isequal(g.points, corners) && isequal(g.cellIds, int64(4)) ...
    && isequal(g.cellConnectivity, int64([1; 2; 3])) && isequaln(g.pointData.p, single([2; NaN; 4])), 'one mesh of a row');
g = view.mesh('mesh', 'shapeId', 30);
ok(isequal(g.points, [5 5; 6 6]) && g.nCells == 0, 'one stored shape');
g = view.mesh('floor');
ok(isempty(g.shapeId) && isequal(g.points, [0 0; 1 0]), 'a fixed support has one shape');
g = view.mesh('wing', 'shapeId', view.rowIds(2));
ok(isequal(g.points, [0.5; 2.5]) && g.nCells == 0, 'one shape of a moving support');
refused(@() view.mesh('mesh'), 'gamut:error', 'a row or a shape');
refused(@() view.mesh('mesh', 'shapeId', 1), 'gamut:', 'an unknown shape');
view.close();
% The same calls on the study itself, whose rows are IDs, as in its other calls.
ok(isequal(s.values('w', 'rowIds', 9), [3; 4]) && isequal(s.values('w', 'rowIds', 9, 'nodes', 2), 4) && ...
    isequal(s.block('w', int64(9)), [3 4]), 'a part of a quantity by row ID');
[v, codes] = s.values('p', 'rowIds', 9);
ok(isequaln(v, single([2; NaN; 4])) && isa(v, 'single') && isequal(codes, uint8([0; 2; 0])) && ...
    isequal(s.reasons('p', 'rowIds', 9), [""; "failed"; ""]), 'values that only a row has, and why one is missing');
[v, codes] = s.values('w');
ok(isequal(v, [1 2; 3 4]) && isequal(codes, zeros(2, 'uint8')) && isequal(s.values('status'), string(statuses)), 'all values');
refused(@() s.values('w', 'rowIds', 3), 'gamutexchange:', 'a row that is not there');
refused(@() s.reasons('w', 'rowIds', 3), 'gamut:', 'a reason that is not there');
for c = {{@() s.values('w', 'rows', 2), 'rowIds'}, {@() s.reasons('p', 'rows', 2), 'rowIds'}, {@() s.mesh('mesh', 'row', 2), 'rowId'}}
    try, c{1}{1}(); said = ''; catch err, said = err.message; end
    ok(contains(said, ['has its rows by their IDs: give ' c{1}{2} ', or read the file with gamut.open']), 'a position is refused, with what to give');
end
ok(isequal(s.mesh('mesh', 'rowId', 9).points, corners) && s.mesh('mesh', 'rowId', 9).shapeId == 20, 'the mesh of a row, from the study');
ok(startsWith(evalc('disp(s)'), sprintf('Study (gamut/2)\n  rows')) && contains(evalc('disp(gamutexchange.newStudy())'), 'Study'), ...
    'a study shows what it holds');
ok(isequal(s.block('w', int64([9; 5]), {'wing', 2}), [4; 2]), 'one site over all rows');
ok(isequal(size(s.block('w', int64([9; 5]), {'wing', []})), [2 0]), 'no site');
refused(@() s.block('w', int64(9), {'wing', [1 3]}), 'gamutexchange:usage', 'a span with a gap');
refused(@() s.block('w', int64(9), {'wing', 0:1}), 'gamutexchange:usage', 'positions start at 1');
refused(@() s.block('w', int64(9), {'wing', 2:3}), 'gamutexchange:', 'a span past the end');
l = s.rowLabel('status');
ok(isequal(l.categories, statuses), 'a category of any text');
s.validate();
ok(s.checked(), 'the study is checked');

late = gamutexchange.newStudy();
late.setText('computed_from_version_id', s.text('version_id'));
late.setRows(int64(9));
late.addChangingSupport('mesh', 'm', int64(20), int64([0; 3]), int64([7; 8; 9]), corners, int64(0));
late.setChangingCells('mesh', int64([0; 1]), triangle.ids, triangle.types, triangle.offsets, triangle.nodeIds);
late.addTypedQuantity('p', 'Pa', single([2; 33; 4]), 'support', 'mesh');
late.addTypedQuantity('drag', 'N', 0.5);
second = fullfile(tmp, 'second.gamut');
refused(@() s.addResults(late, 2, second), 'gamutexchange:R5', 'a new quantity needs a reason for other rows');
late.setText('marking', 'Second run');
added = s.addResults(late, 2, second, 'missing', 1, 'status', {int64(9), 'converged'}, 'markingFrom', 'results');
ok(added.values == 2 && added.repeated == 2 && added.compared == 0 && isequal(added.status, {int64(9), 'converged'}), 'results added');
late.release();
two = gamutexchange.openStudy(second);
ok(strcmp(two.text('marking'), 'Second run'), 'the results marking on the revision');
ok(isequal(two.changingBlock('p', 'mesh', int64(9)), single([2; 33; 4])), 'a missing value filled in');
[~, codes] = two.block('drag', int64([5; 9]));
ok(isequal(codes, uint8([1; 0])), 'a new quantity says why it misses a row');
ok(strcmp(two.text('ancestor_version_ids'), s.text('version_id')), 'the version it grew from');
info = gamut.OpenStudy(two).describe();
ok(isa(info.ancestorRowCounts, 'int64') && isequal(info.ancestorRowCounts, int64(2)), 'the rows it inherited');
two.release();
s.release();

s = gamutexchange.newStudy();
s.setRows(int64(1));
s.addTypedQuantity('p', 'Pa', 1.5);
oldPath = fullfile(tmp, 'old.gamut');
nowPath = fullfile(tmp, 'now.gamut');
s.create(nowPath);
gamutexchange.repack(nowPath, oldPath, 'forReader', '3.0');
refused(@() s.create(fullfile(tmp, 'x.gamut'), 'forReader', '3.0'), 'gamutexchange:', 'a file for 3.0 from another call than repack');
refused(@() s.create(fullfile(tmp, 'x.gamut'), 'shuffle', false), 'gamutexchange:usage', 'an option that is gone');
refused(@() s.create(fullfile(tmp, 'x.gamut'), 'compression', 10), 'gamutexchange:', 'a compression level');
refused(@() s.create(fullfile(tmp, 'x.gamut'), 'level', 1), 'gamutexchange:usage', 'an unknown option');
s.release();
newPath = fullfile(tmp, 'new.gamut');
gamutexchange.repack(oldPath, newPath);
s = gamutexchange.openStudy(newPath);
ok(strcmp(s.text('format_version'), '3.1') && isequal(s.values('p'), 1.5), 'an older file repacked');
s.release();
refused(@() gamutexchange.repack(oldPath, fullfile(tmp, 'y.gamut'), 'complete', {'none'}), ...
    'gamutexchange:error', 'an array the file does not have');

L = gamutexchange.newStudy();
L.addConstant('area', 'm2', 2);
L.addTypedQuantity('mach', '1', zeros(0, 1));
L.declareInput('mach', 'condition', [0 1]);
L.addTypedQuantity('cl', '1', zeros(0, 1));
areaPath = fullfile(tmp, 'area.gamut');
L.createContract('area-model', 1, struct('name', 'm', 'type', 'example/1', 'inputs', {{'mach'}}, ...
    'results', {{'cl', 'y'}}), areaPath);
L.release();
q = gamutexchange.newStudy();
q.setText('file_id', 'query');
q.setRevision(1);
q.setRows(int64(1));
q.addConstant('area', 'm2', 3);
q.addTypedQuantity('mach', '1', 0.5);
c = gamutexchange.openContract(areaPath);
refused(@() c.prepareRequest(q, int64(1), 'answer', 1), 'gamutexchange:P2', 'another reference area is refused');
shown = evalc("r = c.prepareRequest(gamut.OpenStudy(q), int64(1), 'answer', 1, 'useModelConstants', true);");
ok(numel(r.remarks()) == 1 && contains(r.remarks(), '3 m2') && contains(shown, '3 m2'), ...
    'the model''s reference area, asked for and shown');
r.release();
c.release();
q.release();

% What a call leaves out is said by that call, and the file is there also
% when the warning is an error.
q = gamutexchange.newStudy();
q.setRows(int64(1));
q.addQuantity('cl', '1', 0.5, 'role', 'result');
q.create(fullfile(tmp, 'whole.gamut'));
shown = evalc("gamutexchange.repack(fullfile(tmp, 'whole.gamut'), fullfile(tmp, 'said.gamut'), 'forReader', '3.0');");
ok(contains(regexprep(shown, '\s+', ' '), 'which quantities are results'), 'a file for 3.0 says at once what it leaves out');
was = warning('error', 'gamut:remark');
shown = evalc("gamutexchange.repack(fullfile(tmp, 'whole.gamut'), fullfile(tmp, 'said again.gamut'), 'forReader', '3.0');");
warning(was);
ok(contains(shown, 'which quantities are results') && isfile(fullfile(tmp, 'said again.gamut')), ...
    'a warning made an error does not hide that the file was written');
q.release();

% --- frames and reference values ----------------------------------------------
s = gamutexchange.newStudy();
s.setRows(int64([3 4]));
s.addFrame('duct', cylindricalAxis='x');
s.addFrame('tail', 'behind the duct', parent='duct', origin='same', axes=struct('x', 'same', 'z', [0 0 1]));
s.addSupport('wall', 'm', int64([0 1]), [0 1; 1 1]);
ok(isequal(s.names('frames'), {'duct'; 'tail'}) && isempty(s.supportFrame('wall')), 'frames by name');
s.setSupportFrame('wall', 'duct', {'r', 'x'});
s.addConstant('sref', 'm2', 2);
s.addTypedQuantity('load', 'N', [1; 2]);
ok(isempty(s.frameComponent('load')) && isempty(fieldnames(s.referenceValues('load'))), 'a quantity without a frame');
s.setFrameComponent('load', [], 'duct', '-z');
s.setReferenceValues('load', struct('own_ref_area', 'sref'));
refused(@() s.setFrameComponent('load', [], 'dcut', 'z'), 'gamutexchange:', 'a frame that is not there');
refused(@() s.setFrameComponent('load', 'v', 'duct', []), 'gamutexchange:usage', 'a frame without a direction');
refused(@() s.setSupportFrame('wall', 'duct', []), 'gamutexchange:usage', 'a frame without its coordinates');
refused(@() s.setReferenceValues('load', 'sref'), 'gamutexchange:usage', 'reference values without their words');
refused(@() s.setReferenceValues('load', struct('area', 2)), 'gamutexchange:usage', 'a number as a reference value');
s.create(fullfile(tmp, 'frames.nc'));
s.release();
s = gamutexchange.openStudy(fullfile(tmp, 'frames.nc'));
ok(isequal(s.supportFrame('wall'), struct('frame', 'duct', 'coordinates', {{'r'; 'x'}})) && ...
    isequal(s.frameComponent('load'), struct('vector', [], 'frame', 'duct', 'direction', '-z')) && ...
    isequal(s.referenceValues('load'), struct('own_ref_area', 'sref')), 'what the study says of frames');
tail = s.frame('tail');
ok(isequal(tail, struct('parent', 'duct', 'origin', 'same', 'axes', struct('x', 'same', 'y', [], 'z', 'tail_z_axis'), 'cylindricalAxis', [])) && ...
    strcmp(s.frame('duct').cylindricalAxis, 'x') && isempty(s.frame('duct').parent), 'a frame reopened');
t = gamutexchange.newStudy();                     % and given to another study
t.setRows(int64(3));
t.addFrame('duct');
t.addFrame('tail', parent=tail.parent, origin=tail.origin, axes=tail.axes, cylindricalAxis=tail.cylindricalAxis);
ok(isequal(t.frame('tail'), tail), 'a frame as it was read');
t.addConstant('k', '1', 2);
t.setFrameComponent('k', [], 'duct', 'x');
t.setReferenceValues('k', containers.Map({'own_other'}, {'later'}));
t.setReferenceValues('k', struct());
t.setFrameComponent('k', [], [], []);
ok(isempty(t.frameComponent('k')) && isempty(fieldnames(t.referenceValues('k'))), 'both cleared');
s.release();
t.release();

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
