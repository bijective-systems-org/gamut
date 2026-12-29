function s = create(path, varargin)
%CREATE A new study, returned open to give it its runs.
%
%       study = gamut.create("sweep.gamut", format="gamut/2", ...
%           inputs=struct('angle', struct('units', 'degree', 'role', 'condition')), ...
%           results=struct('cl', '1', 'pressure', struct('units', 'Pa', 'at', 'cell')), ...
%           meshes=struct('wing', struct('units', 'm', 'varies', 'points')));
%       study.addRun(struct('angle', 2, 'cl', 0.22), mesh=wing);
%       study.close();
%
%   format is "gamut/2" or, unless given, "gamut/1", which has one mesh, called
%   "mesh". The study is a gamut.NewStudy: give it the runs with addRun and close
%   it. gamut/1 has each run on the disk at once; gamut/2 holds them in memory and
%   writes its file at close.
%
%   Each declaration is a struct with a field for each name:
%
%   inputs      a struct with units; role, "design" for what is built, "condition"
%               for what it is run at, or "time"; lower and upper, both or neither;
%               dtype, "double", "single" or "int64", without which numbers are
%               stored as double, whole ones too, or as single where all of them
%               are given so; runGroup, the group label of a time; in gamut/1
%               length, for an array of that many values per run.
%   results     units alone, or a struct with units; for a field at, "node" or
%               "cell", and mesh where there are several; vector, its directions,
%               such as ["x" "y" "z"], in this order, of a field with one column
%               for each; dtype; of, the result it describes, with statistic "std"
%               or "quantile", q and method, or withRespectTo an input.
%   meshes      units alone, or a struct with units and varies: "points" where
%               the points move from run to run, "mesh" where each run has a mesh
%               of its own, left out where every run has the same. Where runs share
%               shapes, group names the label, of the role "group", that says which
%               shape each has: every run brings its mesh, and each shape is
%               stored once. In gamut/1 also dtype, "double" or "single", of its
%               points.
%   labels      the role alone, "categorical", "group", "split" or "status", or a
%               struct with role and categories.
%   meshLabels  where the values are, "node" or "cell", or a struct with at, mesh
%               and categories, all that there are; without categories the
%               values are whole numbers. They come with the mesh of a run.
%   constants   {value, units}, in struct() in double braces:
%               struct('area', {{2.5, 'm2'}}).
%   axes        gamut/2: {coordinates, units}, labels as a string array, or a
%               length. An input or result names those it has in axes.
%   notes       free public notes: text, int64 or double.
%
%   All but notes also take longName and description in gamut/2. In place of a
%   struct, a containers.Map holds names that are no MATLAB field.
%
%   title, license, references, source (where the numbers come from, such as your
%   program), portionMarking and generalisationGroup describe the file. In gamut/1
%   writer is the name of the program, which is source, or Gamut, unless given.
%   fileId, revision, parentRevision, computedFromVersionId and
%   derivedFromVersionIds (gamut/2) say where the study comes from, as one that
%   corrects an earlier file, or late results for its rows. compression is true,
%   false or a level from 0 to 9. In gamut/2, forReader="3.0" writes a file that
%   Gamut 3.0 opens.
%
%   To write a column at a time (gamut/2), for data at hand by column or larger
%   than memory, give nRows, how many rows there are, or rowIds, your numbers for
%   them, and leave inputs, results and meshes out: add them with addMesh,
%   addQuantity and addLabel.
%
%   An older way to declare a gamut/1 study stays, for many runs at once with
%   addRuns, one shape per member of a group, and rounding. It returns a
%   gamut.Study, needs writer, and takes none of format, inputs, results, meshes,
%   axes, notes, nRows, rowIds and the settings of gamut/2:
%
%   s = gamut.create(path, 'writer', name, 'parameters', P, 'arrays', A, 'labels', L, ...
%       'scalars', S, 'fields', F, 'meshLabels', M, 'constants', C, ...
%       'mesh', 'shared'|'changing', 'per', 'fixed'|'run'|'group:<label>', ...
%       'coordinates', struct('units', 'm', 'axes', 3), 'precision', struct(...), ...
%       'title', t, 'license', l, 'references', r, 'source', src, ...
%       'portionMarking', m, 'generalisationGroup', label, 'compression', true)
%   compression can also be a level from 0 to 9. The cells of setMesh and addRun
%   count points from 0. An array has a fixed number of values per run:
%   A = struct('wall', struct('units', 'K', 'length', 200, 'role', 'condition')).
newer = {'format', 'inputs', 'results', 'meshes', 'axes', 'notes', 'nRows', 'rowIds', 'forReader', ...
    'fileId', 'revision', 'parentRevision', 'computedFromVersionId', 'derivedFromVersionIds'};
if any(cellfun(@(name) (ischar(name) || isstring(name)) && any(strcmpi(name, newer)), varargin(1:2:end)))
    s = gamut.internal.newStudy(path, varargin);
    return
end
p = inputParser;
p.addParameter('writer', '');
p.addParameter('parameters', struct());
p.addParameter('arrays', struct());
p.addParameter('labels', struct());
p.addParameter('scalars', struct());
p.addParameter('fields', struct());
p.addParameter('meshLabels', struct());
p.addParameter('constants', struct());
p.addParameter('mesh', '');
p.addParameter('per', '');
p.addParameter('coordinates', []);
p.addParameter('precision', struct());
p.addParameter('title', []);
p.addParameter('license', []);
p.addParameter('references', []);
p.addParameter('source', []);
p.addParameter('portionMarking', []);
p.addParameter('generalisationGroup', []);
p.addParameter('compression', true);
p.parse(varargin{:});
o = p.Results;
if isempty(o.writer)
    error('gamut:usage', 'name the program writing the file: ''writer''');
end
h = gamut_mex('create', path, o.writer, o.mesh, o.per);
s = gamut.Study(h, path, true, o.mesh, o.per);
if ~isempty(o.coordinates)
    s.Axes = gamut.internal.field(o.coordinates, 'axes', 3);
end
try
    gamut.internal.declare(h, o);
    s.Arrays = fieldnames(o.arrays);
catch err
    % A half-declared file is not wanted; the declaration error stands.
    s.abandon(true);
    rethrow(err);
end
end
