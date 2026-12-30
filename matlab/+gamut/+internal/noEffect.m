function noEffect(text, varargin)
%NOEFFECT Says that something given to the older calls does nothing. Gamut 3.0 left it
%   out without a word, so a program that has one goes on.
warning('gamut:noEffect', text, varargin{:});
end
