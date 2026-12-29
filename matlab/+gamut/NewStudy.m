classdef NewStudy < gamut.internal.Columns
    %NEWSTUDY A study being written, of either format, from gamut.create.
    %   Give the runs one at a time with addRun; or, where gamut.create was told
    %   the rows, give the columns with addMesh, addQuantity, addLabel and addFrame. Then
    %   close it, which finishes the file.
    %
    %   gamut/1 has each run in its file at once, and keeps those it has when the
    %   study is cleared without close, as when an error ends the function that
    %   writes it. gamut/2 holds the runs in memory until close, and writes no
    %   file without it: clearing the study then draws the warning
    %   gamut:notWritten.

    properties (SetAccess = private)
        Path
        format   % 'gamut/1' or 'gamut/2'
    end
    properties (Access = private, Transient)
        Handle = []
        ByColumn = false
        Rows = []     % how many, of a study written by column
        Runs = 0
        Refused = false   % by close, whose caller was told why there is no file
    end

    methods
        function s = NewStudy(handle, path, format, rows)
            % rows is how many a study written by column has, [] for one written
            % run by run.
            if nargin ~= 4 || ~isa(handle, 'uint64')
                error('gamut:usage', 'gamut.create(path, ...) makes a new study');
            end
            s.Handle = handle;
            s.Path = char(path);
            s.format = char(format);
            s.ByColumn = ~isempty(rows);
            s.Rows = rows;
        end

        function id = addRun(s, values, varargin)
            %ADDRUN Adds one run and returns its row ID, int64.
            %
            %       study.addRun(struct('angle', 2, 'cl', 0.22), mesh=wing)
            %       study.addRun(struct('angle', 3, 'cl', 'failed'), mesh=wing)
            %
            %   values gives every input, result and label by name, in the
            %   units declared: a number; an array for a result on a mesh, a value
            %   per node or cell first, or for one with axes; and for a label its
            %   category as text, true or false. For a result that the run does not
            %   have, give NaN; or in gamut/2 the reason, "not observed", "failed",
            %   "withheld", "unspecified", or "not applicable" where the run has
            %   nothing that could have a value. A vector can be a row or a column.
            %
            %       study.addRun(struct('cp', [0.1 NaN 0.3]), reasons=struct('cp', 'failed'))
            %
            %   A field can miss some of its values, which are then NaN. In gamut/2
            %   reasons is a struct that says why, by name: a string array of these
            %   words in the size of the values, "" where there is one; or one word
            %   for all that are NaN. A NaN without a reason is stored as
            %   "unspecified", and close says how many there are of each result, as
            %   the warning gamut:remark.
            %
            %   mesh is the mesh of the run, a gamut.Mesh, or meshes is a struct
            %   that gives each by name where the study has several. A declared
            %   result that is an array on it is taken from there; other arrays
            %   are left out, with a warning the first time. A mesh that is the
            %   same in every run is needed once. Where the mesh says the units of
            %   its points, they must be those declared. Where every run has a mesh
            %   of its own in gamut/2, a run without one says why in its place, as
            %   mesh="failed", and leaves out the results on it.
            %
            %   In gamut/2, rowId numbers the run, 0, 1, 2 and so on unless given,
            %   and shapeId names the shape that several runs have, so that it is
            %   stored once: a number, or a struct with one for each mesh name.
            %
            %   A run that is refused leaves nothing behind.
            if nargin < 2, values = []; end
            o = gamut.internal.options(varargin, {'mesh', 'meshes', 'reasons', 'rowId', 'shapeId'}, 'addRun');
            if s.ByColumn
                error('gamut:usage', 'this study is written by column; use addQuantity, or create it without nRows and rowIds');
            end
            [names, values] = gamut.internal.byName(values, 'values');
            given = @(name) gamut.internal.field(o, name, []);
            [missing, why] = gamut.internal.byName(given('reasons'), 'reasons');
            for k = find(cellfun(@(w) iscell(w) || isstring(w) && ~isscalar(w), why))'
                why{k} = gamut.internal.reasonCodes(why{k}, missing{k});
            end
            if ~isempty(given('mesh')) && ~isempty(given('meshes'))
                error('gamut:usage', 'give mesh, or meshes by name, not both');
            elseif ~isempty(given('mesh'))
                called = {''};
                meshes = {given('mesh')};
            else
                [called, meshes] = gamut.internal.byName(given('meshes'), 'meshes');
            end
            shapes = cell(size(meshes));
            id = given('shapeId');
            if isstruct(id) || isa(id, 'containers.Map')
                [of, ids] = gamut.internal.byName(id, 'shapeId');
                [found, at] = ismember(of, called);
                if ~all(found)
                    error('gamut:usage', 'shapeId names %s, which is not among the meshes of the run', of{find(~found, 1)});
                end
                shapes(at) = ids;
            elseif ~isempty(id)
                if ~isscalar(meshes)
                    error('gamut:usage', ['a shapeId goes with a mesh of the run; with several, give a struct with one ' ...
                        'for each mesh name']);
                end
                shapes = {id};
            end
            on = struct('name', called, 'mesh', [], 'shapeId', shapes);
            for k = 1:numel(meshes)
                on(k).mesh = gamut.internal.asMesh(meshes{k}, called{k});
            end
            [id, remark] = gamut_mex('writer_run', s.open(), names, values, on, given('rowId'), missing, why);
            s.Runs = s.Runs + 1;
            gamut.internal.remark(s.Path, remark);
        end

        function setNote(s, key, value)
            %SETNOTE A free public note: text, an integer or a double, kept in
            %   its class.
            gamut_mex('writer_note', s.open(), key, value);
        end

        function close(s, path)
            %CLOSE Finishes the file. A refusal keeps what was added, so that
            %   it can be put right and closed again; a gamut/2 study also with
            %   close(path), at another path, as when the first was taken
            %   meanwhile.
            if isempty(s.Handle) && nargin < 2, return; end
            if nargin > 1
                gamut_mex('writer_move', s.open(), path);
                s.Path = char(path);
            end
            try
                remark = gamut_mex('writer_close', s.Handle);
            catch err
                s.Refused = true;
                rethrow(err);
            end
            s.Handle = [];
            gamut.internal.remark(s.Path, remark);
        end

        function delete(s)
            if isempty(s.Handle), return; end
            gamut_mex('writer_stop', s.Handle);
            s.Handle = [];
            if strcmp(s.format, 'gamut/1') || s.Refused, return; end
            if s.ByColumn
                warning('gamut:notWritten', '%s was not written: its study was never closed', s.Path);
            elseif s.Runs > 0
                warning('gamut:notWritten', ['%s was not written: its study was never closed, and the %d run(s) added ' ...
                    'so far are lost. gamut/2 writes them at close; gamut/1 has each on the disk at once'], s.Path, s.Runs);
            end
        end

        function disp(s)
            if ~isscalar(s) || ~isvalid(s), builtin('disp', s); return; end
            if isempty(s.Handle)
                state = 'closed';
            elseif s.ByColumn
                state = sprintf('written by column, %d rows', s.Rows);
            else
                state = sprintf('%d runs so far', s.Runs);
            end
            fprintf('gamut.NewStudy %s (%s), %s\n', s.Path, s.format, state);
        end
    end

    methods (Access = protected)
        function [run, rows, held] = columns(s)
            h = s.open();
            if ~s.ByColumn
                error('gamut:usage', ['this study is written run by run; to add columns, tell gamut.create the rows ' ...
                    'with nRows or rowIds (gamut/2)']);
            end
            run = @(command, varargin) gamut_mex(command, h, varargin{:});
            rows = s.Rows;
            held = [];
        end
    end

    methods (Access = private)
        function h = open(s)
            h = s.Handle;
            if isempty(h), error('gamut:usage', '%s is closed', s.Path); end
        end
    end
end
