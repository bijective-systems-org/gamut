classdef Mesh
    %MESH Points, the cells that join them, and values on either.
    %   m = gamut.Mesh(points)
    %   m = gamut.Mesh(points, cells)
    %   m = gamut.Mesh(points, cells, pointData=struct(...), cellData=struct(...), ...
    %       pointIds=ids, cellIds=ids)
    %
    %   points has a row for each point and 1 to 3 coordinates. cells is
    %   {celltypes, cellOffsets, cellConnectivity}: a VTK type per cell, where
    %   each cell starts in the connectivity and last where the last one ends,
    %   and the points of the cells one after the other, all as positions from 1.
    %   Two triangles are {[5 5], [1 4 7], [1 2 3 2 4 3]}. (setMesh of the older
    %   calls takes them from 0.)
    %
    %   pointData and cellData are structs with an array for each name, a value
    %   per point or cell first: wing.cellData.pressure. A vector has a column
    %   per direction. The values of a mesh label are text or whole numbers.
    %   pointIds and cellIds are your own numbers for them, counted from 0 unless
    %   given, or []. A mesh from a study also has the units of its points, its name
    %   there, and the shapeId of the stored shape it is, [] where it has none. Where
    %   units are set, a study takes the mesh only if they are those it declares, so
    %   change them with the points: m.points = m.points / 1000; m.units = 'm'.
    %   A mesh from a study also has the frame that its points are in, and coordinates,
    %   the names of theirs in that frame, where the study says so. A study that
    %   declares another frame refuses the mesh, and the vectors that were read
    %   with it until other numbers take their place.
    %
    %   The cells index the points, so a mesh of triangles is drawn by
    %       patch(Faces=reshape(m.cellConnectivity, 3, []).', Vertices=m.points, ...
    %           FaceVertexCData=m.cellData.pressure, FaceColor="flat")

    properties
        points = zeros(0, 3)
        celltypes = zeros(0, 1, 'uint8')
        cellOffsets = int64(1)
        cellConnectivity = zeros(0, 1, 'int64')
        pointData = struct()
        cellData = struct()
        units = ''
        name = ''
        shapeId = []
        frame = ''
        coordinates = {}
    end
    properties (Dependent)
        pointIds
        cellIds
    end
    properties (Dependent, SetAccess = private)
        nPoints
        nCells
    end
    properties (Hidden, SetAccess = private)
        OwnPointIds = []   % [] where they are counted
        OwnCellIds = []
    end
    properties (Hidden, SetAccess = {?gamut.internal.Reads})
        % The frame and the directions of what is along any in the study it came from,
        % by name.
        From = struct('name', {}, 'frame', {}, 'directions', {})
    end

    methods
        function m = Mesh(points, cells, varargin)
            if nargin == 0, return; end     % an element of an array to fill
            if nargin < 2 || (isnumeric(cells) && isempty(cells)), cells = {[], 1, []}; end
            o = gamut.internal.options(varargin, {'pointData', 'cellData', 'pointIds', 'cellIds'}, 'gamut.Mesh');
            if ~isnumeric(points) || ~isreal(points) || ~ismatrix(points) || size(points, 2) < 1 || size(points, 2) > 3
                error('gamut:usage', 'points are a matrix of real numbers, points x 1 to 3 coordinates');
            end
            if ~isfloat(points), points = exactly(points); end
            m.points = full(points);
            if ~iscell(cells) || numel(cells) ~= 3
                error('gamut:usage', ['cells are {celltypes, cellOffsets, cellConnectivity}: a VTK type per cell; ' ...
                    'where each cell starts, with the end of the last; and the points of the cells, from 1']);
            end
            types = whole(cells{1}, 'cell types');
            if any(types < 0 | types > 255), error('gamut:usage', 'a cell type is a VTK type from 0 to 255'); end
            m.celltypes = uint8(types);
            m.cellOffsets = whole(cells{2}, 'cellOffsets');
            m.cellConnectivity = whole(cells{3}, 'cellConnectivity');
            if isfield(o, 'pointIds'), m.pointIds = o.pointIds; end
            if isfield(o, 'cellIds'), m.cellIds = o.cellIds; end
            for data = {'pointData', 'cellData'}
                if ~isfield(o, data{1}), continue; end
                if ~isstruct(o.(data{1}))
                    error('gamut:usage', '%s is a struct with an array for each name, not a %s', data{1}, class(o.(data{1})));
                end
                gamut.internal.oneStruct(o.(data{1}), data{1});
                m.(data{1}) = o.(data{1});
            end
        end

        function v = get.pointIds(m), v = ids(m.OwnPointIds, m.nPoints); end
        function v = get.cellIds(m), v = ids(m.OwnCellIds, m.nCells); end
        function m = set.pointIds(m, v), m.OwnPointIds = own(v, 'pointIds', m.nPoints); end
        function m = set.cellIds(m, v), m.OwnCellIds = own(v, 'cellIds', m.nCells); end
        function m = set.pointData(m, v), m = m.forget(m.pointData, v); m.pointData = v; end %#ok<MCSUP>
        function m = set.cellData(m, v), m = m.forget(m.cellData, v); m.cellData = v; end %#ok<MCSUP>
        function n = get.nPoints(m), n = size(m.points, 1); end
        function n = get.nCells(m), n = numel(m.celltypes); end

        function disp(m)
            %DISP Its sizes and the names of what is on it.
            if ~isscalar(m), builtin('disp', m); return; end
            called = ''; in = '';
            if ~isempty(m.name), called = [' ''' char(m.name) '''']; end
            if ~isempty(m.units), in = [' in ' char(m.units)]; end
            if ~isempty(m.frame), in = [in ', ' strjoin(cellstr(m.coordinates), ', ') ' of ' char(m.frame)]; end
            fprintf('Mesh%s\n  points      %d, %d coordinates each%s\n  cells       %d\n  point data  %s\n  cell data   %s\n', ...
                called, m.nPoints, size(m.points, 2), in, m.nCells, listed(m.pointData), listed(m.cellData));
        end
    end

    methods (Access = private)
        function m = forget(m, old, new)
            % Of an array that is put in the place of one from a study, nothing is known.
            for k = numel(m.From):-1:1
                name = m.From(k).name;
                if isfield(old, name) && ~(isfield(new, name) && isequaln(new.(name), old.(name))), m.From(k) = []; end
            end
        end
    end
end

function v = whole(v, what)
% Whole numbers of any class as an int64 column.
if ~isnumeric(v) || ~isreal(v) || ~(isvector(v) || isempty(v)) || any(v ~= fix(v)) || any(~isfinite(v))
    error('gamut:usage', '%s are a vector of whole numbers', what);
end
given = v;
v = reshape(int64(full(v)), [], 1);
if any(v == intmax('int64')) && ~isa(given, 'int64')      % int64() saturates
    error('gamut:usage', '%s are out of int64''s range', what);
end
end

function v = ids(v, n)
if isempty(v), v = int64(0:n - 1).'; end
end

function v = own(v, what, n)
% [] counts them.
if isnumeric(v) && isempty(v), v = []; return; end
v = whole(v, what);
if numel(v) ~= n, error('gamut:usage', '%s: %d given for %d', what, numel(v), n); end
end

function v = exactly(given)
v = double(given);
if any(abs(v(:)) > flintmax), error('gamut:usage', 'points: a whole number past 2^53 is not exact as a double'); end
end

function t = listed(data)
t = strjoin(fieldnames(data), ', ');
if isempty(t), t = 'none'; end
end
