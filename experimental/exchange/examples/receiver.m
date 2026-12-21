function receiver(folder)
%RECEIVER Receive a study and a model contract, decide whether this
%   application evaluates the contract, and apply it to rows of the study.
%
%   receiver NEW_DIR
%
%   It uses the gamutexchange package in experimental/exchange/matlab and
%   the gateway that build_mex builds in matlab. Add both folders to the
%   path, matlab first. The function first
%   plays the producer and writes runs.nc and model.nc in NEW_DIR, a new
%   folder it creates. As the receiver it reads the study back exactly,
%   inspects the contract without running anything, asks for two rows in
%   its own order, computes example.duct/1 and publishes prediction.nc. The
%   library checks the declarations and publishes; this function alone
%   computes.
%
%   A failure raises receiver:usage, receiver:unpublished (no prediction
%   published) or receiver:unverified (prediction failed readback).
marking = 'Example data for the design team';
% Row IDs are int64 and stay exact: 2^53 + 1 is not a double.
largeRow = int64(9007199254740992) + int64(1);
rows = [int64(7); largeRow; int64(12)];
speed = [2.5; 4.0; 3.0];                          % m/s
wall = [310 312 315; 305 306 308; 320 318 316];   % K, rows x stations

folder = char(folder);
if exist(folder, 'file')
    error('receiver:usage', 'choose a new folder; an existing one is never reused');
end
[made, why] = mkdir(folder);
if ~made
    error('receiver:usage', 'receiver: %s', safe(why));
end
runsPath = fullfile(folder, 'runs.nc');
modelPath = fullfile(folder, 'model.nc');
resultPath = fullfile(folder, 'prediction.nc');

published = false;
try
    writeRuns(runsPath, marking, rows, speed, wall);
    writeModel(modelPath, marking);

    runs = gamutexchange.openStudy(runsPath);
    model = gamutexchange.openContract(modelPath);
    if ~readRuns(runs, rows, speed, wall, marking)
        error('receiver:declined', 'the study did not read back as written');
    end
    disp('read back exactly');
    conductance = recognize(model);
    % The rows and their order are this function's choice.
    request = model.prepareRequest(runs, [int64(12); largeRow], 'duct-flux', 1);
    % The request holds what it needs after the study and the contract are released.
    runs.release();
    model.release();
    requested = request.rows();
    flux = evaluate(request, conductance);
    % The answer states its own shape and units; the library compares them
    % with the contract before it reads a value.
    answer = struct('result', 'heat_flux', 'units', 'W m-2', ...
        'dimensions', struct('role', 'row', 'name', 'row', 'extent', numel(requested)), ...
        'entities', [], 'values', flux);
    said = request.publish(requested, answer, resultPath);
    published = true;
    notice(said);

    result = gamutexchange.openStudy(resultPath);
    claim = result.attribution();
    stored = result.block('heat_flux', requested);
    [revision, parent] = result.revision();
    declared = result.describe('heat_flux');
    if isempty(claim) || ~strcmp(claim.model.fileId, 'duct-model') || claim.model.revision ~= 1 ...
            || ~strcmp(claim.query.fileId, 'duct-runs') || claim.query.revision ~= 1 ...
            || ~strcmp(result.text('file_id'), 'duct-flux') || ~isequal(revision, int64(1)) ...
            || ~isempty(parent) || ~strcmp(result.text('marking'), marking) ...
            || ~strcmp(declared.units, 'W m-2') || ~isequal(result.rows(), requested) || ~isequal(stored, flux)
        error('receiver:declined', 'the prediction did not read back as written');
    end
    disp('prediction duct-flux revision 1, rows in the requested order');
    for k = 1:numel(requested)
        fprintf('  row %s: heat_flux %g W m-2\n', num2str(requested(k)), stored(k));
    end
    % The attribution is this function's claim; no reader verifies it.
    fprintf('  claims model %s revision %s, query %s revision %s\n', safe(claim.model.fileId), ...
        num2str(claim.model.revision), safe(claim.query.fileId), num2str(claim.query.revision));
catch err
    if published
        error('receiver:unverified', 'receiver: prediction published, but %s', safe(err.message));
    end
    error('receiver:unpublished', 'receiver: no prediction published: %s', safe(err.message));
end
end

% --- the producer ---------------------------------------------------------------

function writeRuns(path, marking, rows, speed, wall)
runs = gamutexchange.newStudy();
runs.setText('file_id', 'duct-runs');
runs.setRevision(1);
runs.setText('marking', marking);
runs.setRows(rows);
runs.addIndexAxis('station', 3);
runs.addTypedQuantity('speed', 'm/s', speed);
runs.addTypedQuantity('wall', 'K', wall, 'axes', {'station'});
notice(runs.create(path));
end

