function g = asMesh(m, what)
%ASMESH The arrays of a gamut.Mesh as a struct, for the gateway, which measures them; or
%   the reason why there is none, as text, which the core checks.
if isempty(what), what = 'mesh'; end
if ischar(m) || isstring(m) && isscalar(m)
    g = m;
    return
end
if ~isa(m, 'gamut.Mesh')
    error('gamut:usage', '%s: a mesh is a gamut.Mesh, or as text the reason why there is none, not a %s', what, class(m));
end
if ~isscalar(m), error('gamut:usage', '%s: one gamut.Mesh is needed, not an array of %d', what, numel(m)); end
g = struct();
for part = {'points', 'celltypes', 'cellOffsets', 'cellConnectivity', 'units', 'pointData', 'cellData', 'frame', 'coordinates'}
    g.(part{1}) = m.(part{1});
end
g.pointIds = m.OwnPointIds;
g.cellIds = m.OwnCellIds;
g.from = m.From;
end
