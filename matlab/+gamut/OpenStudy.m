classdef OpenStudy < gamut.internal.Opened
    %OPENSTUDY A study of gamut/2 open to read, from gamut.open.
    %   Without a semicolon it shows what it holds. Rows, nodes and cells are
    %   positions from 1, and what is called an id is the producer's own number.
    %
    %       study = gamut.open("sweep.gamut")
    %       pressure = study.values("pressure");
    %       wing = study.mesh("wing", row=2);
    %       study.close();
    %
    %   gamut.Study, which gamut.open gives for a gamut/1 file, has the same
    %   calls: names, describe, values, reasons, mesh, and the properties format,
    %   nRows, rowIds and notes. createRevision and addResults write a new file.
    %   gamut.append joins studies and replaces the first with the new revision.
    %
    %   gamut.OpenStudy(study) gives these calls to a gamutexchange.Study, such as
    %   the inputs of a request, which stays open and is released by its owner.
    %   It reads no study with a quantity half written.
    %
    %   A study loaded from a MAT-file, or sent to a parfor worker, is not open:
    %   open its file again there.

    properties (SetAccess = private)
        Path
    end
    properties (Access = private, Transient)
        Source = []     % the gamutexchange.Study that this one reads
        Owned = false   % whether close releases it
    end

    methods
        function s = OpenStudy(study, path)
            % path is that of a study which this one is to release, gamut.open's.
            if ~isa(study, 'gamutexchange.Study') || ~isscalar(study)
                error('gamut:usage', 'gamut.OpenStudy reads a gamutexchange.Study; gamut.open(path) opens a file');
            end
            s.Source = study;
            s.Owned = nargin > 1;
            if s.Owned, s.Path = path; else, s.Path = 'the study'; end
        end

        function [appended, notice, remarks] = createRevision(s, batch, revision, path, varargin)
            %CREATEREVISION Writes a new file with these rows and those of
            %   batch, another study of gamut/2 with the same declarations and no
            %   file ID, as revision revision of this study. appended is the
            %   number of rows that batch added. The second output is a cleanup
            %   notice and the third lists comparisons and choices.
            %   The new file has one title, license, references and source;
            %   where batch says another than this study, give the one that holds
            %   for all rows. notes, a struct, adds notes to those of this study, or
            %   gives one of them another text. compression is the gzip
            %   level, 0 to 9 and 4 unless given.
            source = s.exchange();
            try
                [appended, notice, remarks] = source.createRevision(batch, revision, path, varargin{:});
            catch err
                throw(gamut.internal.ours(err, 'gamut'));
            end
        end

        function [added, remarks] = addResults(s, results, revision, path, varargin)
            %ADDRESULTS Writes a new file with this study and the results that
            %   another study of gamut/2 holds for some of its rows: quantities
            %   this one lacks, and values it is missing. The second output
            %   lists comparisons and choices. help
            %   gamutexchange.Study/addResults has the options and what is
            %   returned.
            source = s.exchange();
            try
                [added, remarks] = source.addResults(results, revision, path, varargin{:});
            catch err
                throw(gamut.internal.ours(err, 'gamut'));
            end
        end

        function close(s)
            %CLOSE Closes the file. Meshes and values that were read stay.
            if s.Owned && ~isempty(s.Source) && isvalid(s.Source), s.Source.release(); end
            s.Source = [];
        end

        function delete(s)
            s.close();
        end
    end

    methods (Hidden)
        function source = exchange(s)
            %EXCHANGE The gamutexchange.Study that this one reads.
            source = s.Source;
            if isempty(source)
                error('gamut:usage', '%s is closed; open it again with gamut.open', s.Path);
            end
        end
    end

    methods (Access = protected)
        function varargout = ask(s, command, varargin)
            [varargout{1:nargout}] = gamutexchange_mex(command, s.exchange().Handle, s.Path, varargin{:});
        end

        function t = shown(s)
            if isempty(s.Source)
                t = sprintf('gamut.OpenStudy %s, closed', s.Path);
            else
                t = shown@gamut.internal.Opened(s);
            end
        end
    end
end
