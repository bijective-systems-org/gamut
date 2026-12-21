classdef Study < handle
    %STUDY A gamut-draft/2 study: a new one to build (gamutexchange.newStudy),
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
            %SETTEXT file_id, title, license, source, references, note or
            %   marking; value [] removes the key.
            gamutexchange_mex('set_text', s.Handle, key, value);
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
            %SETCELLS Cells on a fixed or moving support: cell k, of VTK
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
        % beginning 'published; '. A refusal publishes nothing.

        function notice = create(s, path)
            notice = gamutexchange_mex('create', s.Handle, path);
        end

        function [appended, notice] = createRevision(s, batch, revision, path)
            %CREATEREVISION Revision revision of this study, which has a
            %   file_id and a lower revision, with the new rows of batch, a
            %   gamutexchange.Study of the same declarations and no
            %   identity: this study's rows, then batch's. appended is the
            %   number of rows batch added.
            [appended, notice] = gamutexchange_mex('create_revision', s.Handle, batch.Handle, ...
                revision, path);
        end

        function notice = createContract(s, modelId, revision, operations, path, parent)
            %CREATECONTRACT A model contract whose layout is this study, of
            %   no rows. operations is a struct array: name, type, inputs
            %   (in the order the operation takes them), results (an n x 2
            %   cell array of result and output key), and optionally numbers
            %   (a struct only the application interprets: a vector is one
            %   axis, uint8 raw bytes) and repr (descriptive text).
            if nargin < 6, parent = []; end
            notice = gamutexchange_mex('create_contract', s.Handle, modelId, revision, ...
                operations, path, parent);
        end

        % --- reading -------------------------------------------------------

        function [value, present] = text(s, key)
            %TEXT file_id, title, license, source, references, note or
            %   marking; present is false, and value '', when it is absent.
            [value, present] = gamutexchange_mex('text', s.Handle, key);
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

        function [values, reasons] = block(s, name, rows)
            %BLOCK Row values or a node field on a fixed or moving support for
            %   the int64 row IDs in rows, in that order, with their reason
            %   codes. The block keeps every dimension.
            [values, reasons] = gamutexchange_mex('block', s.Handle, name, rows);
        end

        function [values, reasons] = cellBlock(s, name, support, rows)
            %CELLBLOCK A cell field on the cells of support for the int64 row
            %   IDs in rows, in that order, with its reason codes: rows x
            %   cells x axes... The block keeps every dimension.
            [values, reasons] = gamutexchange_mex('cell_block', s.Handle, name, support, rows);
        end

        function [values, reasons, instanceIds, rowOffsets] = changingBlock(s, name, support, rows)
            %CHANGINGBLOCK A node field on the changing support for the
            %   int64 row IDs in rows, in that order, whole rows packed:
            %   samples x axes..., with its reason codes. Row k selects
            %   instance instanceIds(k) and holds the samples
            %   rowOffsets(k)+1:rowOffsets(k+1), in its sites' order.
            [values, reasons, instanceIds, rowOffsets] = gamutexchange_mex('changing_block', ...
                s.Handle, name, support, rows);
        end

        function [values, reasons, instanceIds, rowOffsets] = changingCellBlock(s, name, support, rows)
            %CHANGINGCELLBLOCK As changingBlock, for a cell field: cell
            %   samples x axes..., with its own offsets.
            [values, reasons, instanceIds, rowOffsets] = gamutexchange_mex('changing_cell_block', ...
                s.Handle, name, support, rows);
        end

        function v = constant(s, name)
            v = gamutexchange_mex('constant', s.Handle, name);
        end

        function p = support(s, name)
            %SUPPORT A fixed support: units, dimensions, siteIds (int64, in
            %   stored order) and points, sites x dimensions.
            p = gamutexchange_mex('support', s.Handle, name);
        end

        function i = supportInfo(s, name)
            %SUPPORTINFO Any support: kind ('fixed', 'moving' or
            %   'changing'), units, dimensions, instances (0 on a fixed
            %   support), sites (the site IDs stored) and samples (the sites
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
            %CELLS The cells of a fixed or moving support as setCells takes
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
