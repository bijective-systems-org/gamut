classdef Study < handle
    %STUDY A gamut/2 study: a new one to build (gamutexchange.newStudy),
    %   one read from a file (gamutexchange.openStudy), which the builders
    %   refuse, or a read-only view of a contract's layout or a request's
    %   inputs, which keeps its owner alive.
    %
    %   Values keep their class, double, single or int64, and the extents the
    %   core plans for them, rows first: rows x 1 for one value per row,
    %   rows x axes for an array, rows x sites x axes for a field, and
    %   samples x axes on a changing support. MATLAB leaves a trailing
    %   extent of 1 off; nothing else is reshaped, transposed or converted.
    %   Reason codes are uint8 of the same size, NaN beside each nonzero
    %   code. Row, instance, site and cell IDs are int64, as are selectors
    %   and offsets, which keep the stored zero-based convention.
    %   A refusal is the error gamutexchange:<rule>, or gamutexchange:usage
    %   for what this interface refuses before the core sees it.

    % Gateway handles are numbers the gateway may give again once it is
    % reloaded, so none is saved with the object or readable outside this
    % package's classes, and a view holds none of its own.
    properties (Access = private, Transient)
        Own = []     % the handle of a study this object owns; [] for a view
        Owner = []   % the contract or request a view reads
        Written = 0  % values of the quantity being written in parts
        RowSize = []  % and the size of one row of it
    end

    properties (Dependent, Hidden, GetAccess = {?gamutexchange.Study, ?gamutexchange.Contract}, ...
            SetAccess = private)
        Handle   % the owned handle, or the owner's while it holds one
    end

    methods
        function s = Study(handle, owner)
            %   Study(handle) owns a study the gateway made; Study([], owner)
            %   reads a contract's layout or a request's inputs.
            if nargin > 1
                s.Owner = owner;
            elseif nargin > 0
                s.Own = handle;
            end
        end

        function h = get.Handle(s)
            if isempty(s.Owner)
                h = s.Own;
            elseif isvalid(s.Owner)
                h = s.Owner.Handle;
            else
                h = [];
            end
        end

        function release(s)
            %RELEASE Releases the study now; later calls refuse it. A view
            %   releases nothing of its contract or request.
            h = s.Own;
            s.Own = [];
            s.Owner = [];
            if ~isempty(h)
                gamutexchange_mex('release', h);
            end
        end

        function delete(s)
            s.release();
        end

        % --- building ------------------------------------------------------
        % Each piece is checked as it is added; a refused piece leaves the
        % study as it was.

        function setText(s, key, value)
            %SETTEXT file_id, title, license, source, references, note,
            %   marking, computed_from_version_id, derived_from_version_ids or, on a model's layout,
            %   trained_on_version_ids; value [] removes the key.
            gamutexchange_mex('set_text', s.Handle, key, value);
        end

        function setLongName(s, name, longName)
            %SETDISPLAYNAME A name for people, such as 'L/D', for the
            %   support, axis, quantity, label or correspondence name;
            %   display [] removes it.
            gamutexchange_mex('set_long_name', s.Handle, name, longName);
        end

        function setDescription(s, name, description)
            %SETDESCRIPTION What the support, axis, quantity, label or
            %   correspondence name is, in words of at most 4096 bytes. Say
            %   what its name and units leave open: a sign convention, gauge or
            %   absolute pressure, a coordinate frame, what a mean or a
            %   standard deviation was taken over. [] removes it.
            gamutexchange_mex('set_description', s.Handle, name, description);
        end

        function setNotes(s, notes)
            %SETNOTES Replaces every keyed note: notes is an n x 2 cell
            %   array of key and value, the value text (possibly ''), one
            %   int64 or one double, kept in its class; {} clears them. A
            %   key never sets the marking or other text.
            gamutexchange_mex('set_notes', s.Handle, notes);
        end

        function setRevision(s, revision, parent)
            %SETREVISION The study's revision and, optionally, its parent's.
            if nargin < 3, parent = []; end
            gamutexchange_mex('set_revision', s.Handle, revision, parent);
        end

        function setRows(s, ids)
            %SETROWS The row IDs, an int64 vector, in stored order.
            gamutexchange_mex('set_rows', s.Handle, ids);
        end

        function addSupport(s, name, units, siteIds, points)
            %ADDSUPPORT A fixed support: int64 site IDs and their points,
            %   sites x dimensions, of 1, 2 or 3 columns.
            gamutexchange_mex('add_support', s.Handle, name, units, siteIds, points);
        end

        function addPositionFieldSupport(s, name, units, dimensions, siteIds, vector, reference)
            %ADDPOSITIONFIELDSUPPORT A support whose positions differ from
            %   row to row and are fields: for a shape that a model computes
            %   or takes, or one measured with an uncertainty. Then add one
            %   field per direction, rows x sites in units, and name each with
            %   setComponent(field, vector, 'x'). A standard deviation or
            %   quantile of such a field says how certain the position is.
            %   reference, sites x dimensions, is a shape to compare with,
            %   such as the design. No row has it as its geometry. With one,
            %   dimensions can be [].
            if nargin < 7, reference = []; end
            gamutexchange_mex('add_position_field_support', s.Handle, name, units, dimensions, ...
                siteIds, vector, reference);
        end

        function addMovingSupport(s, name, units, instanceIds, siteIds, points, selectors, group)
            %ADDMOVINGSUPPORT A moving support, once the rows are set: site
            %   IDs and, per instance, a position for each, points instances
            %   x sites x dimensions, and a catalog position per row in
            %   selectors. With group, a row label of role 'group', each row
            %   selects the instance whose ID is its code.
            if nargin < 8, group = []; end
            gamutexchange_mex('add_moving_support', s.Handle, name, units, instanceIds, siteIds, ...
                points, selectors, group);
        end

        function addChangingSupport(s, name, units, instanceIds, geometry, siteIds, points, selectors, group)
            %ADDCHANGINGSUPPORT A changing support, once the rows are set:
            %   instance k holds the sites geometry(k)+1:geometry(k+1) of
            %   siteIds and of points, sites x dimensions, and selectors
            %   holds a catalog position per row. A site ID has meaning
            %   within its instance alone. group as for addMovingSupport.
            if nargin < 9, group = []; end
            gamutexchange_mex('add_changing_support', s.Handle, name, units, instanceIds, geometry, ...
                siteIds, points, selectors, group);
        end

        function setCells(s, support, ids, types, offsets, nodeIds)
            %SETCELLS Cells on a support that is not changing: cell k, of VTK
            %   type types(k), joins the site IDs
            %   nodeIds(offsets(k)+1:offsets(k+1)) in order. types is uint8;
            %   ids, offsets and nodeIds are int64.
            gamutexchange_mex('set_cells', s.Handle, support, ids, types, offsets, nodeIds);
        end

        function setChangingCells(s, support, instanceOffsets, ids, types, offsets, nodeIds)
            %SETCHANGINGCELLS Cells on a changing support in catalog order:
            %   instance k owns cells instanceOffsets(k)+1:instanceOffsets(k+1),
            %   possibly none; the rest as for setCells. Cell and node IDs
            %   are local to their instance.
            gamutexchange_mex('set_changing_cells', s.Handle, support, instanceOffsets, ids, types, ...
                offsets, nodeIds);
        end

        function addCoordinateAxis(s, name, units, coordinates)
            gamutexchange_mex('add_coordinate_axis', s.Handle, name, units, coordinates);
        end

        function addLabelAxis(s, name, labels)
            gamutexchange_mex('add_label_axis', s.Handle, name, labels);
        end

        function addIndexAxis(s, name, length)
            gamutexchange_mex('add_index_axis', s.Handle, name, length);
        end

        function addCorrespondence(s, name, fromSupport, toSupport, fromSites, toSites)
            %ADDCORRESPONDENCE The claim that site fromSites(k) of
            %   fromSupport is site toSites(k) of toSupport, pairs of int64
            %   site IDs, never matched by position.
            gamutexchange_mex('add_correspondence', s.Handle, name, fromSupport, toSupport, ...
                fromSites, toSites);
        end

        function addTypedQuantity(s, name, units, values, varargin)
            %ADDTYPEDQUANTITY Values per row, or a node field on 'support'.
            %   values is rows x axes..., rows x sites x axes... on a fixed
            %   or moving support, or samples x axes... on a changing one,
            %   axes in the order of 'axes'. 'reasons' holds a uint8
            %   code per value, of the same size; omit it when every value
            %   is present.
            p = inputParser;
            p.addParameter('axes', {});
            p.addParameter('support', '');
            p.addParameter('reasons', []);
            p.parse(varargin{:});
            gamutexchange_mex('add_typed_quantity', s.Handle, name, units, values, ...
                p.Results.axes, p.Results.support, p.Results.reasons);
        end

        function addCellQuantity(s, name, units, values, support, varargin)
            %ADDCELLQUANTITY A cell field on the cells of support: values is
            %   rows x cells x axes..., or cell samples x axes... on a
            %   changing support, cells in stored order and axes in the
            %   order of 'axes'. 'reasons' as for addTypedQuantity.
            p = inputParser;
            p.addParameter('axes', {});
            p.addParameter('reasons', []);
            p.parse(varargin{:});
            gamutexchange_mex('add_cell_quantity', s.Handle, name, units, values, ...
                p.Results.axes, support, p.Results.reasons);
        end

        function n = beginQuantity(s, name, units, class, varargin)
            %BEGINQUANTITY A quantity written a part at a time, for one
            %   larger than memory: class is 'double', 'single' or 'int64',
            %   and 'axes' and 'support' are as for addTypedQuantity, with
            %   'cells', true for a cell field. n is the number of values it
            %   has. Give them in order with writeValues, the rows first,
            %   then finishQuantity. Until then the study takes no other call.
            p = inputParser;
            p.addParameter('axes', {});
            p.addParameter('support', '');
            p.addParameter('cells', false);
            p.parse(varargin{:});
            [n, s.RowSize] = gamutexchange_mex('begin_quantity', s.Handle, name, units, class, ...
                p.Results.axes, p.Results.support, p.Results.cells);
            s.Written = 0;
        end

        function writeValues(s, values, reasons)
            %WRITEVALUES The next values of the quantity begun: some whole
            %   rows in the arrangement of addTypedQuantity, such as k x
            %   sites x axes, or one row, sites x axes (on a changing
            %   support samples in place of rows and sites), or any number
            %   of values as a vector, the last axis fastest. reasons is a
            %   uint8 code for each when any is missing.
            if nargin < 3, reasons = []; end
            if ~isvector(values) && ~isempty(values)
                given = size(values);
                row = s.RowSize(1:max([0, find(s.RowSize ~= 1, 1, 'last')]));
                one = given(1:find(given ~= 1, 1, 'last'));
                if ~isequal(one, row) && ~isequal(one(2:end), row)
                    error('gamutexchange:usage', ['a part of size %s given; it is whole rows, ' ...
                        'k x %s, or one row of that size, or a vector; nothing is reshaped'], ...
                        strjoin(string(given), ' x '), strjoin(string(s.RowSize), ' x '));
                end
                if mod(s.Written, prod(s.RowSize)) ~= 0
                    error('gamutexchange:usage', ['rows are given where %d values of a row ' ...
                        'are written; finish it with a vector first'], mod(s.Written, prod(s.RowSize)));
                end
            end
            s.Written = s.Written + gamutexchange_mex('write_values', s.Handle, s.Written, values, reasons);
        end

        function finishQuantity(s)
            %FINISHQUANTITY Adds the quantity once all its values are given.
            gamutexchange_mex('finish_quantity', s.Handle);
        end

        function discardQuantity(s)
            %DISCARDQUANTITY Drops the quantity begun.
            gamutexchange_mex('discard_quantity', s.Handle);
        end

        function beginMovingSupport(s, name, units, dimensions, instanceIds, siteIds, selectors, group)
            %BEGINMOVINGSUPPORT A moving support whose positions are given an
            %   instance at a time with writeInstance, for geometry larger
            %   than memory; the rest is as for addMovingSupport.
            if nargin < 8, group = []; end
            gamutexchange_mex('begin_moving_support', s.Handle, name, units, dimensions, ...
                instanceIds, siteIds, selectors, group);
        end

        function beginChangingSupport(s, name, units, dimensions, instanceIds, siteCounts, selectors, varargin)
            %BEGINCHANGINGSUPPORT A changing support given an instance at a
            %   time with writeInstance: siteCounts holds the sites of each
            %   instance (int64). For a support with cells give 'cellCounts',
            %   the cells of each, and 'nodeIdCount', the node IDs of all
            %   cells together. 'group' as for addMovingSupport.
            p = inputParser;
            p.addParameter('cellCounts', []);
            p.addParameter('nodeIdCount', 0);
            p.addParameter('group', []);
            p.parse(varargin{:});
            gamutexchange_mex('begin_changing_support', s.Handle, name, units, dimensions, ...
                instanceIds, siteCounts, p.Results.cellCounts, p.Results.nodeIdCount, selectors, ...
                p.Results.group);
        end

        function writeInstance(s, instanceId, points, siteIds, cells)
            %WRITEINSTANCE The next instance of the support begun, in the
            %   order of its instance IDs: points, sites x dimensions, and on
            %   a changing support the siteIds and the cells, a struct of
            %   ids, types, offsets from 0 and nodeIds, or [] for none.
            if nargin < 4, siteIds = []; end
            if nargin < 5, cells = []; end
            gamutexchange_mex('write_instance', s.Handle, instanceId, siteIds, points, cells);
        end

        function finishSupport(s)
            %FINISHSUPPORT Adds the support once every instance is given.
            gamutexchange_mex('finish_support', s.Handle);
        end

        function discardSupport(s)
            %DISCARDSUPPORT Drops the support begun.
            gamutexchange_mex('discard_support', s.Handle);
        end

        function addConstant(s, name, units, value)
            %ADDCONSTANT One value for the whole study, double, single or
            %   int64, kept bit for bit.
            gamutexchange_mex('add_constant', s.Handle, name, units, value);
        end

        function declareInput(s, name, role, bounds)
            %DECLAREINPUT role 'design', 'condition' or 'time', with the
            %   bounds [lower upper] the input lies in, if given; role []
            %   clears the declaration. No value is checked against them.
            if nargin < 4, bounds = []; end
            gamutexchange_mex('declare_input', s.Handle, name, role, bounds);
        end

        function declareResult(s, name, result)
            %DECLARERESULT States that a quantity is a result, in place of an
            %   input declaration. A quantity without either is one of which
            %   nobody said what it is. result false states nothing.
            if nargin < 3, result = true; end
            gamutexchange_mex('declare_result', s.Handle, name, logical(result));
        end

        function setRoundBits(s, name, bits)
            %SETROUNDBITS Records the BitRound mantissa count the producer
            %   used for a result; bits [] clears it. No value is rounded.
            gamutexchange_mex('set_round_bits', s.Handle, name, bits);
        end

        function setRelation(s, name, of, varargin)
            %SETRELATION Declares that quantity name describes the result
            %   of, replacing any relation it had: by a 'statistic', 'std'
            %   or 'quantile' with its probability 'q' and optionally the
            %   'method' that obtained it, or as a derivative with respect
            %   to 'withRespectTo', a scalar input. A part left [] is not
            %   declared; '' is text given. of [] clears the relation.
            p = inputParser;
            p.addParameter('statistic', []);
            p.addParameter('q', []);
            p.addParameter('method', []);
            p.addParameter('withRespectTo', []);
            p.parse(varargin{:});
            gamutexchange_mex('set_relation', s.Handle, name, of, p.Results.statistic, ...
                p.Results.q, p.Results.method, p.Results.withRespectTo);
        end

        function setComponent(s, name, vector, axis)
            %SETCOMPONENT Names a field's vector and its component axis, 'x',
            %   'y' or 'z'; vector and axis [] clear both.
            gamutexchange_mex('set_component', s.Handle, name, vector, axis);
        end

        function setRunGroup(s, name, label)
            %SETRUNGROUP Names a group label as the run group of the time
            %   input name; label [] clears it.
            gamutexchange_mex('set_run_group', s.Handle, name, label);
        end

        function addRowLabel(s, name, role, categories, codes)
            %ADDROWLABEL A label per row: role 'group', 'categorical', 'split'
            %   or 'status', its ordered categories, and one code per row, a
            %   zero-based position in categories, int32 or int64, the width
            %   stored.
            gamutexchange_mex('add_row_label', s.Handle, name, role, categories, codes);
        end

        function addMeshLabel(s, name, support, dimension, codes, categories)
            %ADDMESHLABEL A code per stored site (dimension 'sites') or cell
            %   ('cells') of support, in its stored order, catalog order on a
            %   changing support, int32 or int64, the width stored. Without
            %   categories, or with [], each code is a signed identifier;
            %   with ordered categories, a zero-based position in them.
            if nargin < 6, categories = []; end
            gamutexchange_mex('add_mesh_label', s.Handle, name, support, dimension, codes, categories);
        end

        function setGeneralisationGroup(s, label)
            %SETGENERALISATIONGROUP Names a group label as the study's
            %   generalisation group; label [] clears it.
            gamutexchange_mex('set_generalisation_group', s.Handle, label);
        end

        % --- new files -----------------------------------------------------
        % Each publishes a new file and never replaces one. It returns the
        % library's notice after publication: '' or a cleanup notice
        % beginning 'published; '. A refusal publishes nothing. Each takes
        % the options 'forReader', '3.0' to write a file that Gamut 3.0
        % opens, 'compression', the gzip level 0 to 9, 4 unless given, and
        % 'shuffle', true or false.

        function notice = create(s, path, varargin)
            %CREATE Publishes the study at a new path.
            notice = gamutexchange.internal.publish('create', s.Handle, path, struct(varargin{:}));
        end

        function added = addResults(s, results, revision, path, varargin)
            %ADDRESULTS Revision revision of this study with what results, a
            %   gamutexchange.Study, holds for some of its
            %   rows: quantities this study lacks, and values it is missing.
            %   Nothing it holds changes. results names the study it was
            %   computed from in the text computed_from_version_id; without
            %   it, 'assumeSameStudy', true is your word for it. 'missing' is the
            %   reason code, 1 to 4, why a new quantity misses the rows that
            %   results lacks. 'status' gives rows of results another
            %   category of the status label, an n x 2 cell array of int64
            %   row ID and category.
            %
            %   added holds values, the number this study did not have,
            %   repeated, the number it had and was given again, compared,
            %   the number of inputs and row labels that both hold, which
            %   agree (with none, only the row IDs say that a result is in its
            %   row), status, the
            %   category of each row of results now (n x 2, [] without a
            %   status label), and notice. A row that was filled in can
            %   still say that it failed.
            [own, options] = gamutexchange.internal.split(varargin, {'assumeSameStudy', 'missing', 'status'});
            if ~isfield(own, 'assumeSameStudy'), own.assumeSameStudy = false; end
            if ~isfield(own, 'missing') || isempty(own.missing), own.missing = 0; end
            if ~isfield(own, 'status') || isempty(own.status), own.status = cell(0, 2); end
            changed = zeros(0, 1, 'int64');
            for k = 1:size(own.status, 1)
                id = own.status{k, 1};
                if ~isa(id, 'int64') || ~isscalar(id)
                    error('gamutexchange:usage', 'the row IDs of status are int64 numbers');
                end
                changed(k, 1) = id;
            end
            added = gamutexchange.internal.publish('add_results', s.Handle, results.Handle, revision, path, ...
                own.assumeSameStudy, own.missing, changed, own.status(:, 2), options);
            now = [];
            for name = s.names('row_labels')'
                l = s.rowLabel(name{1});
                if ~strcmp(l.role, 'status'), continue; end
                rows = results.rows();
                [~, at] = ismember(rows, s.rows());
                now = [num2cell(rows), l.categories(double(l.codes(at)) + 1)];
                [given, k] = ismember(rows, changed);
                now(given, 2) = own.status(k(given), 2);
            end
            added = struct('values', added.values, 'repeated', added.repeated, ...
                'compared', added.compared, 'status', {now}, ...
                'notice', added.notice);
        end

        function [appended, notice] = createRevision(s, batch, revision, path, varargin)
            %CREATEREVISION Revision revision of this study, which has a
            %   file_id and a lower revision, with the new rows of batch, a
            %   gamutexchange.Study of the same declarations and no
            %   identity: this study's rows, then batch's. appended is the
            %   number of rows batch added.
            [appended, notice] = gamutexchange.internal.publish('create_revision', s.Handle, batch.Handle, ...
                revision, path, struct(varargin{:}));
        end

        function notice = createContract(s, modelId, revision, operations, path, parent, varargin)
            %CREATECONTRACT A model contract whose layout is this study, of
            %   no rows. operations is a struct array: name, type, inputs
            %   (in the order the operation takes them), results (an n x 2
            %   cell array of result and output key), and optionally numbers
            %   (a struct only the application interprets: a vector is one
            %   axis, uint8 raw bytes) and repr (descriptive text).
            if nargin < 6, parent = []; end
            notice = gamutexchange.internal.publish('create_contract', s.Handle, modelId, revision, ...
                operations, path, parent, struct(varargin{:}));
        end

        % --- reading -------------------------------------------------------

        function [value, present] = text(s, key)
            %TEXT file_id, title, license, source, references, note,
            %   marking, computed_from_version_id, derived_from_version_ids or
            %   trained_on_version_ids; format_version, version_id,
            %   ancestor_version_ids, created and writer; in a prediction
            %   model_version_id and query_version_id. present is false, and
            %   value '', when it is absent.
            [value, present] = gamutexchange_mex('text', s.Handle, key);
        end

        function d = longName(s, name)
            %DISPLAYNAME The name for people of an object, or [] for none.
            d = gamutexchange_mex('long_name', s.Handle, name);
        end

        function d = description(s, name)
            %DESCRIPTION What an object is, in the producer's words, or [].
            d = gamutexchange_mex('description', s.Handle, name);
        end

        function validate(s)
            %VALIDATE Checks every value of the study.
            gamutexchange_mex('validate', s.Handle);
        end

        function tf = checked(s)
            %CHECKED Whether every value of the study has been checked.
            tf = gamutexchange_mex('checked', s.Handle);
        end

        function g = geometry(s, support, varargin)
            %GEOMETRY The geometry that one row has, geometry(name, 'row',
            %   id), or one instance of the catalog, geometry(name,
            %   'instance', id), read alone; a fixed support takes neither. g
            %   holds instance ([] on a fixed support), siteIds, points,
            %   sites x dimensions, and cells with offsets from 0, or [].
            p = inputParser;
            p.addParameter('row', []);
            p.addParameter('instance', []);
            p.parse(varargin{:});
            g = gamutexchange_mex('geometry', s.Handle, support, p.Results.instance, p.Results.row);
        end

        function n = notes(s)
            %NOTES The keyed notes as setNotes takes them, in byte order of
            %   the keys: an n x 2 cell array of key and value (text, int64
            %   or double). Read the note and the marking with text.
            n = gamutexchange_mex('notes', s.Handle);
        end

        function [number, parent] = revision(s)
            %REVISION The revision and the parent revision, int64, each []
            %   when not declared.
            [number, parent] = gamutexchange_mex('revision', s.Handle);
        end

        function ids = rows(s)
            %ROWS The row IDs, an int64 column, in stored order.
            ids = gamutexchange_mex('rows', s.Handle);
        end

        function v = names(s, collection)
            %NAMES The names in 'supports', 'quantities', 'correspondences',
            %   'axes', 'row_labels' or 'mesh_labels', a cell column.
            v = gamutexchange_mex('names', s.Handle, collection);
        end

        function d = describe(s, name)
            %DESCRIBE A quantity's units, support ('' for none), dtype (its
            %   MATLAB class) and dimensions, a struct array of role ('row',
            %   'sites', 'axis', 'samples', 'cells' or 'cell_samples'), name
            %   and extent, with size, the MATLAB size of its values.
            d = gamutexchange_mex('describe', s.Handle, name);
        end

        function [v, reasons] = values(s, name)
            %VALUES Every value of a constant, row quantity or node field on a
            %   fixed or moving support, as stored, with its reason codes.
            [v, reasons] = gamutexchange_mex('values', s.Handle, name);
        end

        function [values, reasons] = block(s, name, rows, spans)
            %BLOCK Row values or a node field on a fixed or moving support for
            %   the int64 row IDs in rows, in that order, with their reason
            %   codes. The block keeps every dimension. spans, an n x 2 cell
            %   array such as {'wall', 5:9; 'band', 2}, takes a range of
            %   positions of a dimension, the first being 1.
            if nargin < 4, spans = []; end
            [values, reasons] = gamutexchange_mex('block', s.Handle, name, rows, spans);
        end

        function [values, reasons] = cellBlock(s, name, support, rows, spans)
            %CELLBLOCK A cell field on the cells of support for the int64 row
            %   IDs in rows, in that order, with its reason codes: rows x
            %   cells x axes... The block keeps every dimension. spans as for
            %   block.
            if nargin < 5, spans = []; end
            [values, reasons] = gamutexchange_mex('cell_block', s.Handle, name, support, rows, spans);
        end

        function [values, reasons, instanceIds, rowOffsets] = changingBlock(s, name, support, rows, spans)
            %CHANGINGBLOCK A node field on the changing support for the
            %   int64 row IDs in rows, in that order, whole rows packed:
            %   samples x axes..., with its reason codes. Row k selects
            %   instance instanceIds(k) and holds the samples
            %   rowOffsets(k)+1:rowOffsets(k+1), in its sites' order. spans as
            %   for block, of fixed axes alone.
            if nargin < 5, spans = []; end
            [values, reasons, instanceIds, rowOffsets] = gamutexchange_mex('changing_block', ...
                s.Handle, name, support, rows, spans);
        end

        function [values, reasons, instanceIds, rowOffsets] = changingCellBlock(s, name, support, rows, spans)
            %CHANGINGCELLBLOCK As changingBlock, for a cell field: cell
            %   samples x axes..., with its own offsets.
            if nargin < 5, spans = []; end
            [values, reasons, instanceIds, rowOffsets] = gamutexchange_mex('changing_cell_block', ...
                s.Handle, name, support, rows, spans);
        end

        function v = constant(s, name)
            v = gamutexchange_mex('constant', s.Handle, name);
        end

        function p = support(s, name)
            %SUPPORT A fixed support: units, dimensions, siteIds (int64, in
            %   stored order) and points, sites x dimensions. It leaves out the
            %   cells of a mesh: geometry gives sites, points and cells.
            p = gamutexchange_mex('support', s.Handle, name);
        end

        function i = supportInfo(s, name)
            %SUPPORTINFO Any support: kind ('fixed', 'moving', 'changing' or
            %   'position_fields'), units, dimensions, instances (on a moving
            %   or changing support alone), sites (the site IDs stored) and samples (the sites
            %   its rows select, on a changing support alone).
            i = gamutexchange_mex('support_info', s.Handle, name);
        end

        function p = positionFieldSupport(s, name)
            %POSITIONFIELDSUPPORT The vector whose components are the
            %   positions, with units, dimensions, siteIds and reference, a
            %   shape to compare with ([] for none). geometry gives the shape
            %   of a row.
            p = gamutexchange_mex('position_field_support', s.Handle, name);
        end

        function m = movingSupport(s, name)
            %MOVINGSUPPORT A moving support as addMovingSupport takes it:
            %   units, instanceIds, siteIds, points (instances x sites x
            %   dimensions), selectors and group ([] for none).
            m = gamutexchange_mex('moving_support', s.Handle, name);
        end

        function c = catalog(s, name)
            %CATALOG A changing support as addChangingSupport takes it:
            %   units, dimensions, instanceIds, geometry, siteIds, points
            %   (sites x dimensions) and group ([] for none).
            c = gamutexchange_mex('catalog', s.Handle, name);
        end

        function [instanceIds, rowOffsets] = selection(s, support, rows)
            %SELECTION The instance each of the int64 row IDs in rows, in
            %   that order, selects on a changing support, even one that
            %   holds no field: row k holds the samples
            %   rowOffsets(k)+1:rowOffsets(k+1). A field's block carries its
            %   own offsets.
            [instanceIds, rowOffsets] = gamutexchange_mex('selection', s.Handle, support, rows);
        end

        function c = cells(s, support)
            %CELLS The cells of a support that is not changing as setCells takes
            %   them, ids, types, offsets and nodeIds, each a column in
            %   stored order; [] for a point set.
            c = gamutexchange_mex('cells', s.Handle, support);
        end

        function c = changingCells(s, support)
            %CHANGINGCELLS The cells of a changing support as
            %   setChangingCells takes them, instanceOffsets, ids, types,
            %   offsets and nodeIds, each a column in catalog order; [] when
            %   it declares none.
            c = gamutexchange_mex('changing_cells', s.Handle, support);
        end

        function a = axis(s, name)
            %AXIS A fixed axis: kind ('coordinates', 'labels' or 'index'),
            %   units, length, and its coordinates or labels.
            a = gamutexchange_mex('axis', s.Handle, name);
        end

        function i = input(s, name)
            %INPUT A quantity's input declaration, role and bounds ([] for
            %   none), or [] when it declares none.
            i = gamutexchange_mex('input', s.Handle, name);
        end

        function r = isResult(s, name)
            %ISRESULT Whether the file says that a quantity is a result;
            %   false where it does not say, and for an input or a constant.
            r = gamutexchange_mex('is_result', s.Handle, name);
        end

        function b = roundBits(s, name)
            %ROUNDBITS The declared BitRound mantissa count, int64, or []
            %   when none is declared.
            b = gamutexchange_mex('round_bits', s.Handle, name);
        end

        function r = relation(s, name)
            %RELATION The result a quantity describes: of, statistic, q,
            %   method and withRespectTo, each part not declared [], or []
            %   when it declares none.
            r = gamutexchange_mex('relation', s.Handle, name);
        end

        function c = component(s, name)
            %COMPONENT A field's vector and axis, or [] when it declares
            %   none.
            c = gamutexchange_mex('component', s.Handle, name);
        end

        function l = runGroup(s, name)
            %RUNGROUP The group label a time input names as its run group,
            %   or [] for none.
            l = gamutexchange_mex('run_group', s.Handle, name);
        end

        function l = rowLabel(s, name)
            %ROWLABEL A row label: role, categories, a cell column in order,
            %   and codes, a column of one per row in stored order, int32 or
            %   int64 as stored.
            l = gamutexchange_mex('row_label', s.Handle, name);
        end

        function l = meshLabel(s, name)
            %MESHLABEL A mesh label as addMeshLabel takes it: support,
            %   dimension ('sites' or 'cells'), categories, a cell column in
            %   order or [] for signed identifiers, and codes, a column of one
            %   per site or cell in stored order, int32 or int64 as stored.
            l = gamutexchange_mex('mesh_label', s.Handle, name);
        end

        function l = generalisationGroup(s)
            %GENERALISATIONGROUP The group label the study names as its
            %   generalisation group, or [] for none.
            l = gamutexchange_mex('generalisation_group', s.Handle);
        end

        function c = correspondence(s, name)
            %CORRESPONDENCE A correspondence as addCorrespondence takes it:
            %   fromSupport, toSupport, and fromSites and toSites, int64
            %   columns of its pairs in stored order.
            c = gamutexchange_mex('correspondence', s.Handle, name);
        end

        function a = attribution(s)
            %ATTRIBUTION What a prediction claims made it, a claim no reader
            %   verifies: the model's and the query's identities (fileId,
            %   revision) and each operation's binding; [] for any other
            %   study.
            a = gamutexchange_mex('attribution', s.Handle);
        end
    end
end
