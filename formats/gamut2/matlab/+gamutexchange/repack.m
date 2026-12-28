function notice = repack(source, path, varargin)
%REPACK Writes the study or model at source again to a new file at path as
%   Gamut stores it, every value checked: a file that netCDF, xarray, h5py or
%   h5repack saved, one of version 3.0 to compress, or one for a reader that
%   has Gamut 3.0 ('forReader', '3.0'). 'complete' names arrays you know to be
%   wholly written where the file does not show it; a refusal lists them.
%   'memory', 'compression' and 'shuffle' are as elsewhere. Returns the
%   library's notice after publication.
[own, options] = gamutexchange.internal.split(varargin, {'complete'});
if ~isfield(own, 'complete'), own.complete = {}; end
notice = gamutexchange.internal.publish('repack', source, path, own.complete, options);
end
