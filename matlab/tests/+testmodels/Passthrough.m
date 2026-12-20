classdef Passthrough
    %PASSTHROUGH A test model type: its field answer is the array it reads,
    %rows x sites, or sites x rows when its layout says so.
    properties (Constant)
        Type = 'test.passthrough'
    end
    properties
        Input
        Layout
    end
    methods
        function numbers = save(m)
            numbers = struct('input', m.Input, 'layout', m.Layout);
        end
        function out = call(m, inputs, wanted)
            values = inputs.(m.Input);
            if strcmp(m.Layout, 'sites first')
                values = values.';
            end
            out = struct();
            for k = 1:numel(wanted)
                out.(wanted{k}{1}).values = values;
            end
        end
    end
    methods (Static)
        function m = load(numbers)
            m = testmodels.Passthrough();
            m.Input = numbers.input; m.Layout = numbers.layout;
        end
    end
end
