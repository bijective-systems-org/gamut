classdef (Abstract) Columns < handle
    %COLUMNS The calls that write a study a column at a time: what
    %   gamut.NewStudy and gamutexchange.Study share.

    methods (Abstract, Access = protected)
        % A function that runs a command on what writes the columns, the number
        % of rows, and what is to be kept until the column is written.
        [run, rows, held] = columns(s)
    end

    methods
        function addMesh(s, name, mesh, varargin)
            %ADDMESH Adds a mesh to a study written by column.
            %
            %       study.addMesh("wing", wing, units="m")
            %       study.addMesh("wing", {first, second, third}, units="m", varies="points")
            %
            %   mesh is one gamut.Mesh, the same in every row. With varies,
            %   "points" or "mesh", it is one for each row in order, as an array
            %   or a cell array, or a function that gives the mesh of row k when
            %   it is called with k, for meshes larger than memory. With
            %   shapeOfRow, which says which shape each row has as a position from
            %   1, it is one for each shape. Where it varies as "mesh", the reason
            %   in place of one, such as "failed", says why there is none; give
            %   them in a cell array. shapeIds are your numbers for the shapes. Or
            %   group names a label of the rows, of the role "group", and there is
            %   one shape for each of its categories, in their order.
            %
            %   Meshes that differ in their cells are stored one after the
            %   other, and their sizes must be known first: counts is
            %   {nPoints, nCells, nCorners}, the numbers of points, the numbers of
            %   cells and the length of all their connectivity together. Without
            %   it they are all held in memory to be counted.
            %
            %   positions is for a shape that a model predicts or that was
            %   measured with an uncertainty: it names the vector that holds the
            %   points of each row, which is then added as a quantity on this
            %   mesh. mesh gives the cells, and its own points are a shape to
            %   compare with, unless reference=false.
            %
            %   frame names the frame that the points are in, and coordinates which
            %   of its coordinates they have, as in gamut.create.
            %
            %   longName and description say what it is, for people.
            [run, rows, held] = s.columns(); %#ok<ASGLU>
            what = char(name);
            o = gamut.internal.options(varargin, {'units', 'varies', 'shapeIds', 'shapeOfRow', 'group', ...
                'positions', 'reference', 'counts', 'frame', 'coordinates', 'longName', 'description'}, 'addMesh');
            [ids, o] = taken(o, 'shapeIds');
            [ofRow, o] = taken(o, 'shapeOfRow');
            [counts, o] = taken(o, 'counts');
            varies = char(gamut.internal.field(o, 'varies', ''));
            if ~isempty(counts) && ~(strcmp(varies, 'mesh') && iscell(counts) && numel(counts) == 3)
                error('gamut:usage', ['%s: counts is {nPoints, nCells, nCorners}, and goes with varies="mesh", ' ...
                    'whose shapes have sizes of their own'], what);
            end
            if isempty(varies)
                if ~isscalar(mesh) || ~isa(mesh, 'gamut.Mesh')
                    error('gamut:usage', '%s: give one gamut.Mesh, or say with varies what differs from row to row', what);
                end
            elseif isa(mesh, 'function_handle')
                n = howMany(what, rows, ids, ofRow, counts, o);
                if strcmp(varies, 'mesh') && isempty(counts), mesh = arrayfun(mesh, 1:n, 'UniformOutput', false); end
            end
            if isa(mesh, 'gamut.Mesh'), mesh = num2cell(mesh); end
            if iscell(mesh)
                n = numel(mesh);
                shapes = mesh;
                if strcmp(varies, 'mesh') && isempty(counts)
                    cellfun(@(m) gamut.internal.asMesh(m, what), shapes, 'UniformOutput', false);   % each is one
                    count = @(of) cellfun(@(m) sizeOf(m, of), shapes);
                    counts = {count(@(m) m.nPoints), count(@(m) m.nCells), sum(count(@(m) numel(m.cellConnectivity)))};
                end
                mesh = @(k) shapes{k};
            elseif ~isa(mesh, 'function_handle')
                error('gamut:usage', ['%s: it varies, so give a gamut.Mesh for each row, as an array, a cell array or a ' ...
                    'function of the row'], what);
            end
            if isempty(counts), counts = {[], [], 0}; end
            width = 3;
            left = {};
            ready = {};       % up to the first mesh that is there, which says how many coordinates a point has
            while numel(ready) < n && (isempty(ready) || ~isstruct(ready{end}))
                ready{end + 1} = gamut.internal.asMesh(mesh(numel(ready) + 1), what); %#ok<AGROW>
            end
            if ~isempty(ready) && isstruct(ready{end})
                width = size(ready{end}.points, 2);
                left = [fieldnames(ready{end}.pointData); fieldnames(ready{end}.cellData)];
            end
            run('writer_begin_mesh', name, o, width, n, ids, ofRow, counts{:});
            undo = onCleanup(@() run('writer_drop'));    % nothing, once it is ended
            for k = 1:n
                if k <= numel(ready)
                    m = ready{k};
                    ready{k} = [];
                else
                    m = gamut.internal.asMesh(mesh(k), what);
                end
                run('writer_shape', m);
            end
            run('writer_end');
            if ~isempty(left)
                gamut.internal.remark(what, ['addMesh stores the mesh and not the arrays on it, which are ' ...
                    strjoin(left, ', ') '. Add those that you need with addQuantity or addLabel']);
            end
        end

        function addFrame(s, name, varargin)
            %ADDFRAME Adds a frame to a study written by column, by the words of
            %   frames in gamut.create.
            %
            %       study.addFrame("body", "x aft, y to starboard, z up")
            %       study.addFrame("wind", parent="body", origin="same", ...
            %           axes=struct('x', "drag_direction", 'z', "lift_direction"))
            %
            %   It comes after its parent, and before the meshes and quantities
            %   that name it. The vectors that hold its origin and its axes can
            %   follow, with addQuantity, and are needed when the study is closed.
            %   Numbers for an origin have units: origin={[6 0 0.5], "m"}.
            [run, ~, held] = s.columns(); %#ok<ASGLU>
            if mod(numel(varargin), 2) == 1, varargin = [{'description'}, varargin]; end
            o = gamut.internal.options(varargin, {'description', 'parent', 'origin', 'axes', 'cylindricalAxis', 'longName'}, 'addFrame');
            run('writer_declare', 'frame', name, o);
        end

        function addQuantity(s, name, units, values, varargin)
            %ADDQUANTITY Adds a quantity for all rows to a study written by
            %   column.
            %
            %       study.addQuantity("angle", "degree", [1 2 3], role="condition")
            %       study.addQuantity("pressure", "Pa", p, mesh="wing", at="cell", role="result")
            %       study.addQuantity("pressure", "Pa", @(k) solve(k), mesh="wing", at="cell")
            %
            %   values is one array: a value per row; or rows x nodes, or rows x
            %   cells with at="cell", of mesh; then its axes, which gamut.create
            %   declares; and for a vector, such as vector=["x" "y" "z"], one column
            %   per direction. Or it is in parts, for one larger than memory: a
            %   function that gives the values of row k when it is called with k,
            %   or a cell array of one array per row. A part is the array of one
            %   row, without the dimension of the rows, and in a cell array it can
            %   also be several whole rows. Where each row has a mesh of its own,
            %   give the values in parts.
            %
            %   role is "result", or for an input "design", "condition" or "time";
            %   without it the study does not say which it is. dtype is "double"
            %   (or "float64"), "single" ("float32") or "int64"; without it numbers
            %   are stored as double, whole ones too, or as single where all of
            %   them are given so.
            %
            %   A missing value is NaN. reasons says why, for each in a string
            %   array of the same size, "" where there is a value: "not observed",
            %   "failed", "withheld", "unspecified" or "not applicable", or the
            %   uint8 codes of gamutexchange; or it is one of these words, which
            %   all the values that are NaN have. A part can be the cell {values,
            %   reasons}. A NaN without a reason is stored as "unspecified", and
            %   the warning gamut:remark says how many there are.
            %
            %   lower and upper are the bounds of an input, and runGroup the group
            %   label of a time. frame, component and referenceValues, a struct such
            %   as struct('area', "sref"), are those of gamut.create. of says what it
            %   describes, with statistic "std" or "quantile", q and method, or
            %   withRespectTo an input. longName and description say what it is,
            %   for people.
            [run, rows, held] = s.columns(); %#ok<ASGLU>
            what = char(name);
            o = gamut.internal.options(varargin, {'role', 'mesh', 'at', 'axes', 'dtype', 'reasons', 'lower', 'upper', ...
                'vector', 'frame', 'component', 'referenceValues', 'of', 'statistic', 'q', 'method', 'withRespectTo', ...
                'runGroup', 'longName', 'description'}, ...
                'addQuantity');
            [reasons, o] = taken(o, 'reasons');
            every = isOneWord(reasons);                  % for all that are NaN, in parts too
            o.units = units;
            whole = ~iscell(values) && ~isa(values, 'function_handle');
            if whole
                n = 1;
                if every, next = @(k) values; else, next = @(k) {values, reasons}; end
            elseif ~isempty(reasons) && ~every
                error('gamut:usage', '%s: give the reasons of parts with each part, as {values, reasons}', what);
            elseif iscell(values)
                n = numel(values);
                next = @(k) values{k};
            else
                n = rows;
                next = values;
            end
            % The type is that of the values, so the first are asked for before the
            % declaration is checked, but not where dtype says it.
            part = {[], []};
            asked = ~isempty(gamut.internal.field(o, 'dtype', []));
            if n > 0 && ~asked, part = pair(next(1), what); end
            run('writer_begin_quantity', name, o, part{1}(1:0));
            undo = onCleanup(@() run('writer_drop'));    % nothing, once it is ended
            if every, run('writer_reason', name, reasons); end
            for k = 1:n
                if k > 1 || asked, part = pair(next(k), what); end
                run('writer_part', name, part{:}, whole);
            end
            run('writer_end');
        end

        function addLabel(s, name, values, varargin)
            %ADDLABEL Adds a label to a study written by column: a category for
            %   each row, as text (a string array, a cell array of text,
            %   categorical or logical); or with mesh and at, "node" or "cell",
            %   one for each node or cell of a mesh, as text or as whole numbers.
            %
            %       study.addLabel("case", ["a" "a" "b"], role="group")
            %       study.addLabel("patch", [4 5], mesh="wing", at="cell")
            %
            %   role of a label of the rows is "categorical" unless given, or
            %   "group", "split" or "status"; categories lists those that come
            %   first, and others follow as they appear. One that gamut.create
            %   declared in labels needs only its values. longName and description
            %   say what it is, for people.
            [run, ~, held] = s.columns(); %#ok<ASGLU>
            o = gamut.internal.options(varargin, {'role', 'categories', 'mesh', 'at', 'longName', 'description'}, 'addLabel');
            run('writer_label', name, o, values);
        end
    end
