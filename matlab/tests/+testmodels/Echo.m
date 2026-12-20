classdef Echo
    %ECHO The external evaluator for the corpus's test.echo cases, supplied
    %by the test programs alone.  Its numbers are empty; its one output,
    %answer, is the last value of each row's wall when the model reads one,
    %else alpha, so a row or axis swap is visible.
    properties (Constant)
        Type = 'test.echo'
    end
    methods
        function numbers = save(~)
            numbers = struct();
        end
        function out = call(~, inputs, ~)
            if isfield(inputs, 'wall')
                values = inputs.wall(:, end);
            else
                values = inputs.alpha;
            end
            out = struct('answer', struct('values', values));
        end
    end
    methods (Static)
        function m = load(~)
            m = testmodels.Echo();
        end
    end
end
