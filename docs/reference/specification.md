This page defines `gamut/1`, the format every Gamut release reads and
writes by default. Gamut 3.0.0 adds `gamut/2` for studies, model
contracts on fixed supports and predictions that name their model and query.
[Its specification](https://github.com/bijective-systems-org/gamut/blob/main/experimental/exchange/SPEC.md)
defines it. A `gamut/1` reader does not open `gamut/2` files, and a
`gamut/2` reader does not open `gamut/1` files. Files marked
`gamut-draft/2` require a fresh export. For at least two years from
release, new `gamut/2` files must stay readable with the first 3.0
reader.

--8<-- "SPEC.md"
