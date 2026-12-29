function [n, remarks] = append(dst, src, varargin)
%APPEND Adds the rows of src to dst and returns how many.
%   n = gamut.append(dst, src)
%   n = gamut.append(dst, src, 'Marking', m)
%   n = gamut.append(dst, {src1, src2, ...})
%   Use one format throughout. In gamut/2, one revision keeps every row
%   ID. Give each job distinct IDs. If markings differ, give 'Marking'
%   or take a marking with 'MarkingFrom', 'destination' or 'source'.
%   For the second of several sources use 'MarkingFrom', 'source:2'.
%   'FillMissingResults', true fills absent floating-point result
%   columns with NaN and the reason unspecified.
%   In gamut/2, [n, remarks] also returns the comparisons and choices.
%   'Strict', true refuses unresolved comparisons before replacement.
%   In gamut/1, rows get new IDs continuing dst's. Tables merge by name.
%   Both files need the same declarations (bounds may differ), the same
%   mesh, and one geometry for a group member found in both.  Everything
%   is checked before the first row is written.  A marked src whose
%   portion marking is not dst's is refused (gamut:E27); 'Marking' states
%   the marking the result carries, which dst then carries, whatever the
%   two files did.
%
%   With several sources (a cell array or a string array), dst gets
%   every file's rows in order or none. An error names the
%   file it is about.
%
%   Opening a marked file issues the warning gamut:marking, once per file;
%   warning('off', 'gamut:marking') turns it off.
p = inputParser;
p.addParameter('Marking', []);
p.addParameter('MarkingFrom', []);
p.addParameter('FillMissingResults', false, @(x) islogical(x) && isscalar(x));
p.addParameter('Strict', false, @(x) islogical(x) && isscalar(x));
p.parse(varargin{:});
if iscell(src) || (isstring(src) && ~isscalar(src))
    src = gamut.internal.textCells(src);
else
    src = {src};
end
args = {dst, src, p.Results.Marking, p.Results.MarkingFrom, p.Results.FillMissingResults, p.Results.Strict};
if nargout > 1
    [n, remarks] = gamut_mex('append_files', args{:});
else
    n = gamut_mex('append_files', args{:});
end
end
