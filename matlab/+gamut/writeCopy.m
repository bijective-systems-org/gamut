function writeCopy(src, dst)
%WRITECOPY Rewrites src as dst with the default layout (chunks and
%compression), as for a file another writer chunked finely.  The copy
%keeps the file's identity (file_id, created). Choose a new path.
%If the writer cannot reproduce a record, the error identifies it
%before dst is created (spec section 17).
gamut_mex('write_copy', char(src), char(dst));
end
