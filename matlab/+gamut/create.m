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
%   format defaults to "gamut/2". Use "gamut/1" for an older reader. It has one mesh, called
%   "mesh". The study is a gamut.NewStudy: give it the runs with addRun and close
%   it. gamut/2 saves each run beside the study until close. After an interruption,
%   use gamut.open(path, mode="a") and check study.rowIds before continuing.
%
%   Each declaration is a struct with a field for each name:
%
%   inputs      a struct with units; role, "design" for what is built, "time", or
%               "condition" for everything else that is set for the run, such as a
%               speed, a mesh size or a seed; lower and upper, both or neither;
%               dtype, "double", "single" or "int64", without which numbers are
%               stored as double, whole ones too, or as single where all of them
%               are given so; runGroup, the group label of a time; in gamut/1
%               length, for an array of that many values per run.
%   results     units alone, or a struct with units; for a field at, "node" or
%               "cell", and mesh where there are several; vector, its directions,
%               such as ["x" "y" "z"], in this order, with one column for each;
%               frame, whose directions these are, which a vector that is not on a
%               mesh needs; or with a frame component, the one direction that a
%               single value is along, "-z" for the opposite of z; referenceValues,
%               a struct such as struct('area', 'sref'), the names of what the
%               numbers were made with, by words of yours; dtype; of, the result it
%               describes, with statistic "std" or "quantile", q and method, or
%               withRespectTo an input.
%   meshes      units alone, or a struct with units and varies: "points" where
%               the points move from run to run, "mesh" where each run has a mesh
%               of its own, left out where every run has the same. Where runs share
%               shapes, group names the label, of the role "group", that says which
%               shape each has: every run brings its mesh, and each shape is
%               stored once. frame, that the points are in, with coordinates, which
%               of its coordinates they have, as ["x" "z"]. In gamut/1 also dtype,
%               "double" or "single", of its points.
%   labels      the role alone, "categorical", "group", "split" or "status", or a
%               struct with role and categories.
%   meshLabels  where the values are, "node" or "cell", or a struct with at, mesh
%               and categories, all that there are; without categories the
%               values are whole numbers. They come with the mesh of a run.
%   constants   {value, units}, in struct() in double braces:
%               struct('area', {{2.5, 'm2'}}). In gamut/2 also a struct with value,
%               units and what a vector has: struct('hinge', struct('value', [6 0 0.5],
%               'units', 'm', 'vector', ["x" "y" "z"], 'frame', 'body')).
%   axes        gamut/2: {coordinates, units}, labels as a string array, or a
%               length. An input or result names those it has in axes.
%   frames      gamut/2: right-handed coordinate frames, each its description
%               alone, or a struct. parent is the frame that origin and axes are given
%               in: struct('parent', 'body', 'origin', 'same', 'axes', struct('x',
%               'drag_direction', 'z', 'lift_direction')). Each of these is the name of
%               a vector, 'same' for that of the parent, or numbers: [1 0 0] for an
%               axis, and {[6 0 0.5], 'm'} for an origin, in struct() in double braces.
%               An axis is a direction of length 1. A vector that an axis names and
%               nothing declares has one value per run, which addRun takes.
%               cylindricalAxis, 'x', 'y' or 'z', is the one that the directions 'r'
%               and 'theta' are about.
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
%   false or a level from 0 to 9.
%
%   To write a column at a time (gamut/2), for data at hand by column or larger
%   than memory, give nRows, how many rows there are, or rowIds, your numbers for
%   them, and leave inputs, results and meshes out: add them with addMesh,
%   addQuantity, addLabel and addFrame.
%
%   An older way to declare a gamut/1 study stays, for many runs at once with
%   addRuns, one shape per member of a group, and rounding. It returns a
%   gamut.Study, needs writer, and takes none of format, inputs, results, meshes,
%   axes, frames, notes, nRows, rowIds and the settings of gamut/2:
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
newer = {'format', 'inputs', 'results', 'meshes', 'axes', 'frames', 'notes', 'nRows', 'rowIds', ...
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
