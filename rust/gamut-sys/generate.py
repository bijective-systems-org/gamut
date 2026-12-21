"""Writes src/lib.rs, the Rust declarations of include/gamut/gamut.h, and
src/exchange.rs, those of the draft's
experimental/exchange/include/gamut/exchange.h behind the feature
`exchange`, one for one.  Run it after changing either header; with
--check it changes nothing and fails when either file is not what it would
write (CI runs that).

    python3 rust/gamut-sys/generate.py [--check]

The headers are plain C: opaque handles, structs, enums of constants,
named decimal constants, a callback type (a function pointer returning
void), and functions.  This reads that much as a grammar, and every
declaration is read whole with C's meaning or generation stops: nothing is
skipped, and a header that grows past the grammar is refused, not misread.
exchange.h includes gamut.h and uses its types, which exchange.rs imports
from lib.rs rather than declaring them again.  Both link the core by the
name CMakeLists.txt gives its file, gamut and the major version (gamut3)."""
import pathlib
import re
import sys
from types import SimpleNamespace

HERE = pathlib.Path(__file__).resolve().parent
HEADER = HERE.parents[1] / "include" / "gamut" / "gamut.h"
EXCHANGE_HEADER = HERE.parents[1] / "experimental" / "exchange" / "include" / "gamut" / "exchange.h"
CMAKE = HERE.parents[1] / "CMakeLists.txt"
BASE = {"char": "c_char", "int": "c_int", "int64_t": "i64", "uint8_t": "u8", "double": "f64",
        "size_t": "usize", "void": "c_void"}
# The preprocessor lines each header has, in order: gamut.h's guard, its
# includes, GAMUT_API and extern "C"; exchange.h's guard, its include of
# gamut.h and extern "C".  Any other directive, or a declaration inside one
# of their conditional blocks, could change what the C means.  A named
# constant, #define GAMUT_X 256 directly inside the guard, is read as one.
DIRECTIVES = ["#ifndef GAMUT_H", "#define GAMUT_H", "#include <stddef.h>", "#include <stdint.h>",
              "#if defined(_WIN32)", "#if defined(GAMUT_BUILDING)", "#define GAMUT_API __declspec(dllexport)",
              "#else", "#define GAMUT_API __declspec(dllimport)", "#endif", "#else",
              '#define GAMUT_API __attribute__((visibility("default")))', "#endif",
              "#ifdef __cplusplus", "#endif", "#ifdef __cplusplus", "#endif", "#endif"]
EXCHANGE_DIRECTIVES = ["#ifndef GAMUT_EXCHANGE_H", "#define GAMUT_EXCHANGE_H", '#include "gamut/gamut.h"',
                       "#ifdef __cplusplus", "#endif", "#ifdef __cplusplus", "#endif", "#endif"]
# C parameter and field names that are Rust keywords.
KEYWORDS = {"type", "where", "in", "fn", "ref", "mod", "use", "match", "move", "self", "loop", "impl"}
NAME = r"[A-Za-z_]\w*"
DECIMAL = r"-?(?:0|[1-9]\d*)"   # 010 is octal in C


class Refused(Exception):
    """A header holds what this does not read; the message says what."""


def refuse(what: str) -> None:
    raise Refused(what)


def rust_name(name: str) -> str:
    return name + "_" if name in KEYWORDS else name


def rust_type(base: str, const: bool, stars: str) -> str:
    """A C base type, its const and its pointer levels (each "*" or "*const")
    as Rust's: const char* const* is *const *const c_char."""
    t = BASE.get(base) or (base if base.startswith("gamut_") else None)
    if t is None:
        refuse(f"no Rust type for {base!r}")
    for star in re.findall(r"\*\s*(const\b)?", stars):
        t = f"*{'const' if const else 'mut'} {t}"
        const = bool(star)
    return t


