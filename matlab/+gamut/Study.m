classdef Study < gamut.internal.Opened
    %STUDY A gamut/1 file open to read (gamut.open), to add runs in place
    %   (gamut.open with mode="a"), or to write by the older way to declare a
    %   study (gamut.create).
    %   Positions (rows, nodes, cells) are 1-based here, as MATLAB indexes;
    %   arrays come back with the logical axes (row, node) in that order.
    %
    %   Open to read, it has the calls of every study, of either format: names,
    %   describe, values, reasons, mesh, and the properties format, nRows, rowIds
    %   and notes. Without a semicolon it shows what it holds. The other calls
    %   that read, such as getField, select and table, are of gamut/1 alone, and
    %   keep the dimension of a single row.
    %
    %   A study loaded from a MAT-file, or sent to a parfor worker, is not
    %   open: open its file again there.

    properties (SetAccess = private)
        Path
    end
    properties (Hidden, Transient)
        % Not saved with a workspace: a study loaded from one is not open.
        Handle
        RemoveOnClose = false   % an evaluated file in a temporary place
        Warns = false           % open to append, and no error of close has reached the caller
        More = []               % the gateway's writer of runs that come with a gamut.Mesh
    end
    properties (Hidden)
        Writing
        MeshKind
        Per
        Group
        Axes = 3
        Arrays = {}             % the names of the declared arrays
        Declared = []           % open to append, what each name is, from declared
    end

    methods
        function s = Study(handle, path, writing, meshKind, per)
            s.Handle = handle;
            s.Path = path;
            s.Writing = writing;
            s.MeshKind = meshKind;
            s.Per = per;
            if ~writing
                s.MeshKind = s.info1('mesh_kind');
                s.Per = s.info1('per');
            end
            if startsWith(s.Per, 'group:')
                s.Group = extractAfter(s.Per, 'group:');
            else
                s.Group = '';
            end
        end

        function close(s)
            %CLOSE Finishes the file.  A refused close (a shared mesh never
            %   set, a model file without a model) keeps it open to fix and
            %   close again.
            if ~isempty(s.Handle)
                s.More = [];    % the gateway ends it, also where close is refused
                try
                    gamut_mex('close', s.Handle);
                catch err
                    s.Warns = false;
                    rethrow(err);
                end
                s.Handle = [];
                if s.RemoveOnClose && isfile(s.Path)
                    delete(s.Path);
                end
            end
        end

        function delete(s)
            % An error has no one to go to here: that of an append is a
            % warning, as it can name the copy that has the added runs.
            warns = s.Warns;
            try
                s.close();
            catch err
                s.abandon(false);
                if warns, warning('gamut:notAdded', '%s', err.message); end
            end
        end

        % --- writing -------------------------------------------------------

        function setMesh(s, points, cells, labels, nNodes)
            %SETMESH The mesh: points (nodes x axes) when fixed, cells as
            %   {types, offsets, connectivity} (0-based node numbers, as VTK),
            %   fixed mesh labels as a struct; nNodes when points come per run.
            if nargin < 3, cells = {}; end
            if nargin < 4, labels = struct(); end
            gamut_mex('geometry_begin', s.Handle);
            if isempty(points)
                if nargin < 5
                    error('gamut:usage', ['give the points, or nNodes when the coordinates come with the runs: ' ...
                        'setMesh([], cells, labels, nNodes)']);
                end
                gamut_mex('geometry_points', s.Handle, [], nNodes, s.Axes);
            else
                gamut_mex('geometry_points', s.Handle, points);
            end
            s.stageCells(cells, labels);
            gamut_mex('set_mesh', s.Handle);
        end

        function id = addRun(s, values, varargin)
            %ADDRUN Adds one run: values is a struct of parameters, label names,
            %   scalars and arrays (a vector of its values); 'fields', 'points',
            %   'cells', 'meshLabels' optional.  Returns the run's row id, int64.
            %
            %   In a study that gamut.open(path, mode="a") opened, give the run as
            %   to addRun of gamut.NewStudy instead: a field or vector among the
            %   values, or as an array on mesh, a gamut.Mesh.
            %
            %       study.addRun(struct('angle', 4, 'cl', 0.44), mesh=wing)
            p = inputParser;
            p.addParameter('mesh', []);
            p.addParameter('fields', struct());
            p.addParameter('points', []);
            p.addParameter('cells', {});
            p.addParameter('meshLabels', struct());
            p.parse(varargin{:});
            gamut.internal.oneStruct(values, 'values', ...
                'Add one struct per run as addRuns(struct2table(r)). ');
            gamut.internal.oneStruct(p.Results.fields, 'fields');
            earlier = numel(setdiff(p.Parameters, [p.UsingDefaults, {'mesh'}])) > 0;
            if nnz(cellfun(@(name) strcmpi(string(name), "mesh"), varargin(1:2:end))) > 1
                error('gamut:usage', 'addRun: mesh is given twice');
            end
            if ~isempty(p.Results.mesh) || (~earlier && s.asNew(values))
                if earlier
                    error('gamut:usage', 'give the mesh of the run as mesh, or its fields, points and cells, not both');
                end
                id = s.addMore(values, p.Results.mesh);
                return
            end
            names = fieldnames(values);
            columns = struct();
            for k = 1:numel(names)
                v = values.(names{k});
                if ischar(v), v = {v}; end
                % A number of MATLAB is a double, also a whole one for an input of int64.
                if isa(v, 'double') && ~isempty(s.Declared) && any(strcmp(names{k}, s.Declared.names(s.Declared.whole > 0))) ...
                        && all(v(:) == fix(v(:)) & abs(v(:)) < 2^53)
                    v = int64(v);
                end
                columns.(names{k}) = v;
            end
            fields = p.Results.fields;
            fn = fieldnames(fields);
            for k = 1:numel(fn)
                f = fields.(fn{k});
                if ~strcmp(s.MeshKind, 'changing'), f = reshape(f, 1, []); end
                fields.(fn{k}) = f;
            end
            pts = {};
            if ~isempty(p.Results.points), pts = {p.Results.points}; end
            cells = {};
            if ~isempty(p.Results.cells), cells = {p.Results.cells}; end
            id = s.commit(1, columns, fields, pts, cells, {p.Results.meshLabels});
        end

        function ids = addRuns(s, columns, varargin)
            %ADDRUNS Adds many runs: columns maps each name to one value per run,
            %   as a struct of columns or a table (readtable's) does, with a
            %   label as names (text or categorical) and an array as runs x
            %   length; 'fields' rows x sites, where values on a grid, runs x
            %   nx x ny, are given as reshape(P, size(P, 1), []) if nx
            %   varies fastest along the sites; 'points',
            %   'cells' and 'meshLabels' a cell array of one per run.  A
            %   struct array r of one struct per run is given as
            %   struct2table(r).  Returns the row ids, an int64 row of one per
            %   run (1 x 0 for none).
            p = inputParser;
            p.addParameter('fields', struct());
            p.addParameter('points', {});
            p.addParameter('cells', {});
            p.addParameter('meshLabels', {});
            p.parse(varargin{:});
            if istable(columns), columns = table2struct(columns, 'ToScalar', true); end
            if ~isstruct(columns)
                error('gamut:usage', 'columns are a struct of columns or a table, not a %s', class(columns));
            end
            gamut.internal.oneStruct(columns, 'columns', ...
                'Add one struct per run as addRuns(struct2table(r)). ');
            gamut.internal.oneStruct(p.Results.fields, 'fields');
            names = fieldnames(columns);
            if isempty(names)
                error('gamut:E5', 'addRuns needs at least one column: its length is the number of runs');
            end
            for k = 1:numel(names)              % one name, as addRun takes it
                if ischar(columns.(names{k})), columns.(names{k}) = {columns.(names{k})}; end
            end
            ids = s.commit(s.runsIn(columns), columns, p.Results.fields, p.Results.points, ...
                p.Results.cells, p.Results.meshLabels);
        end

        function setNote(s, key, value)
            gamut_mex('set_note', s.Handle, key, value);
        end

        function addModel(s, id, model, inputs, repr)
            %ADDMODEL Adds a model to a model file: its id, the model (an
            %   object with a Type and a save method, as
            %   gamut.registerModelType describes) and the inputs it reads
            %   (parameters, arrays, labels, 'coordinates').  A vector its save
            %   returns comes back in load as a column; one saved as a row
            %   draws the warning gamut:rowVector.
            if nargin < 5, repr = ''; end
            numbers = model.save();
            rows = rowVectors(numbers, '');
            if ~isempty(rows)
                warning('gamut:rowVector', ['model %s: %s: a vector is stored without its orientation and ' ...
                    'comes back as a column, with which an expression such as (X - mu)./sd gives other ' ...
                    'numbers. Save it as a column, v(:), and give it its shape in load.'], ...
                    char(id), strjoin(rows, ', '));
            end
            gamut_mex('add_model', s.Handle, id, model.Type, gamut.internal.textCells(inputs), numbers, repr);
        end

        % --- reading -------------------------------------------------------

        function v = kind(s), v = s.info1('kind'); end
        function v = type(s), v = s.info1('type'); end
        function v = addons(s), v = gamut_mex('info', s.Handle, 'addons'); end
        function v = rowCount(s), v = str2double(s.info1('row_count')); end

        function d = describe(s, name)
            %DESCRIBE What one name is, or without a name the file itself, as
            %   a struct: the attributes that the file has, as text (kind, units,
            %   lower, writer, created, ...), and what describe says of a study
            %   of either format, such as at, mesh, bounds, relation and nPoints,
            %   [] where it does not apply. An attribute that the file does not
            %   have, such as vector, is no field: ask with isfield.
            if nargin < 2, name = ''; end
            try
                all = s.ask('study_describe', name);
                stored = ~any(strcmp(name, [s.names('meshes'); s.names('vectors')]));
            catch
                all = struct();        % coordinates or models/<id>, or nothing
                stored = true;
            end
            if ~stored                 % a mesh or a vector, which gamut/1 has no attributes of
                d = all;
                return
            end
            d = s.attributes(name);
            for f = reshape(fieldnames(all), 1, [])
                % An entry that was text stays text, and one of gamut/1 that is not
                % stored stays out, as programs ask for it with isfield.
                optional = any(strcmp(f{1}, {'units', 'role', 'dtype', 'length', 'vector', 'title', 'license', ...
                    'references', 'source'}));
                if ~isfield(d, f{1}) && ~(optional && isnumeric(all.(f{1})) && isempty(all.(f{1})))
                    d.(f{1}) = all.(f{1});
                end
            end
        end

        function r = related(s, name)
            %RELATED What describes the result NAME (spec section 6): r.std,
            %   its standard deviation's name or ''; r.quantiles, a
            %   containers.Map from q to name; r.derivatives, a containers.Map
            %   from what each is taken with respect to ('coordinates:x' for
            %   node position along x) to name; r.vector, the parts of its
            %   vector, itself among them.  Where a result has two standard
            %   deviations, or two of one quantile or derivative, r holds the
            %   last, with the warning gamut:related, which names both.
            [kinds, keys, names] = gamut_mex('related', s.Handle, name);
            r = struct('std', '', ...
                'quantiles', containers.Map('KeyType', 'double', 'ValueType', 'char'), ...
                'derivatives', containers.Map('KeyType', 'char', 'ValueType', 'char'), ...
                'vector', {{}});
            for i = 1:numel(kinds)
                switch kinds{i}
                    case 'std'
                        if ~isempty(r.std), oneOfTwo(name, 'std', r.std, names{i}); end
                        r.std = names{i};
                    case 'quantile'
                        q = str2double(keys{i});
                        if isKey(r.quantiles, q)
                            oneOfTwo(name, ['quantile ' keys{i}], r.quantiles(q), names{i});
                        end
                        r.quantiles(q) = names{i};
                    case 'derivative'
                        if isKey(r.derivatives, keys{i})
                            oneOfTwo(name, ['derivative by ' keys{i}], r.derivatives(keys{i}), names{i});
                        end
                        r.derivatives(keys{i}) = names{i};
                    case 'vector', r.vector{end + 1} = names{i};
                end
            end
        end

        function v = modelNumbers(s, id)
            %MODELNUMBERS A model's stored numbers (spec section 12) as a
            %   struct, as its save gave them, every vector as a column and
            %   the fields in alphabetical order; its type need not be
            %   registered.
            v = gamut_mex('model_numbers', s.Handle, id);
        end

        function v = getRowIds(s, rows)
            if nargin < 2, rows = ':'; end
            v = gamut_mex('read', s.Handle, 'row', s.pos(rows), ':', 4);
        end

        function v = getParameter(s, name, varargin)
            o = s.opts(varargin);
            code = 6;
            if strcmp(gamut.internal.field(s.attributes(name), 'dtype', ''), 'int64'), code = 4; end
            v = gamut_mex('read', s.Handle, name, s.pos(o.rows), ':', code);
        end

        function v = getArray(s, name, varargin)
            %GETARRAY An array's values, runs x length: 'rows' and 'values'
            %   select (1-based).
            p = inputParser;
            p.addParameter('rows', ':');
            p.addParameter('values', ':');
            p.parse(varargin{:});
            code = 6;
            if strcmp(gamut.internal.field(s.attributes(name), 'dtype', ''), 'int64'), code = 4; end
            v = gamut_mex('read', s.Handle, name, s.pos(p.Results.rows), s.pos(p.Results.values), code);
        end

        function v = outside(s, name, varargin)
            %OUTSIDE How far each row's value of the parameter NAME, or each
            %   value of the array NAME (runs x length), lies outside the
            %   bounds the file declares for it, in its units: 0 inside or on
            %   a bound, value - lower (negative) below, value - upper
            %   (positive) above, NaN where the value is missing.  One
            %   without bounds is refused.  'rows' selects (1-based).
            %   The answer of gamut.evaluate keeps the model's bounds, so this
            %   says which of its rows lie outside the range the model was
            %   fitted on, and how far.
            o = s.opts(varargin);
            v = gamut_mex('outside', s.Handle, name, s.pos(o.rows));
        end

        function v = getLabel(s, name, varargin)
            o = s.opts(varargin);
            v = gamut_mex('label_names', s.Handle, name, s.pos(o.rows));
        end

        function v = getScalar(s, name, varargin)
            o = s.opts(varargin);
            if strcmp(gamut.internal.field(s.attributes(name), 'dtype', ''), 'int64')
                given = gamut_mex('read', s.Handle, name, s.pos(o.rows), ':', 4);
                v = double(given);
                rounded = v >= 2^63 | int64(v) ~= given;
                if any(rounded(:))
                    error('gamut:E4', ['%s: an integer past 2^53 is not exact as a float64; ' ...
                        'read it with getParameter, getArray or getConstant'], name);
                end
                return
            end
            v = gamut_mex('read', s.Handle, name, s.pos(o.rows), ':', s.resultCode(name));
        end

        function v = getConstant(s, name)
            %GETCONSTANT A constant's value.  Any other name is refused.
            d = s.attributes(name);
            kind = gamut.internal.field(d, 'kind', '');
            if ~strcmp(kind, 'constant')
                getters = struct('parameter', 'getParameter', 'array', 'getArray', 'label', 'getLabel', ...
                    'scalar', 'getScalar', 'field', 'getField', 'mesh_label', 'getMeshLabel');
                hint = '';
                if isfield(getters, kind), hint = ['; read it with ' getters.(kind)]; end
                error('gamut:usage', '%s is not a constant%s', name, hint);
            end
            if strcmp(d.dtype, 'int64')
                v = gamut_mex('read', s.Handle, name, ':', ':', 4);
            else
                v = gamut_mex('read', s.Handle, name, ':', ':', 6);
            end
        end

        function v = getField(s, name, varargin)
            %GETFIELD A field: 'rows', 'nodes' or 'cells' select (1-based);
            %   rows x sites on a shared mesh, one row's values on a changing one.
            [o, given] = s.opts(varargin, {'nodes', 'cells'});
            if ismember('nodes', given) && ismember('cells', given)
                error('gamut:usage', 'give nodes or cells, not both');
            end
            sites = ':';
            if ismember('nodes', given), sites = o.nodes; end
            if ismember('cells', given), sites = o.cells; end
            if any(ismember({'nodes', 'cells'}, given))
                at = gamut.internal.field(s.attributes(name), 'location', '');
                key = given{find(ismember(given, {'nodes', 'cells'}), 1)};
                if any(strcmp(at, {'node', 'cell'})) && ~strcmp(key, [at 's'])
                    error('gamut:usage', '%s is a %s field: choose its sites with %ss, not %s', ...
                        name, at, at, key);
                end
            end
            if strcmp(s.MeshKind, 'changing') && (s.isall(o.rows) || numel(o.rows) ~= 1)
                error('gamut:usage', ['%s: a changing mesh is read one row at a time; ' ...
                    'reads across rows need a shared mesh'], name);
            end
            v = gamut_mex('read', s.Handle, name, s.pos(o.rows), s.pos(sites), s.resultCode(name));
            if strcmp(s.MeshKind, 'changing'), v = v(:); end
        end

        function v = getPoints(s, row)
            %GETPOINTS The points one run used, nodes x axes; a row is
            %   needed unless the geometry is fixed.
            if nargin < 2, row = ':'; end
            if isnumeric(row) && isempty(row)       % no row: no points
                v = zeros(0, str2double(gamut.internal.field(s.attributes('coordinates'), 'axes', '3')));
                return
            end
            if ~s.isall(row) && numel(row) ~= 1
                error('gamut:usage', 'row: one position, as the points are one run''s; got %d', numel(row));
            end
            if s.isall(row) && ~any(strcmp(s.Per, {'fixed', ''}))
                error('gamut:usage', 'this mesh''s geometry changes; give the row');
            end
            code = 6;
            if strcmp(gamut.internal.field(s.attributes('coordinates'), 'dtype', ''), 'float32'), code = 5; end
            v = gamut_mex('read', s.Handle, 'coordinates', s.pos(row), ':', code);
            if ~s.isall(row) && strcmp(s.MeshKind, 'shared')
                v = reshape(v(1, :, :), size(v, 2), size(v, 3));
            end
        end

        function [types, offsets, connectivity] = getCells(s, row)
            if nargin < 2, row = ':'; end
            types = gamut_mex('read', s.Handle, 'cells/types', s.pos(row), ':', 1);
            offsets = gamut_mex('read', s.Handle, 'cells/offsets', s.pos(row), ':', 4);
            connectivity = gamut_mex('read', s.Handle, 'cells/connectivity', s.pos(row), ':', 4);
        end

        function v = getMeshLabel(s, name, row)
            if nargin < 3, row = ':'; end
            % Read as integers, any other values would be cut to them.
            if ~strcmp(gamut.internal.field(s.attributes(name), 'kind', ''), 'mesh_label')
                error('gamut:usage', 'no mesh label "%s"', name);
            end
            v = gamut_mex('read', s.Handle, name, s.pos(row), ':', 4);
        end

        function v = categories(s, name)
            %CATEGORIES The category table of a label or mesh label, a cell
            %   array of names: code c names entry c + 1.
            t = gamut.internal.field(s.attributes(name), 'category', '');
            if isempty(t)
                error('gamut:usage', '%s has no category table; its codes are its values', name);
            end
            v = gamut_mex('table', s.Handle, t);
        end

        function t = table(s)
            %TABLE The run table as a MATLAB table: parameters, labels, scalars.
            %   Labels are categorical, which drops the spaces around a name
            %   and takes an empty one as undefined; getLabel gives them as
            %   stored.
            parameters = reshape(s.names('parameters'), 1, []);
            labels = reshape(s.names('labels'), 1, []);
            scalars = reshape(s.names('scalars'), 1, []);
            columns = [cellfun(@(n) s.getParameter(n), parameters, 'UniformOutput', false), ...
                cellfun(@(n) categorical(s.getLabel(n)), labels, 'UniformOutput', false), ...
                cellfun(@(n) s.getScalar(n), scalars, 'UniformOutput', false)];
            % At once: t.(name) = v replaces other columns for a name such as Variables.
            if isempty(columns), t = table(); return; end
            t = table(columns{:}, 'VariableNames', [parameters, labels, scalars]);
        end

        function rows = select(s, where)
            %SELECT The (1-based) rows `where` selects.
            rows = double(gamut_mex('select', s.Handle, where)) + 1;
        end
    end

    methods (Access = protected)
        function varargout = ask(s, command, varargin)
            [varargout{1:nargout}] = gamut_mex(command, s.Handle, s.Path, varargin{:});
        end

        function t = shown(s)
            if isempty(s.Handle)
                t = sprintf('gamut.Study %s, closed', s.Path);
            elseif s.Writing
                t = sprintf('gamut.Study %s, open to write', s.Path);
            else
                t = shown@gamut.internal.Reads(s);
            end
        end
    end

    methods (Hidden)
        function d = attributes(s, name)
            %ATTRIBUTES A concept's attributes as the file has them, a struct of
            %text; with '' the file's own.
            [k, v] = gamut_mex('describe', s.Handle, name);
            d = struct();
            for i = 1:numel(k)
                d.(k{i}) = v{i};
            end
        end

        function abandon(s, remove)
            %ABANDON Releases the file without finishing it; with remove
            %true, deletes a file this handle created.  For giving up after
            %an error.
            if ~isempty(s.Handle)
                h = s.Handle;
                s.Handle = [];
                s.More = [];
                gamut_mex('abandon', h, logical(remove));
            end
        end

        function d = declared(s)
            %DECLARED What a run gives: the names, the kind of each, and how many
            %extents its values have in one run. [] for a model file.
            d = [];
            if ~strcmp(s.kind(), 'data'), return; end
            d = struct('names', {{}}, 'kinds', {{}}, 'extents', [], 'whole', []);
            for kind = {'inputs', 'labels', 'mesh_labels', 'results', 'vectors'}
                for name = reshape(s.names(kind{1}), 1, [])
                    is = s.ask('study_describe', name{1});
                    d.names{end + 1} = name{1};
                    d.kinds{end + 1} = kind{1};
                    d.whole(end + 1) = strcmp(kind{1}, 'inputs') && strcmp(is.dtype, 'int64');
                    d.extents(end + 1) = any(strcmp(is.at, {'node', 'cell'})) + ...
                        ~isempty(gamut.internal.field(is, 'length', [])) + ~isempty(gamut.internal.field(is, 'components', []));
                end
            end
        end

        function yes = asNew(s, values)
            % Whether a run is given as to gamut.NewStudy without a mesh: with a field, a
            % vector or a reason among its values, or by names that are no fields.
            yes = false;
            if isempty(s.Declared), return; end
            if ~isstruct(values)
                yes = isa(values, 'containers.Map') || (isnumeric(values) && isempty(values));
                return
            end
            for name = reshape(fieldnames(values), 1, [])
                k = find(strcmp(name{1}, s.Declared.names), 1);
                if isempty(k) || any(strcmp(s.Declared.kinds{k}, {'inputs', 'labels'})), continue; end
                v = values.(name{1});
                yes = yes || s.Declared.extents(k) > 0 || ischar(v) || isstring(v);
            end
        end

        function id = addMore(s, values, mesh)
            % A run as gamut.NewStudy takes it.
            if isempty(s.Declared)
                if s.Writing
                    error('gamut:usage', ['this study was declared by its parts, so give fields, points and cells; one ' ...
                        'declared with inputs, results and meshes takes a mesh']);
                end
                error('gamut:usage', '%s is open to read; gamut.open(path, mode="a") opens it to add runs', s.Path);
            end
            [names, values] = gamut.internal.byName(values, 'values');
            on = struct('name', {}, 'mesh', {}, 'shapeId', {});
            if ~isempty(mesh), on = struct('name', '', 'mesh', gamut.internal.asMesh(mesh, ''), 'shapeId', []); end
            if isempty(s.More)
                s.More = gamut_mex('writer_add_to', s.Handle, s.Path, s.Declared.names, s.Declared.extents, ...
                    strcmp(s.Declared.kinds, 'mesh_labels'));
            end
            [id, remark] = gamut_mex('writer_run', s.More, names, values, on, []);
            gamut.internal.remark(s.Path, remark);
        end

        function v = info1(s, key)
            c = gamut_mex('info', s.Handle, key);
            if isempty(c), v = ''; else, v = c{1}; end
        end

        function code = resultCode(s, name)
            code = 6;
            if strcmp(gamut.internal.field(s.attributes(name), 'dtype', ''), 'float32'), code = 5; end
        end

        function [o, given] = opts(~, args, others)
            p = inputParser;
            p.addParameter('rows', ':');    % ':' every row; [] none, as select may return
            if nargin < 3, others = {}; end
            for k = 1:numel(others), p.addParameter(others{k}, ':'); end
            p.parse(args{:});
            o = p.Results;
            given = setdiff(p.Parameters, p.UsingDefaults);
        end

        function tf = isall(~, x)
            % ':' (as char or string) is every position.
            tf = (ischar(x) || isstring(x)) && isscalar(string(x)) && string(x) == ":";
        end

        function p = pos(~, x)
            % 1-based MATLAB positions to the core's 0-based ones: ':' is every
            % position and [] none.  Only whole-number positions; a logical
            % mask is find(mask).
            if ischar(x) || isstring(x)
                if ~(isscalar(string(x)) && string(x) == ":")
                    error('gamut:usage', 'positions are '':'' or numbers; select gives those a condition matches');
                end
                p = ':';
            elseif isempty(x)
                p = zeros(0, 1);
            else
                if islogical(x) || ~isnumeric(x) || any(x(:) ~= fix(x(:)))
                    error('gamut:usage', 'positions are whole numbers (for a mask, use find)');
                end
                p = double(x(:)) - 1;
            end
        end

        function n = runsIn(s, columns)
            % The runs in a struct of columns, by its first column with
            % values: the core refuses each of another length, an empty one
            % too.  An array counts only when every such column is one, as
            % one run's array is a row and so may a column of runs be.
            names = fieldnames(columns);
            isArray = ismember(names, s.Arrays);
            n = 0;
            for k = [find(~isArray); find(isArray)]'
                v = columns.(names{k});
                if isempty(v), continue; end
                if isArray(k) || (isnumeric(v) && ~isvector(v))
                    n = size(v, 1);
                else
                    n = numel(v);
                end
                return
            end
        end

        function stageCells(s, cells, labels)
            % As given: the gateway reads each integer class exactly, and a
            % double conversion would round int64 codes above 2^53.
            gamut.internal.oneStruct(labels, 'mesh labels');
            if ~isempty(cells)
                if ~iscell(cells) || numel(cells) ~= 3
                    error('gamut:usage', ['cells are {types, offsets, connectivity} as VTK gives them: a ' ...
                        'type per cell, where each cell starts with the total last, and node numbers from 0']);
                end
                gamut_mex('geometry_cells', s.Handle, cells{1}, cells{2}, cells{3});
            end
            if isstruct(labels)
                ln = fieldnames(labels);
                for k = 1:numel(ln)
                    gamut_mex('geometry_label', s.Handle, ln{k}, labels.(ln{k}));
                end
            end
        end

        function ids = commit(s, n, columns, fields, points, cells, meshLabels)
            if ~isempty(points) && ~iscell(points)
                error('gamut:usage', 'points are a cell array of one matrix, nodes x axes, per run, not a %s', class(points));
            end
            if ~isempty(points) && ~iscell(meshLabels) && holdsLabels(meshLabels)
                error('gamut:usage', 'meshLabels are a cell array of one struct per run');
            end
            h = s.Handle;
            gamut_mex('batch_begin', h, n);
            names = fieldnames(columns);
            groupNames = {};
            for k = 1:numel(names)
                v = columns.(names{k});
                if iscell(v) || isstring(v) || iscategorical(v)
                    v = gamut.internal.labelNames(v, names{k});
                    gamut_mex('batch_names', h, names{k}, v);
                    if strcmp(names{k}, s.Group), groupNames = v; end
                elseif islogical(v)
                    words = {'false', 'true'};
                    gamut_mex('batch_names', h, names{k}, words(double(v) + 1));
                elseif isnumeric(v) && ~isvector(v) && ~isempty(v)
                    % An array, runs x length: the gateway gives it rows first.
                    gamut_mex('batch_values', h, names{k}, v);
                else
                    gamut_mex('batch_values', h, names{k}, v(:));
                end
            end
            fn = fieldnames(fields);
            for k = 1:numel(fn)
                gamut_mex('batch_values', h, fn{k}, fields.(fn{k}));
            end
            if ~isempty(cells) || ~isempty(meshLabels)
                alone = false;
                for i = 1:n
                    noPoints = isempty(points) || (iscell(points) && i <= numel(points) && isempty(points{i}));
                    alone = alone || noPoints && ((iscell(cells) && i <= numel(cells) && ~isempty(cells{i})) || ...
                        (iscell(meshLabels) && i <= numel(meshLabels) && holdsLabels(meshLabels{i})) || ...
                        (~iscell(meshLabels) && holdsLabels(meshLabels)));
                end
                if alone
                    error('gamut:error', ['cells and mesh labels come with a run''s points; give the ' ...
                        'points too, or leave them out when the run uses the mesh the file has']);
                end
            end
            if ~isempty(points)
                onePerRun('cells', cells, n);
                if iscell(meshLabels), onePerRun('meshLabels', meshLabels, n); end
                if ~isempty(s.Group)
                    onePerRun('points', points, n);
                    for i = 1:numel(groupNames)
                        if isempty(points{i}), continue; end
                        gamut_mex('geometry_begin', h);
                        gamut_mex('geometry_points', h, points{i});
                        s.stageCells(cellAt(cells, i), labelsAt(meshLabels, i));
                        gamut_mex('batch_geometry_for_member', h, groupNames{i});
                    end
                else
                    for i = 1:numel(points)
                        gamut_mex('geometry_begin', h);
                        gamut_mex('geometry_points', h, points{i});
                        s.stageCells(cellAt(cells, i), labelsAt(meshLabels, i));
                        gamut_mex('batch_geometry_for_row', h);
                    end
                end
            end
            % The ids as int64, a row of n (1 x 0 for none): int64 arithmetic
            % is exact, where a double would round an id past 2^53.
            first = gamut_mex('batch_commit', h);
            ids = first + int64(0:n - 1);
        end
    end
end

function onePerRun(what, given, n)
% A list of another length pairs its geometries with the wrong runs.
if ~isempty(given) && numel(given) ~= n
    error('gamut:E5', ['%s: %d given for %d runs; give one per run (points may be [] for a ' ...
        'group member whose geometry is given already)'], what, numel(given), n);
end
end

function yes = holdsLabels(labels)
yes = isstruct(labels) && ~isempty(fieldnames(labels));
end

function oneOfTwo(name, what, first, last)
warning('gamut:related', '%s has two results that are its %s, %s and %s; related gives %s', ...
    char(name), what, first, last, last);
end

function names = rowVectors(numbers, prefix)
% The row vectors in a model's numbers, by name.
names = {};
if ~isstruct(numbers) || numel(numbers) ~= 1, return; end
f = fieldnames(numbers);
for k = 1:numel(f)
    v = numbers.(f{k});
    if isstruct(v)
        names = [names, rowVectors(v, [prefix f{k} '.'])]; %#ok<AGROW>
    elseif (isnumeric(v) || islogical(v)) && isrow(v) && numel(v) > 1
        names{end + 1} = [prefix f{k}]; %#ok<AGROW>
    end
end
end

function c = cellAt(cells, i)
if isempty(cells), c = {}; else, c = cells{i}; end
end

function l = labelsAt(labels, i)
if isempty(labels) || ~iscell(labels), l = struct(); else, l = labels{i}; end
end
