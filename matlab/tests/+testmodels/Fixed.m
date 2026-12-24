classdef Fixed
    %FIXED A model that holds the numbers it was made from and answers 0;
    %registered under no name, for tests of what a model may hold.
    properties (Constant)
        Type = 'test.fixed'
    end
    properties
        Numbers = struct()
    end
    methods
        function m = Fixed(numbers)
            m.Numbers = numbers;
        end
        function numbers = save(m)
            numbers = m.Numbers;
        end
        function out = call(~, inputs, ~)
            out = struct('y', struct('values', 0 * inputs.a));
        end
    end
end
