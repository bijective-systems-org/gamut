classdef Request < handle
    %REQUEST A checked request (gamutexchange.Contract/prepareRequest): a
    %   snapshot that owns everything it holds, valid after its contract and
    %   query are released. The application computes from it and publishes
    %   its answers; the library computes nothing.

    % Not saved, nor readable outside this package's classes: a reloaded
    % gateway may give the same number to another object.
    properties (Hidden, Transient, GetAccess = {?gamutexchange.Request, ?gamutexchange.Study}, ...
            SetAccess = private)
        Handle = []
    end

    methods
        function r = Request(handle)
            r.Handle = handle;
        end

        function release(r)
            %RELEASE Releases the request now, and its inputs with it.
            if ~isempty(r.Handle)
                gamutexchange_mex('release', r.Handle);
            end
            r.Handle = [];
        end

        function delete(r)
            r.release();
        end

        function s = inputs(r)
            %INPUTS A read-only view of the selected study: the requested
            %   rows in order, each input with the contract's declaration and
            %   the query's values, the supports, axes and labels they use,
            %   and the contract's constants. It has no identity and keeps
            %   this request alive.
            s = gamutexchange.Study([], r);
        end

        function ids = rows(r)
            %ROWS The requested row IDs, an int64 column, in the requested
            %   order.
            ids = gamutexchange_mex('request_rows', r.Handle);
        end

        function t = remarks(r)
            %REMARKS What to look at, a cell column of sentences: what
            %   'use_model_constants' accepted, then inputs outside the contract's
            %   bounds and descriptions and reference shapes that differ. Last,
            %   how many of the requested rows have each status.
            t = gamutexchange_mex('remarks', r.Handle);
        end

        function x = expected(r)
            %EXPECTED Each result in the contract layout's order, as an
            %   answer must declare it: a struct array of result, units,
            %   dtype (the values' MATLAB class), dimensions (role, name and
            %   extent, the rows first), entities (int64 site or cell IDs in
            %   the support's order, empty for a row result) and size (the
            %   MATLAB size of the values).
            x = gamutexchange_mex('expected', r.Handle);
        end

        function id = model(r)
            id = gamutexchange_mex('request_identity', r.Handle, 'model');
        end

        function id = query(r)
            id = gamutexchange_mex('request_identity', r.Handle, 'query');
        end

        function id = result(r)
            id = gamutexchange_mex('request_identity', r.Handle, 'result');
        end

        function setText(r, key, value)
            %SETTEXT What you say of the prediction in words: 'source' for
            %   the program that computed it, 'title', 'license',
            %   'references' or 'note'; value [] removes it. The predictions
            %   published from here on have it.
            gamutexchange_mex('request_set_text', r.Handle, key, value);
        end

        function setNotes(r, notes)
            %SETNOTES Replaces every keyed note of the prediction, as
            %   gamutexchange.Study/setNotes does.
            gamutexchange_mex('request_set_notes', r.Handle, notes);
        end

        function notice = publish(r, rows, answers, path, varargin)
            %PUBLISH Publishes one answer per result, in any order, for the
            %   request's int64 rows in its order, with an attribution naming
            %   both sources and every binding. answers is a struct array of
            %   result, units, dimensions, entities ([] for a row result) and
            %   values, of exactly the declared extents in the result's
            %   class. The core compares every part with the request before
            %   it reads a value. Returns the library's notice, as
            %   gamutexchange.Study/create. A refusal publishes nothing and
            %   leaves the request as it was, to answer again. The options are
            %   those of create.
            notice = gamutexchange.internal.publish('publish', r.Handle, rows, answers, path, struct(varargin{:}));
        end
    end
end