def declarator(spec: str, item: str, where: str) -> tuple[str, str]:
    """(name, Rust type) of one declarator, `item`, of a declaration whose
    type specifier is `spec` ("const char"): the stars are the item's own."""
    m = re.fullmatch(r"(const\s+)?(" + NAME + r")", spec.strip())
    n = re.fullmatch(r"((?:\*\s*(?:const\b\s*)?)*)(" + NAME + r")(?:\s*\[\s*(0|[1-9]\d*)\s*\])?", item.strip())
    if not m or not n or n.group(2) in BASE or n.group(2) == "const":
        refuse(f"cannot read {spec.strip()} {item.strip()!r} in {where}")
    t = rust_type(m.group(2), m.group(1) is not None, n.group(1))
    return n.group(2), f"[{t}; {n.group(3)}]" if n.group(3) else t


def split_type(decl: str, where: str) -> tuple[str, str]:
    """A declaration's type specifier and the rest: "const char" and "* const* x"."""
    m = re.fullmatch(r"\s*((?:const\s+)?" + NAME + r")\s*(\*.*|\s" + NAME + r".*)", decl, re.S)
    if not m:
        refuse(f"cannot read {decl.strip()!r} in {where}")
    return m.group(1), m.group(2)


def constant(name: str, value: str, what: str) -> str:
    if not -2**31 <= int(value) < 2**31:
        refuse(f"{what} (a decimal int is read)")
    return f"pub const {name}: c_int = {value};"


