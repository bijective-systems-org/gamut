classdef Stored
    %STORED Any type's numbers, written as given for addModel; it has no
    %call, and nothing computes it.
    properties
        Type
        Numbers
    end
    methods
        function m = Stored(type, numbers)
            m.Type = type;
            m.Numbers = numbers;
        end
        function numbers = save(m)
            numbers = m.Numbers;
        end
    end
end
