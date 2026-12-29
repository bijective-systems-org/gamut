function findings = validate(path)
%VALIDATE Findings for either format, with fields rule, severity, path and message.
%   A valid file can have warnings. Check for errors with
%   any(strcmp({findings.severity}, 'error')).
findings = gamut_mex('validate', path);
end
