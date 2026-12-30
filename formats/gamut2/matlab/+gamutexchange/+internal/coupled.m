function study = coupled(study)
%COUPLED The gamutexchange.Study of a study that a call takes, which can be one
%   that gamut.open gave.
if isa(study, 'gamut.OpenStudy') && isscalar(study)
    study = study.exchange();
elseif ~isa(study, 'gamutexchange.Study') || ~isscalar(study)
    error('gamutexchange:usage', 'a study of gamut/2, from gamut.open or gamutexchange, is needed, not a %s', class(study));
end
end
