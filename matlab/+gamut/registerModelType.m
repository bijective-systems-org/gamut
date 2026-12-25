function registerModelType(className)
%REGISTERMODELTYPE Registers a model type for gamut.evaluate.
%   gamut.registerModelType('mylib.gamut.GP')
%   The class has a constant property Type (its name in model files), a
%   static method load(numbers), and methods call(model, inputs, wanted)
%   and save(model) (SPEC.md section 7.3).  numbers is the model's data as
%   a struct of numbers, text, logicals, arrays and structs.  A vector
%   comes back as a column, however save gave it, so load gives a row its
%   shape again (mu = numbers.mu(:).').  A struct's fields come back in
%   alphabetical order (layer10 before layer2), not in the order save gave
%   them: read each by its name.  No model type is built in.
%   Registration lasts for the MATLAB session, and opening a file never
%   calls a registered class.
%
%   inputs has a field per input the model reads, the row first: a
%   column with a value per row for a parameter, rows x nodes x axes for
%   'coordinates'.  A label comes as a column of its codes, int64, counted
%   from 0 in the order of its table in the model file: with a table of
%   {'clean', 'flap'}, 'flap' is 1.  wanted is a cell array of
%   {output, 'values'}, {output, 'std'}, {output, 'quantile', q} or
%   {output, 'derivative', name}.  call returns a struct with out.(output).values, .std,
%   .quantiles (a containers.Map from q to values) or .derivatives.(name),
%   as wanted. Return a column for a scalar (zeros(0,1) for no rows),
%   rows x sites for a field, rows x nodes x axes for coordinates or
%   a scalar's derivative with respect to them.
%   examples/matlab/Polynomial.m is a complete model type.
className = char(className);
mc = meta.class.fromName(className);
if isempty(mc)
    error('gamut:usage', 'no class %s on the MATLAB path', className);
end
type = '';
for k = 1:numel(mc.PropertyList)
    pr = mc.PropertyList(k);
    if strcmp(pr.Name, 'Type') && pr.Constant
        type = pr.DefaultValue;
    end
end
if ~(ischar(type) || isstring(type)) || strlength(type) == 0
    error('gamut:usage', 'a model type has a constant property Type, its name');
end
methods = {mc.MethodList.Name};
for need = {'load', 'call', 'save'}
    if ~any(strcmp(methods, need{1}))
        error('gamut:usage', 'a model type provides %s', need{1});
    end
end
static = mc.MethodList(strcmp(methods, 'load'));
if ~static(1).Static
    error('gamut:usage', 'load is a static method: load(numbers) returns the model');
end
gamut.internal.registry(char(type), className);
end
