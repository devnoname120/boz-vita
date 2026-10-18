import pathlib
import unittest


ROOT = pathlib.Path(__file__).resolve().parents[1]


def read_source(relative_path):
    return (ROOT / relative_path).read_text(encoding="utf-8")


class GammaConfigSourceTests(unittest.TestCase):
    def test_gamma_is_generated_and_requires_percentage_syntax(self):
        gamma_source = read_source("source/boz/boz_gamma_config.c")
        host_source = read_source("source/boz/boz_s3e_host.c")

        self.assertIn('strcasecmp(key, "display_gamma")', gamma_source)
        self.assertIn("if (*end != '%')", gamma_source)
        self.assertIn("parsed.value < 0.0f || parsed.value > 100.0f", gamma_source)
        self.assertIn("BOZ_GAMMA_NEUTRAL_PERCENT 50.0f", gamma_source)
        self.assertIn("boz_gamma_config_reset_config();", host_source)
        self.assertIn("boz_gamma_config_parse_config_entry(key, value_text)", host_source)
        self.assertEqual(host_source.count('"display_gamma=50%\\n"'), 2)
        self.assertIn("config_has_display_gamma", host_source)
        self.assertNotIn('"gamma=50%\\n"', host_source)
        self.assertNotIn("screen_gamma", host_source)
        self.assertNotIn("boz_gamma_configured", gamma_source)

    def test_gamma_overrides_the_native_saved_brightness_conversion(self):
        cmake_source = read_source("CMakeLists.txt")
        patch_source = read_source("source/boz/boz_game_patches.c")
        gamma_source = read_source("source/boz/boz_gamma_config.c")

        self.assertIn("source/boz/boz_gamma_config.c", cmake_source)
        self.assertIn('#include "boz/boz_gamma_config.h"', patch_source)
        self.assertIn("boz_gamma_config_install_runtime();", patch_source)
        self.assertIn("#define BOZ_BRIGHTNESS_TO_STEP_ADDR 0x4A189BECu", gamma_source)
        self.assertIn("boz_gamma_brightness_to_step_hook", gamma_source)
        self.assertIn("15.0f - brightness * 10.0f", gamma_source)
        self.assertIn("20.0f - brightness * 20.0f", gamma_source)
        self.assertIn("memcmp((const void *)target, expected, sizeof(expected))", gamma_source)

    def test_gamma_percentage_is_documented(self):
        readme = read_source("README.md")

        self.assertIn("display_gamma=50%", readme)
        self.assertIn("`0%` is the darkest native setting", readme)
        self.assertIn("`50%` is the unmodified default", readme)
        self.assertIn("`100%`", readme)
        self.assertIn("include the", readme)
        self.assertIn("automatically", readme)


if __name__ == "__main__":
    unittest.main()