def declarations(text: str, expected: list[str]) -> SimpleNamespace:
    """The Rust declarations of one header, whose preprocessor lines are
    `expected`, and the names it declares and the gamut_ types it uses."""
    # C joins lines at a backslash, and reads ??/ as one, before it sees
    # comments; the headers have neither, so neither is read here.
    if "\\" in text or "??" in text:
        refuse("a backslash or ?? sequence")
    text = re.sub(r"/\*.*?\*/", " ", text, flags=re.S)
    if "//" in text:
        refuse("a // comment")
    consts, names = [], []
    body, directives, open_blocks = [], [], []
    for line in text.split("\n"):
        if line.lstrip().startswith("#"):
            directive = "#" + " ".join(line.strip()[1:].split())
            if len(open_blocks) == 1 and (
                    d := re.fullmatch(r"#define (GAMUT_\w+) (" + DECIMAL + r")", directive)):
                consts.append(constant(*d.groups(), f"the constant {directive!r}"))
                names.append(d.group(1))
                continue
            directives.append(directive)
            if directive.startswith("#if"):
                open_blocks.append(directive)
            elif directive == "#endif" and open_blocks:
                open_blocks.pop()
            continue
        # Inside the guard only: within its other blocks, only extern "C"'s lines.
        if line.strip() and len(open_blocks) > 1 and not (
                open_blocks[-1] == "#ifdef __cplusplus" and line.strip() in ('extern "C" {', "}")):
            refuse(f"{line.strip()!r} inside {open_blocks[-1]}")
        body.append(line)
    if directives != expected:
        refuse("preprocessor lines other than its own: " +
               next((d for d, e in zip(directives + [""], expected + [""]) if d != e), "?"))
    text = "\n".join(body)
    # The preprocessor would replace a constant's name in a declaration.
    for name in names:
        if re.search(r"\b" + name + r"\b", text):
            refuse(f"the constant {name} in a declaration")
    if text.count('extern "C" {') != 1:
        refuse('extern "C" other than once')
    text = text.replace('extern "C" {', "", 1)
    last = text.rstrip().rfind("}")                 # extern "C"'s closing brace
    if last < 0 or text[last + 1:].strip():
        refuse('extern "C" without its closing brace last')
    text = text[:last]

    # Top-level declarations end with ";" outside braces.
    decls, depth, start = [], 0, 0
    for i, ch in enumerate(text):
        depth += ch == "{"
        depth -= ch == "}"
        if depth < 0:
            refuse("an unmatched }")
        if ch == ";" and depth == 0:
            decls.append(text[start:i].strip())
            start = i + 1
    if text[start:].strip():
        refuse(f"text after the last declaration: {text[start:].strip()[:80]!r}")

    used = set()

    def note(t: str) -> str:
        used.update(re.findall(r"gamut_\w+", t))
        return t

    def parameters(text: str, where: str) -> list[str]:
        params = " ".join(text.split())
        args = []
        if params != "void":
            for p in params.split(","):
                spec, rest = split_type(p, where)
                pname, t = declarator(spec, rest, where)
                if t.startswith("["):                       # C passes a pointer
                    refuse(f"the array parameter {pname} of {where}")
                args.append(f"{rust_name(pname)}: {note(t)}")
        return args

    structs, opaque, callbacks, functions, types = [], [], [], [], []
    for d in decls:
        if m := re.fullmatch(r"enum\s*\{(.*)\}", d, re.S):
            for item in m.group(1).split(","):
                if not item.strip():
                    continue
                e = re.fullmatch(r"\s*(" + NAME + r")\s*=\s*(" + DECIMAL + r")\s*", item)
                what = f"the enumerator {item.strip()!r}"
                if not e:
                    refuse(f"{what} (a decimal int is read)")
                consts.append(constant(*e.groups(), what))
                names.append(e.group(1))
        elif m := re.fullmatch(r"typedef\s+struct\b\s*(?:(" + NAME + r")\s*)?\{(.*)\}\s*(" + NAME + r")", d, re.S):
            tag, members, name = m.groups()
            if tag not in (None, name):
                refuse(f"the struct {tag} named {name}")
            fields = []
            for field in filter(str.strip, members.split(";")):
                spec, rest = split_type(field, name)
                for item in rest.split(","):
                    fname, t = declarator(spec, item, name)
                    fields.append(f"    pub {rust_name(fname)}: {note(t)},")
            structs += ["#[repr(C)]", "#[derive(Clone, Copy)]", f"pub struct {name} {{", *fields, "}", ""]
            types.append(name)
        elif m := re.fullmatch(r"typedef\s+struct\s+(" + NAME + r")\s+(" + NAME + r")", d):
            if m.group(1) != m.group(2):
                refuse(f"the typedef {d!r}")
            opaque += ["#[repr(C)]", f"pub struct {m.group(1)} {{", "    _private: [u8; 0],", "}", ""]
            types.append(m.group(1))
        elif m := re.fullmatch(r"typedef\s+void\s*\(\s*\*\s*(gamut_\w+)\s*\)\s*\(([^()]*)\)", d, re.S):
            # A pointer C may pass as NULL: Option of the function, as Rust's FFI lays it out.
            args = parameters(m.group(2), m.group(1))
            callbacks += [f"pub type {m.group(1)} = Option<unsafe extern \"C\" fn({', '.join(args)})>;", ""]
            types.append(m.group(1))
        elif m := re.fullmatch(r"GAMUT_API\s+(.*?)\b(gamut_\w+)\s*\(([^()]*)\)", d, re.S):
            ret = m.group(1).strip()
            args = parameters(m.group(3), m.group(2))
            if ret == "void":
                r = ""
            else:
                rm = re.fullmatch(r"((?:const\s+)?)(" + NAME + r")\s*((?:\*\s*(?:const\b\s*)?)*)", ret)
                if not rm:
                    refuse(f"the return type of {m.group(2)}")
                r = f" -> {note(rust_type(rm.group(2), bool(rm.group(1)), rm.group(3)))}"
            functions.append(f"    pub fn {m.group(2)}({', '.join(args)}){r};")
            names.append(m.group(2))
        else:
            refuse(f"the declaration {' '.join(d.split())[:100]!r}")
    names += types
    if twice := next((n for i, n in enumerate(names) if n in names[:i]), None):
        refuse(f"{twice} declared twice")
    return SimpleNamespace(consts=consts, structs=structs, opaque=opaque, callbacks=callbacks,
                           functions=functions, names=names, types=set(types), used=used)


