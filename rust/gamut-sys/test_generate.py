"""Holds generate.py to the headers it reads and to what it refuses.

    python3 rust/gamut-sys/test_generate.py
"""
import importlib.util
import pathlib
import unittest

HERE = pathlib.Path(__file__).resolve().parent
_spec = importlib.util.spec_from_file_location("generate", HERE / "generate.py")
generate = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(generate)
GAMUT_H = generate.HEADER.read_text()
EXCHANGE_H = generate.EXCHANGE_HEADER.read_text()
STUDY_H = generate.STUDY_HEADER.read_text()
LINK = generate.link_name(generate.CMAKE.read_text())
OPAQUE = "typedef struct gamut_exchange gamut_exchange;"


def edited(text: str, old: str, new: str) -> str:
    assert old in text, old
    return text.replace(old, new, 1)


class Generate(unittest.TestCase):
    def refused(self, what: str, gamut_h: str = GAMUT_H, exchange_h: str = EXCHANGE_H,
                study_h: str = STUDY_H) -> None:
        with self.assertRaises(generate.Refused) as caught:
            generate.modules(gamut_h, exchange_h, study_h, LINK)
        self.assertIn(what, str(caught.exception))

    def test_link_name(self):
        # The library file is named for its major version, so crates of
        # another major version cannot link it.
        self.assertEqual(LINK, "gamut3")
        for module in generate.modules(GAMUT_H, EXCHANGE_H, STUDY_H, LINK):
            self.assertIn('#[link(name = "gamut3")]\nextern "C" {', module)
            self.assertNotIn('#[link(name = "gamut")]', module)
        with self.assertRaises(generate.Refused):
            generate.link_name("project(gamut LANGUAGES C CXX)")

    def test_headers(self):
        lib, exchange, study = generate.modules(GAMUT_H, EXCHANGE_H, STUDY_H, LINK)
        # The exchange is always declared: no feature or build option gates it.
        self.assertIn("\npub mod exchange;\n", lib)
        self.assertTrue(lib.endswith("\npub mod study;\n"))
        self.assertNotIn("#[cfg(", lib + exchange + study)
        self.assertNotIn("gamut_exchange", lib)
        # gamut.h's types are imported, never declared a second time.
        self.assertIn("use crate::{gamut_error, gamut_strings, gamut_tree};", exchange)
        self.assertNotIn("pub struct gamut_error", exchange)
        self.assertNotIn("pub struct gamut_strings", exchange)
        self.assertNotIn("pub struct gamut_tree", exchange)
        self.assertIn("pub const GAMUT_EXCHANGE_NAME_SIZE: c_int = 256;", exchange)
        self.assertIn("#[derive(Clone, Copy)]\npub struct gamut_exchange_note {", exchange)
        self.assertIn("    pub type_: *const c_char,", exchange)
        self.assertIn("    pub fn gamut_exchange_contract_view(c: *const gamut_exchange_contract, "
                      "out: *mut *const gamut_exchange_contract_spec, err: *mut gamut_error) -> c_int;",
                      exchange)

        # study.h's own types are declared, and those of both others imported.
        self.assertIn("use crate::exchange::{gamut_exchange, gamut_exchange_options};\n"
                      "use crate::{gamut_error, gamut_file, gamut_strings, gamut_tree};", study)
        self.assertIn("pub struct gamut_writer {", study)
        self.assertNotIn("pub struct gamut_exchange {", study)

    def test_a_tag_other_than_the_name(self):
        self.refused("the struct gamut_exchange_notes named gamut_exchange_note", exchange_h=edited(
            EXCHANGE_H, "typedef struct gamut_exchange_note {", "typedef struct gamut_exchange_notes {"))

    def test_declarations_inside_conditional_blocks(self):
        self.refused("inside #ifdef __cplusplus", exchange_h=edited(
            EXCHANGE_H, '#ifdef __cplusplus\nextern "C" {\n',
            '#ifdef __cplusplus\nextern "C" {\nGAMUT_API int gamut_exchange_extra(void);\n'))
        self.refused("inside #ifdef GAMUT_EXTRA", exchange_h=edited(
            EXCHANGE_H, OPAQUE, "#ifdef GAMUT_EXTRA\nGAMUT_API int gamut_exchange_extra(void);\n#endif\n" + OPAQUE))
        self.refused("inside #if defined(GAMUT_BUILDING)", gamut_h=edited(
            GAMUT_H, "#    define GAMUT_API __declspec(dllimport)\n",
            "#    define GAMUT_API __declspec(dllimport)\nGAMUT_API int gamut_extra(void);\n"))

    def test_other_preprocessor_lines(self):
        self.refused("preprocessor lines other than its own: #pragma once",
                     exchange_h=edited(EXCHANGE_H, OPAQUE, "#pragma once\n" + OPAQUE))
        self.refused("preprocessor lines other than its own: #define GAMUT_EXCHANGE_NAME_SIZE 0400",
                     exchange_h=edited(EXCHANGE_H, "NAME_SIZE 256", "NAME_SIZE 0400"))

    def test_constants(self):
        self.refused("(a decimal int is read)",
                     exchange_h=edited(EXCHANGE_H, "TEXT_SIZE 65536", "TEXT_SIZE 4294967296"))
        self.refused("the constant GAMUT_EXCHANGE_NAME_SIZE in a declaration", exchange_h=edited(
            EXCHANGE_H, "identify(const char* path,", "identify(const char* GAMUT_EXCHANGE_NAME_SIZE,"))

    def test_types(self):
        self.refused("no Rust type for 'long'",
                     exchange_h=edited(EXCHANGE_H, "identify(const char* path, int* reader,",
                                       "identify(const char* path, long* reader,"))
        self.refused("exchange.h uses gamut_forest",
                     exchange_h=edited(EXCHANGE_H, "const gamut_tree* numbers;", "const gamut_forest* numbers;"))
        self.refused("exchange.h declares gamut_tree, which gamut.h declares",
                     exchange_h=edited(EXCHANGE_H, OPAQUE, "typedef struct gamut_tree gamut_tree;\n" + OPAQUE))
        self.refused("study.h uses gamut_forest",
                     study_h=edited(STUDY_H, "const gamut_tree* notes,", "const gamut_forest* notes,"))
        self.refused("study.h declares gamut_exchange, which a header that it includes declares",
                     study_h=edited(STUDY_H, "typedef struct gamut_study gamut_study;",
                                    OPAQUE + "\ntypedef struct gamut_study gamut_study;"))


if __name__ == "__main__":
    unittest.main()