% A layout of no rows declares what the operation takes, in order, and
% supplies. The conductances are data only this application interprets.
function writeModel(path, marking)
layout = gamutexchange.newStudy();
layout.setText('marking', marking);
layout.addIndexAxis('station', 3);
layout.addTypedQuantity('speed', 'm/s', zeros(0, 1));
layout.declareInput('speed', 'condition', [0.5 50]);
layout.addTypedQuantity('wall', 'K', zeros(0, 3), 'axes', {'station'});
layout.declareInput('wall', 'condition', [280 500]);
layout.addTypedQuantity('heat_flux', 'W m-2', zeros(0, 1));
cooling = struct('name', 'cooling', 'type', 'example.duct/1', 'inputs', {{'speed', 'wall'}}, ...
    'results', {{'heat_flux', 'flux'}}, 'numbers', struct('conductance', [2.0; 1.5; 1.0]));
notice(layout.createContract('duct-model', 1, cooling, path));
end

% --- the receiver ---------------------------------------------------------------

% The study as written: row IDs, values and units, bit for bit.
function same = readRuns(runs, rows, speed, wall, expectedMarking)
fileId = runs.text('file_id');
[marking, marked] = runs.text('marking');
ids = runs.rows();
values = runs.values('speed');
declared = runs.describe('speed');
fprintf('study %s revision %s, %d rows\n', safe(fileId), num2str(runs.revision()), numel(ids));
if marked
    fprintf('  marking: %s\n', safe(marking));
end
for k = 1:numel(ids)
    fprintf('  row %s: speed %g %s\n', num2str(ids(k)), values(k), safe(declared.units));
end
profile = runs.describe('wall');
same = strcmp(fileId, 'duct-runs') && runs.revision() == 1 && strcmp(marking, expectedMarking) ...
    && isequal(ids, rows) && isequal(values, speed) && strcmp(declared.units, 'm/s') ...
    && strcmp(profile.units, 'K') && isequal(runs.values('wall'), wall);
end

% Whether this application evaluates the contract, decided from its
% declarations alone; if so, the conductances.
function conductance = recognize(model)
id = model.identity();
operations = model.operations();
fprintf('model %s revision %s\n', safe(id.fileId), num2str(id.revision));
for op = operations
    fprintf('  operation %s, type %s\n', safe(op.name), safe(op.type));
end
if ~(isscalar(operations) && strcmp(operations.type, 'example.duct/1') ...
        && isequal(operations.inputs, {'speed'; 'wall'}) ...
        && isequal(operations.results, {'heat_flux', 'flux'}))
    error('receiver:declined', 'unsupported operation; example.duct/1 takes speed and wall');
end

layout = model.layout();
wall = layout.describe('wall');
declared = layout.input('wall');
if ~strcmp(wall.dtype, 'double') || ~strcmp(wall.units, 'K') || ~isempty(wall.support) ...
        || ~isequal({wall.dimensions.role}, {'row', 'axis'}) || ~isequal(wall.size, [0 3]) ...
        || isempty(declared) || isempty(declared.bounds)
    error('receiver:declined', 'unsupported declaration of wall');
end
fprintf('  wall takes 3 temperatures per run, each from %g to %g K\n', declared.bounds);

numbers = model.numbers(operations.name);
if ~isfield(numbers, 'conductance') || ~isa(numbers.conductance, 'double') ...
        || ~isequal(size(numbers.conductance), [3 1])
    error('receiver:declined', 'invalid conductance data');
end
conductance = numbers.conductance;
end

% heat_flux = speed x sum over stations of conductance x (wall - 300 K), for
% the request's rows in its order.
function flux = evaluate(request, conductance)
inputs = request.inputs();
rows = request.rows();
speed = inputs.block('speed', rows);
wall = inputs.block('wall', rows);
if ~isequal(size(speed), [numel(rows) 1]) || ~isequal(size(wall), [numel(rows) 3])
    error('receiver:declined', 'the request does not match the recognized model');
end
flux = speed .* ((wall - 300) * conductance);
end

function notice(text)
if ~isempty(text)
    fprintf('  library notice: %s\n', safe(text));
end
end

% Text from a file as a terminal shows it without acting on it: printable
% ASCII as is, backslash and every other byte as \xNN.
function out = safe(text)
out = '';
for byte = unicode2native(char(text), 'UTF-8')
    if byte >= 32 && byte < 127 && byte ~= 92
        out(end + 1) = char(byte); %#ok<AGROW>
    else
        out = [out sprintf('\\x%02X', byte)]; %#ok<AGROW>
    end
end
end
