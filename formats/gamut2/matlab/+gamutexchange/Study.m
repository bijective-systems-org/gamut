classdef Study < gamut.internal.Reads & gamut.internal.Columns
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
    %
    %   It also has calls of the gamut package, in which nodes and cells are
    %   positions from 1: values, reasons and mesh read any part of a study, its
    %   rows chosen by ID with rowIds or rowId, as in the other calls here,
    %   and addMesh, addQuantity, addLabel and addFrame add to one being built whose
    %   rows are set, also in parts for one larger than memory. They are the way to
    %   say that a quantity is a result, with role="result", or that the points of a
    %   mesh are, with positions. What they refuse is gamut:<rule>, but for values.
    %   Without a semicolon a study shows what it holds.

    % Gateway handles are numbers the gateway may give again once it is
    % reloaded, so none is saved with the object or readable outside this
    % package's classes, and a view holds none of its own.
    properties (Access = private, Transient)
        Own = []     % the handle of a study this object owns; [] for a view
        Owner = []   % the contract or request a view reads
    end

    properties (Dependent, Hidden, GetAccess = {?gamutexchange.Study, ?gamutexchange.Contract, ...
            ?gamut.OpenStudy}, SetAccess = private)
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
            %SETLONGNAME A name for people, such as 'L/D', for the support,
            %   axis, quantity, label or correspondence name; longName []
            %   removes it.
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
            %   int64 or one double, kept in its class; {} clears them. Or it
            %   is one struct with a field for each key. A key never sets the
            %   marking or other text.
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

        function setSupportFrame(s, support, frame, coordinates)
            %SETSUPPORTFRAME Says which frame the points of a support are in and
            %   which of its coordinates they have, as {'x', 'z'}; frame and
            %   coordinates [] clear both. addFrame adds a frame.
            gamutexchange_mex('set_support_frame', s.Handle, support, frame, coordinates);
        end

        function setFrameComponent(s, name, vector, frame, direction)
            %SETFRAMECOMPONENT Says along which direction of a frame a quantity
            %   is given: 'x', 'y', 'z', 'r' or 'theta', or '-z' for the opposite
            %   of one. vector names the vector that it is a component of, [] for
            %   one by itself. vector, frame and direction [] clear them.
            gamutexchange_mex('set_frame_component', s.Handle, name, vector, frame, direction);
        end

        function setReferenceValues(s, name, values)
            %SETREFERENCEVALUES Says what a quantity, or every component of a
            %   vector, was made with: a struct of the names of constants, of
            %   quantities with one value per row or of vectors of them, by words
            %   such as area. A containers.Map holds words that are no MATLAB
            %   field. They replace those that it had, and struct() clears them.
            try
                [words, names] = gamut.internal.byName(values, [char(name) ' reference values']);
            catch err
                throw(gamut.internal.ours(err, 'gamutexchange'));
            end
            gamutexchange_mex('set_reference_values', s.Handle, name, words, names);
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
        % the option 'compression', the gzip level 0 to 9, 4 unless given. For
        % a receiver with Gamut 3.0, write the file and then
        % gamutexchange.repack it with 'forReader', '3.0'.

        function notice = create(s, path, varargin)
            %CREATE Publishes the study at a new path.
            notice = gamutexchange.internal.publish('create', s.Handle, path, struct(varargin{:}));
        end

        function [added, remarks] = addResults(s, results, revision, path, varargin)
            %ADDRESULTS Revision revision of this study with what results, a
            %   gamutexchange.Study or gamut.OpenStudy, holds for some of its
            %   rows: quantities this study lacks, and values it is missing.
            %   Nothing it holds changes. results names the study it was
            %   computed from in computed_from_version_id. If that version is a
            %   contributor, unknown or absent, verify the rows and give
            %   assumeSameStudy=true. Gamut still refuses contradictions. 'missing' is the
            %   reason code, 1 to 5, why a new quantity misses the rows that
            %   results lacks. 'status' gives rows of results another
            %   category of the status label, an n x 2 cell array of int64
            %   row ID and category. The other options are those of
            %   createRevision, for the texts and notes of the new file.
            %   For 'markingFrom' use 'base' or 'results'.
            %
            %   added holds values, the number this study did not have,
            %   repeated, the number it had and was given again, compared,
            %   the number of inputs and row labels that both hold, which
            %   agree (with none, only the row IDs say that a result is in its
            %   row), status, the
            %   category of each row of results now (n x 2, [] without a
            %   status label), and notice. A row that was filled in can
            %   still say that it failed.
            %   The second output lists comparisons and choices. Use 'strict',
            %   true to refuse unresolved comparisons before writing.
            results = gamutexchange.internal.coupled(results);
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
            [added, remarks] = gamutexchange.internal.publish('add_results', s.Handle, results.Handle, revision, path, ...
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

        function [appended, notice, remarks] = createRevision(s, batch, revision, path, varargin)
            %CREATEREVISION Revision revision of this study, which has a
            %   file_id and a lower revision, with the new rows of batch, a
            %   gamutexchange.Study or gamut.OpenStudy with matching declarations.
            %   appended is the number of rows batch added. If markings differ,
            %   give 'marking' or set 'markingFrom' to 'base' or 'batch'.
            %   'fillMissingResults', true fills absent floating-point result
            %   columns with NaN and the reason unspecified.
            %   The new file has one title, license, references and source. Where
            %   batch says another than this study, give the text that holds for all
            %   rows, such as 'source', 'solver A for runs 1 to 40, solver B for 41 to 60'.
            %   'notes', a struct or as setNotes takes them, are added to those of
            %   this study, and one with the key of an old one takes its place; a
            %   note of batch that this study lacks, or has with another value, must
            %   be among them.
            %   The third output lists comparisons and choices. Use 'strict',
            %   true to refuse unresolved comparisons before writing.
            batch = gamutexchange.internal.coupled(batch);
            [~, options] = gamutexchange.internal.split(varargin, {});      % struct() would take a cell of notes apart
            [appended, notice, remarks] = gamutexchange.internal.publish('create_revision', s.Handle, batch.Handle, ...
                revision, path, options);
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

        function validate(s)
            %VALIDATE Checks every value of the study.
            gamutexchange_mex('validate', s.Handle);
        end

        function tf = checked(s)
            %CHECKED Whether every value of the study has been checked.
            tf = gamutexchange_mex('checked', s.Handle);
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
            %   'axes', 'row_labels', 'mesh_labels' or 'frames', a cell column.
            v = gamutexchange_mex('names', s.Handle, collection);
        end

        function d = describe(s, name)
            %DESCRIBE A quantity's units, support ('' for none), dtype (its
            %   MATLAB class) and dimensions, a struct array of role ('row',
            %   'sites', 'axis', 'samples', 'cells' or 'cell_samples'), name
            %   and extent, with size, the MATLAB size of its values.
            d = gamutexchange_mex('describe', s.Handle, name);
        end

        function [v, codes] = values(s, name, varargin)
            %VALUES The values of a constant, quantity, label, axis or mesh label,
            %   as stored, with their uint8 reason codes: values(name) all of
            %   them, or with rowIds, nodes and cells, a part, as values of
            %   gamut.OpenStudy describes. A single row, node or cell that is
            %   chosen has no dimension.
            try
                v = values@gamut.internal.Reads(s, name, varargin{:});
                if nargout > 1, [~, codes] = s.reasons(name, varargin{:}); end
            catch err
                throw(gamut.internal.ours(err, 'gamutexchange'));
            end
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
            %   cells of a mesh: mesh gives both.
            p = gamutexchange_mex('support', s.Handle, name);
        end

        function i = supportInfo(s, name)
            %SUPPORTINFO Any support: kind ('fixed', 'moving', 'changing' or
            %   'position_fields'), units, dimensions, instances (on a moving
            %   or changing support alone), sites (the site IDs stored) and samples (the sites
            %   its rows select, on a changing support alone).
            i = gamutexchange_mex('support_info', s.Handle, name);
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
            %   none. It is refused for a direction of a frame, which
            %   frameComponent gives.
            c = gamutexchange_mex('component', s.Handle, name);
        end

        function f = frame(s, name)
            %FRAME What a frame states: parent, origin, axes, a struct of x, y
            %   and z, and cylindricalAxis, each [] where it is not stated. The
            %   origin and each axis are the name of a vector, or 'same' for that
            %   of the parent.
            f = gamutexchange_mex('frame', s.Handle, name);
        end

        function f = supportFrame(s, name)
            %SUPPORTFRAME The frame and the coordinates, a cell column, of a
            %   support, or [] when it declares none.
            f = gamutexchange_mex('support_frame', s.Handle, name);
        end

        function c = frameComponent(s, name)
            %FRAMECOMPONENT The vector, frame and direction of any component, or
            %   [] for a quantity that is none. vector is [] for one by itself,
            %   and frame where the direction is a coordinate of its support.
            c = gamutexchange_mex('frame_component', s.Handle, name);
        end

        function v = referenceValues(s, name)
            %REFERENCEVALUES What a quantity was made with, a struct of names by
            %   the producer's words; without fields when it declares none.
            v = gamutexchange_mex('reference_values', s.Handle, name);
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

    methods (Access = protected)
        function varargout = ask(s, command, varargin)
            % rows are IDs in the other calls here, so a position would pass for one.
            for name = {'rows', 'row'}
                if numel(varargin) > 1 && isfield(varargin{2}, name{1})
                    error('gamut:usage', ['a gamutexchange.Study has its rows by their IDs: give %s, or read the file with ' ...
                        'gamut.open, where %s counts from 1'], strrep(name{1}, 'row', 'rowId'), name{1});
                end
            end
            [varargout{1:nargout}] = gamutexchange_mex(command, s.Handle, '', varargin{:});
        end

        function t = shown(s)
            if isempty(s.Handle)
                t = 'gamutexchange.Study, released';
            else
                t = shown@gamut.internal.Reads(s);
            end
        end

        function [run, rows, held] = columns(s)
            w = gamutexchange_mex('column_writer', s.Handle);
            held = onCleanup(@() gamutexchange_mex('writer_stop', w));
            run = @(command, varargin) gamutexchange.internal.publish(command, w, varargin{:});
            rows = numel(s.rows());
        end
    end
end
