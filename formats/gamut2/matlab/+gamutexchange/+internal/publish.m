function varargout = publish(varargin)
%PUBLISH Runs a command that writes a new file or a column, and shows what the core
%   tells of it. The file or column is there by then, so a warning made an error is
%   printed and not raised.
gamut_mex('notices', 'after');   % loads the gateway that the notices go to
try
    [varargout{1:nargout}] = gamutexchange_mex(varargin{:});
catch e
    gamut_mex('notices', 'after');
    rethrow(e);
end
gamut_mex('notices', 'after');
end