end

function [v, o] = taken(o, name)
% A setting that is no word of the declaration, [] where it is not given.
v = gamut.internal.field(o, name, []);
if isfield(o, name), o = rmfield(o, name); end
end

function n = sizeOf(m, of)
% A size of a mesh, 0 for the reason why there is none.
if isa(m, 'gamut.Mesh'), n = of(m); else, n = 0; end
end

function n = howMany(what, rows, ids, ofRow, counts, o)
% The shapes that a function is asked for.
if ~isempty(counts)
    n = numel(counts{1});
elseif ~isempty(gamut.internal.field(o, 'group', []))
    error('gamut:usage', '%s: give the meshes of a group as a cell array, one for each category', what);
elseif ~isempty(ids)
    n = numel(ids);
elseif ~isempty(ofRow)
    n = double(max(ofRow(:)));
else
    n = rows;
end
end

function part = pair(given, what)
% Values and the codes of their reasons, [] for none.
part = {given, []};
if ~iscell(given), return; end
if numel(given) ~= 2, error('gamut:usage', '%s: a part is an array, or {values, reasons}', what); end
part = reshape(given, 1, 2);
if isnumeric(part{2})
    if ~isempty(part{2}) || isa(part{2}, 'uint8'), return; end
    part{2} = [];
    return
end
codes = gamut.internal.reasonCodes(part{2}, what);
if isOneWord(part{2})             % for all that are NaN
    part{2} = codes * uint8(isnan(part{1}));
    return
end
if ~isequal(size(codes), size(part{1}))
    error('gamut:usage', '%s: reasons are %s and the values %s; give one for each value', what, ...
        join(string(size(codes)), ' x '), join(string(size(part{1})), ' x '));
end
part{2} = codes;
end

function yes = isOneWord(why)
yes = ischar(why) || isstring(why) && isscalar(why);
end
