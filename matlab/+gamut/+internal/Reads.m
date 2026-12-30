classdef (Abstract) Reads < handle
    %READS The calls that read a study of either format: what gamut.Study,
    %   gamut.OpenStudy and gamutexchange.Study share.

    methods (Abstract, Access = protected)
        varargout = ask(s, command, varargin)   % runs a command on the study
    end

    methods
        function v = values(s, name, varargin)
            %VALUES The values of a quantity, label, axis or mesh label, as
            %   stored.
            %
            %       study.values("pressure")                      % every row
            %       study.values("pressure", rows=2)              % the second row
            %       study.values("pressure", rows=1:3, cells=[4 9])
            %       study.values("pressure", rowIds=101)
            %
            %   One value per row, or per row and node or cell of its mesh; then
            %   its own axes; and for a vector one column per direction: rows x
            %   nodes x directions. A single row, node or cell has no dimension,
            %   so a field in one row is a column with a value per node or cell,
            %   as in the data of a gamut.Mesh. Rows that a mask, ':' or a list
            %   of several choose keep their dimension.
            %
            %   rows are positions from 1 and rowIds the producer's numbers;
            %   nodes or cells choose a part of a field. Each is a position, a
            %   vector or range of them, ':' for all, [] for none, or a logical
            %   mask with an element for each (not of rowIds). Where each row
            %   has a mesh of its own, read one row at a time.
            %
            %   Numbers are double, single or int64, as stored. A label gives
            %   its categories as a string array. A missing value is NaN, and
            %   reasons says why.
            v = s.ask('study_values', name, part(varargin, 'values'));
        end

        function [v, codes] = reasons(s, name, varargin)
            %REASONS Why values are missing, a string array of the size that
            %   values gives and with its settings: "" where one is there, or
            %   "not observed", "failed", "withheld", "unspecified" or "not
            %   applicable". gamut/1 stores no reason, so there it is
            %   "unspecified". For a changing mesh, give its name for one
            %   reason per row. For positions stored as fields, give the
            %   position vector's name for one reason per coordinate.
            %   codes are the same as the uint8 codes of
            %   gamutexchange, 0 where a value is there.
            [v, codes] = s.ask('study_reasons', name, part(varargin, 'reasons'));
        end

        function m = mesh(s, varargin)
            %MESH The mesh of one row, a gamut.Mesh, with the values on it in
            %   pointData and cellData.
            %
            %       wing = study.mesh("wing", row=2);
            %       wing.points, wing.cellData.pressure
            %       study.mesh(row=2)            % where the study has one mesh
            %
            %   row is a position from 1 and rowId the producer's number. A mesh
            %   that is the same in every row needs neither, and then has no
            %   data. shapeId gives a stored shape alone. reference=true gives
            %   the shape that a mesh with predicted or measured points is
            %   compared with. data=false reads the points and cells alone. An
            %   array called p-mean, which MATLAB cannot spell, is
            %   wing.pointData.('p-mean').
            known = {'row', 'rowId', 'shapeId', 'reference', 'data'};
            name = '';
            if mod(numel(varargin), 2) == 1
                name = varargin{1};
                varargin(1) = [];
            end
            g = s.ask('study_mesh', name, gamut.internal.options(varargin, known, 'mesh'));
            m = gamut.Mesh(g.points, {g.celltypes, g.cellOffsets, g.cellConnectivity}, 'pointData', g.pointData, ...
                'cellData', g.cellData, 'pointIds', g.pointIds, 'cellIds', g.cellIds);
            m.name = g.name;
            m.units = g.units;
            m.shapeId = g.shapeId;
            m.frame = g.frame;
            if ~isempty(g.coordinates), m.coordinates = g.coordinates; end
            m.From = g.from;
        end

        function disp(s)
            %DISP What the study holds, in a few lines.
            if ~isscalar(s) || ~isvalid(s)
                builtin('disp', s);
            else
                fprintf('%s\n', s.shown());
            end
        end
    end

    methods (Access = protected)
        function t = shown(s), t = s.ask('study_summary'); end
    end
end

function o = part(given, call)
o = gamut.internal.options(given, {'rows', 'rowIds', 'nodes', 'cells'}, call);
end
