classdef Contract < handle
    %CONTRACT An open model contract (gamutexchange.openContract): a layout
    %   of no rows and the operations that bind its quantities. Opening,
    %   reading or copying it runs nothing.

    % Not saved, nor readable outside this package's classes: a reloaded
    % gateway may give the same number to another object.
    properties (Hidden, Transient, GetAccess = {?gamutexchange.Contract, ?gamutexchange.Study}, ...
            SetAccess = private)
        Handle = []
    end

    methods
        function c = Contract(handle)
            c.Handle = handle;
        end

        function release(c)
            %RELEASE Releases the contract now, and its layout with it;
            %   later calls refuse both. A request it prepared stays valid.
            if ~isempty(c.Handle)
                gamutexchange_mex('release', c.Handle);
            end
            c.Handle = [];
        end

        function delete(c)
            c.release();
        end

        function id = identity(c)
            %IDENTITY The model's fileId and revision (int64).
            id = gamutexchange_mex('identity', c.Handle);
        end

        function r = parentRevision(c)
            %PARENTREVISION int64, or [] when not declared.
            r = gamutexchange_mex('parent_revision', c.Handle);
        end

        function s = layout(c)
            %LAYOUT A read-only view of the declarations: quantities,
            %   supports, axes, labels and constants, with the model's
            %   marking and notes. It keeps this contract alive.
            s = gamutexchange.Study([], c);
        end

        function ops = operations(c)
            %OPERATIONS Each operation's binding in name order, a struct
            %   array of name, type, inputs (in order, a cell column),
            %   results (an n x 2 cell array of result and output key) and
            %   repr ('' for none).
            ops = gamutexchange_mex('operations', c.Handle);
        end

        function n = numbers(c, operation)
            %NUMBERS A copy of the named operation's data, which only the
            %   application interprets: a struct of arrays as stored (one
            %   axis as a column, uint8 raw bytes, int8 as logical), int64,
            %   double and logical scalars, text and nested structs.
            n = gamutexchange_mex('numbers', c.Handle, operation);
        end

        function notice = copy(c, path, varargin)
            %COPY Publishes the whole contract unchanged at a new path and
            %   returns the library's notice, as gamutexchange.Study/create,
            %   whose options it takes.
            notice = gamutexchange.internal.publish('copy', c.Handle, path, struct(varargin{:}));
        end

        function r = prepareRequest(c, query, rows, resultId, resultRevision, varargin)
            %PREPAREREQUEST Checks a request to apply every operation to the
            %   rows of query, a gamutexchange.Study or gamut.OpenStudy, whose
            %   int64 IDs rows holds, in that order, for a result identified as
            %   resultId, resultRevision. Nothing is computed. The request stays
            %   valid after this contract and the query are released. A query
            %   that states another value of a constant than the contract, or
            %   another support or axis of a result, is refused, unless
            %   'useModelConstants', true asks for the contract's. The remarks of
            %   the request say what else to look at, such as inputs outside the
            %   contract's bounds. They are also shown as a warning, and
            %   'strict', true refuses them instead. If markings differ, give
            %   'marking' or set 'markingFrom' to 'model' or 'query'.
            query = gamutexchange.internal.coupled(query);
            gamut_mex('notices');   % what the core tells is shown through this gateway
            r = gamutexchange.Request(gamutexchange_mex('prepare_request', c.Handle, ...
                query.Handle, rows, resultId, resultRevision, struct(varargin{:})));
            gamut_mex('notices');
        end
    end
end
