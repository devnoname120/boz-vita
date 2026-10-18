import pathlib
import unittest


ROOT = pathlib.Path(__file__).resolve().parents[1]


def read_source(relative: str) -> str:
    return (ROOT / relative).read_text(encoding="utf-8")


class ConsoleTxtSourceTests(unittest.TestCase):
    def test_existing_console_txt_overrides_are_always_enabled(self):
        cmake = read_source("CMakeLists.txt")
        source = read_source("source/boz/boz_console_config.c")

        self.assertNotIn("BOZ_ENABLE_CONSOLE_TXT", cmake)
        self.assertNotIn("BOZ_ENABLE_CONSOLE_TXT", source)
        self.assertIn("BozConsoleTextResult text_result = boz_read_console_text(&text, &text_size);", source)

    def test_console_txt_is_read_only_and_never_generated(self):
        source = read_source("source/boz/boz_console_config.c")

        self.assertIn('fopen(BOZ_CONSOLE_TEXT_PATH, "rb")', source)
        self.assertNotIn('fopen(BOZ_CONSOLE_TEXT_PATH, "wb")', source)
        self.assertNotIn("boz_write_console_text", source)
        self.assertNotIn("boz_console_binary_to_text(", source)

    def test_missing_console_txt_uses_the_bundled_console_database(self):
        source = read_source("source/boz/boz_console_config.c")

        self.assertIn(
            "if (text_result == BOZ_CONSOLE_TEXT_MISSING) {\n"
            "    return BOZ_CONSOLE_PREPARE_NO_OVERRIDE;\n"
            "  }",
            source,
        )
        self.assertIn(
            "case BOZ_CONSOLE_PREPARE_NO_OVERRIDE:\n"
            "    return boz_console_serialise_database(console, 1);",
            source,
        )

    def test_existing_console_txt_still_uses_the_binary_overlay(self):
        source = read_source("source/boz/boz_console_config.c")

        self.assertIn("boz_console_text_to_binary(", source)
        self.assertIn('s3e_vita_set_file_read_overlay("console.bin", generated, generated_size);', source)


if __name__ == "__main__":
    unittest.main()
