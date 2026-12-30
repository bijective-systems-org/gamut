function s = open(path, varargin)
%OPEN Opens a study of either format to read or to add runs.
%
%       study = gamut.open("sweep.gamut")             % and shows what it holds
%       pressure = study.values("pressure");
%       wing = study.mesh("wing", row=2);
%       study.close();
%
%   A gamut/2 file gives a gamut.OpenStudy and a gamut/1 file a gamut.Study. Both
%   have names, describe, values, reasons and mesh, and the properties format,
%   nRows, rowIds and notes; a gamut.Study has more. Models of gamut/2,
%   predictions, revisions and links between meshes are read with gamutexchange.
%
%   gamut.open(path, mode="a") opens a study to add runs with addRun. For gamut/2
%   it also resumes an interrupted writer. Check study.rowIds before continuing.
%   gamut.open(path, threads=4) decompresses the fields of a gamut/1 file in 4
%   threads. For a gamut/2 file, check="all" checks every value first, where
%   otherwise each is checked before it is returned. For a marked file,
%   memory sets the core's budget for values in bytes. The default is half
%   the computer's memory or 3 GiB, whichever is greater. Output arrays
%   are outside this budget.
%   An option that the file's format does not have is refused.
p = inputParser;
p.addParameter('mode', 'r');
p.addParameter('threads', 1);
p.addParameter('check', []);
p.addParameter('memory', []);
p.parse(varargin{:});
o = p.Results;
switch o.mode
    case 'r'
        s = openOne(path, o);
    case 'a'
        if o.threads ~= 1, error('gamut:usage', 'threads is for reading; leave it out with mode "a"'); end
        if ~isfile(path) || strcmp(gamut_mex('study_identify', path), 'study')
            if ~isempty(o.check) || ~isempty(o.memory)
                error('gamut:usage', 'check and memory are for reading; leave them out with mode "a"');
            end
            h = gamut_mex('writer_resume', path);
            s = gamut.NewStudy(h, path, 'gamut/2', []);
            return
        end
        r = openOne(path, o);
        kind = r.MeshKind; per = r.Per; arrays = r.names('arrays');
        declared = r.declared();
        r.close();
        h = gamut_mex('open_append', path);
        s = gamut.Study(h, path, true, kind, per);
        s.Arrays = arrays;
        s.Declared = declared;
        s.Warns = true;
    otherwise
        error('gamut:usage', 'mode is ''r'' or ''a''');
end
end

function s = openOne(path, o)
try
    h = gamut_mex('open', path);
catch err
    if ~strcmp(err.identifier, 'gamut:E1'), rethrow(err); end
    try
        s = openTwo(path, o);
    catch two
        if ~any(strcmp(two.identifier, {'gamut:X1', 'gamut:X2', 'gamut:X4', 'gamut:V1', 'gamut:V2'})), rethrow(two); end
        error('gamut:E1', '%s is no file that Gamut reads: %s', path, two.message);
    end
    if isempty(s), rethrow(err); end
    return
end
s = gamut.Study(h, path, false, '', '');   % owns the handle, so a refusal closes it
try
    if ~isempty(o.check) || ~isempty(o.memory)
        error('gamut:usage', '%s is a gamut/1 file; check and memory are for gamut/2 files', path);
    end
    if o.threads ~= 1, gamut_mex('set_threads', h, o.threads); end
catch err
    s.close();
    rethrow(err);
end
end

function s = openTwo(path, o)
% The gamut/2 study at path, or [] where the file is of no format that Gamut reads.
s = [];
switch gamut_mex('study_identify', path)
    case 'model'
        error('gamut:E1', '%s is a model of gamut/2, not a study; gamutexchange.openContract reads it', path);
    case 'study'
        if o.threads ~= 1
            error('gamut:usage', '%s is a gamut/2 file, which is read in one thread; leave threads out', path);
        end
        if isempty(which('gamutexchange.openStudy'))
            error('gamut:usage', ['%s is a gamut/2 file, which needs the folder formats/gamut2/matlab on the path ' ...
                'beside matlab'], path);
        end
        try
            s = gamut.OpenStudy(gamutexchange.openStudy(path, 'check', o.check, 'memory', o.memory), char(path));
        catch err
            throw(gamut.internal.ours(err, 'gamut'));
        end
end
end
