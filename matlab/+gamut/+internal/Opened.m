classdef (Abstract) Opened < gamut.internal.Reads
    %OPENED What gamut.open gives, for either format: the calls that read,
    %   and what the study holds.

    properties (Dependent, SetAccess = private)
        format   % 'gamut/1' or 'gamut/2'
        nRows    % the number of rows: runs, or saved steps of transient runs
        rowIds   % the producer's number for each row, an int64 column
        notes    % the free public notes, a containers.Map: study.notes('solver')
    end

    methods
        function v = get.format(s), v = s.ask('study_format'); end
        function v = get.nRows(s), v = s.ask('study_rows'); end
        function v = get.rowIds(s), v = s.ask('study_row_ids'); end
        function v = get.notes(s)
            [names, values] = s.ask('study_notes');
            v = containers.Map('KeyType', 'char', 'ValueType', 'any');
            for k = 1:numel(names), v(names{k}) = values{k}; end
        end

        function v = names(s, kind)
            %NAMES The names of one kind, a cell column: 'inputs', 'results',
            %   'other' (quantities whose producer said neither), 'labels',
            %   'constants', 'meshes', 'mesh_labels', 'axes', 'vectors'
            %   (quantities that are the components of one), 'correspondences' or
            %   'frames'. In a gamut/2 model or prediction, the operations
            %   identify inputs even when a field has no role or a label
            %   is categorical. A gamut/1 study also takes 'parameters', 'arrays', 'scalars',
            %   'node_fields', 'cell_fields', 'node_labels', 'cell_labels',
            %   'tables' and 'models', each by alphabet. The 'inputs' of a gamut/1
            %   model come in the order in which it reads them, and of a file
            %   with several models in that of the first.
            v = s.ask('study_names', kind);
        end

        function d = describe(s, name)
            %DESCRIBE What one name is, or without a name the file itself, as
            %   a struct. What does not apply is [].
            %
            %   For a revision, ancestorRowCounts gives the number of leading
            %   rows inherited from each version in ancestorVersionIds.
            %
            %   A quantity or label has units; at, 'row', 'node' or 'cell', []
            %   for a constant; mesh; role, of an input or a label, or
            %   'result'; dtype; bounds, [lower upper]; axes; categories;
            %   withoutRows, the categories of a gamut/2 group used by no row;
            %   relation, a struct that says what it is the standard deviation,
            %   quantile or derivative of; vector and component; frame, whose
            %   direction the component is; referenceValues, a struct of the names
            %   of what it was made with, by the producer's words; runGroup;
            %   longName and description. A vector has components, and directions,
            %   those of its columns. A mesh has
            %   units; dimensions; varies, [] where it is the same in every row,
            %   'points' or 'mesh'; nShapes, nPoints and nCells; and positions,
            %   the vector whose components are its points, if any; and frame and
            %   coordinates, which of the coordinates of that frame they are. A
            %   frame has parent, origin, axes, a struct of x, y and z, and
            %   cylindricalAxis: the names of the vectors that hold its origin and
            %   its axes, or 'same' for that of the parent. Lists of names are cell
            %   columns.
            if nargin < 2, name = ''; end
            d = s.ask('study_describe', name);
        end
    end
end
