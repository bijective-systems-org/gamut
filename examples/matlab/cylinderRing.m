function [points, cells, t, r] = cylinderRing(radius, nTheta, nR)
%CYLINDERRING The ring of quadrilaterals around a cylinder that several
%   examples share, as examples/_cylinder.py's ring: points (nodes x 2),
%   cells as gamut.Mesh takes them, {celltypes, cellOffsets, cellConnectivity}
%   counted from 1, and each node's polar coordinates.
if nargin < 1, radius = 1; end
if nargin < 2, nTheta = 48; end
if nargin < 3, nR = 12; end
theta = linspace(0, 2 * pi, nTheta + 1); theta = theta(1:end - 1);
[t, r] = ndgrid(theta, radius * logspace(0, log10(6), nR));   % around each ring first
t = t(:); r = r(:);
points = [r .* cos(t), r .* sin(t)];
[i, j] = ndgrid(1:nTheta, 0:nR - 2);
i = i(:); j = j(:);
next = mod(i, nTheta) + 1;
quads = [j * nTheta + i, j * nTheta + next, (j + 1) * nTheta + next, (j + 1) * nTheta + i]';
cells = {repmat(9, 1, numel(i)), 1:4:4 * numel(i) + 1, quads(:)};   % VTK type 9, a quadrilateral
end