def link_name(cmake: str) -> str:
    """The name the core links by: gamut and the major version of
    project(gamut VERSION ...) in CMakeLists.txt, which names the file."""
    m = re.search(r"^project\(gamut VERSION (\d+)\.", cmake, re.M)
    if not m:
        refuse("CMakeLists.txt states no project(gamut VERSION ...)")
    return f"gamut{m.group(1)}"


def render(h: SimpleNamespace, link: str, head: list[str], imports: list[str], tail: list[str]) -> str:
    items = h.consts + [""] + h.structs + h.opaque + h.callbacks
    items += [f'#[link(name = "{link}")]', 'extern "C" {', *h.functions, "}", ""]
    raw = [t for t in ("c_char", "c_int", "c_void") if re.search(r"\b" + t + r"\b", "\n".join(items))]
    uses = [f"use std::os::raw::{{{', '.join(raw)}}};", ""] if raw else []
    return "\n".join(head + uses + imports + items + tail)


def modules(gamut_h: str, exchange_h: str, link: str) -> tuple[str, str]:
    """The text of src/lib.rs and src/exchange.rs, from the text of gamut.h
    and exchange.h, linking the core by the name `link`."""
    def read(header: str, text: str, expected: list[str]) -> SimpleNamespace:
        try:
            return declarations(text, expected)
        except Refused as e:
            raise Refused(f"{e}; {header} has grown past what this reads") from None

    base = read("gamut.h", gamut_h, DIRECTIVES)
    draft = read("exchange.h", exchange_h, EXCHANGE_DIRECTIVES)
    shared = sorted(draft.used - draft.types)
    for header, unknown in (("gamut.h", base.used - base.types), ("exchange.h", set(shared) - base.types)):
        if unknown:
            refuse(f"{header} uses {', '.join(sorted(unknown))}, which neither it nor what it includes declares")
    if again := [n for n in draft.names if n in base.names]:
        refuse(f"exchange.h declares {', '.join(again)}, which gamut.h declares")

    lib = render(base, link,
                 ["// Generated from include/gamut/gamut.h by generate.py; do not edit.",
                  "//",
                  "// The C interface of the Gamut core, one declaration per function of",
                  "// gamut.h, which documents each.  bijective-gamut is the safe interface.",
                  "",
                  "#![allow(non_camel_case_types)]",
                  ""],
                 [],
                 ["// The draft coupled-study exchange of exchange.h, with the feature",
                  "// exchange, for a core built with GAMUT_EXPERIMENTAL_EXCHANGE=ON.",
                  '#[cfg(feature = "exchange")]',
                  "pub mod exchange;",
                  ""])
    exchange = render(draft, link,
                      ["// Generated from experimental/exchange/include/gamut/exchange.h by generate.py; do not edit.",
                       "//",
                       "// The draft coupled-study exchange (experimental/exchange/SPEC.md), one",
                       "// declaration per function of exchange.h, which documents each.  Its",
                       "// functions are in a core built with GAMUT_EXPERIMENTAL_EXCHANGE=ON, and",
                       "// the draft changes without notice.",
                       ""],
                      [f"use crate::{{{', '.join(shared)}}};", ""] if shared else [],
                      [])
    return lib, exchange


def main() -> None:
    try:
        texts = modules(HEADER.read_text(), EXCHANGE_HEADER.read_text(), link_name(CMAKE.read_text()))
    except Refused as e:
        sys.exit(f"generate.py: {e}")
    targets = [("gamut.h", HERE / "src" / "lib.rs"), ("exchange.h", HERE / "src" / "exchange.rs")]
    if "--check" in sys.argv[1:]:
        stale = [f"rust/gamut-sys/src/{target.name} is not what {header} declares"
                 for (header, target), text in zip(targets, texts)
                 if not target.is_file() or target.read_text() != text]
        if stale:
            sys.exit("; ".join(stale) + ": run rust/gamut-sys/generate.py")
        return
    for (_, target), text in zip(targets, texts):
        target.write_text(text)


if __name__ == "__main__":
    main()
