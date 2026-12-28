function r = newRuns(varargin)
%NEWRUNS A short way to a study of a few runs: declare what each run has, add
%   the runs one at a time, then write them.
%
%       runs = gamutexchange.newRuns('inputs', struct('angle', 'degree'), ...
%           'results', struct('cl', '1'));
%       runs.addRun(struct('angle', 2, 'cl', 0.22));
%       runs.create('sweep.gamut');
%
%   'inputs' says what sets a run apart, each by its units, or as a struct with
%   units, role ('design' unless given, 'condition' or 'time') and both or
%   neither of lower and upper.
%   'results' has one number per run, by its units. For one number per point of
%   a mesh, a struct with units, support and at, 'site' (the default) or 'cell'.
%   'supports' has the point sets and meshes that are the same in every run,
%   each a struct with units, points (sites x dimensions) and optional cells,
%   {types, offsets, connectivity} as setMesh of gamut.Study takes them, counted
%   from 0. The offsets say where each cell starts in the connectivity, and last
%   its length. Assign the cell array to the field, here for two triangles:
%   wing.cells = {[5 5], [0 3 6], [0 1 2 1 3 2]}.
%
%   Sites and cells get the IDs 0, 1, 2 and so on, and rows the IDs from
%   'firstRow' on, 0 unless given. To append the runs to a study with
%   createRevision, start after its last row. Values are stored as
%   double, or single where every run gave that. An input or a result with the
%   field dtype, 'single' or 'double', is stored as that, and numbers given in
%   another type are rounded to it. Give it when the runs go into a study of
%   single fields: a run whose field failed has no type of its own. The runs are
%   kept in memory until create. The method study gives the study behind them,
%   for what is not covered here.
r = gamutexchange.Runs(varargin{:});
end
