import pathlib
import unittest


ROOT = pathlib.Path(__file__).resolve().parents[1]


class MipmapPolicySourceTests(unittest.TestCase):
    def test_mipmaps_are_unconditionally_disabled(self):
        cmake = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
        source = (ROOT / "source/boz/boz_gl.c").read_text(encoding="utf-8")

        self.assertNotIn("BOZ_ENABLE_MIPMAPS", cmake)
        self.assertNotIn("BOZ_ENABLE_MIPMAPS", source)
        self.assertGreaterEqual(source.count("if (level != 0) {\n    return;\n  }"), 2)
        self.assertIn(
            "void boz_glGenerateMipmap(GLenum target) {\n  (void)target;\n}",
            source,
        )

    def test_msaa_mode_is_a_runtime_config_option(self):
        cmake = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
        host = (ROOT / "source/boz/boz_s3e_host.c").read_text(encoding="utf-8")
        msaa = (ROOT / "source/boz/boz_msaa_config.c").read_text(encoding="utf-8")
        runtime = (ROOT / "source/boz/boz_runtime.c").read_text(encoding="utf-8")
        glutil = (ROOT / "source/utils/glutil.c").read_text(encoding="utf-8")
        readme = (ROOT / "README.md").read_text(encoding="utf-8")

        self.assertIn("source/boz/boz_msaa_config.c", cmake)
        self.assertNotIn("BOZ_MSAA_MODE", cmake)
        self.assertEqual(host.count('"# msaa possible values: none, 2x, 4x\\n"'), 2)
        self.assertEqual(host.count('"msaa=4x\\n"'), 2)
        self.assertIn("config_has_msaa", host)
        self.assertIn("boz_msaa_config_reset_config();", host)
        self.assertIn("boz_msaa_config_parse_config_entry(key, value_text)", host)
        self.assertIn("control_config_msaa_value_is_valid", host)
        self.assertIn("found_invalid_msaa", host)
        self.assertIn("write_default_msaa_line", host)
        self.assertIn('fputs("msaa=4x", output)', host)
        self.assertIn("static SceGxmMultisampleMode boz_msaa_mode = SCE_GXM_MULTISAMPLE_4X;", msaa)
        self.assertIn("!value_text || !value_text[0]", msaa)
        self.assertIn('strcasecmp(value_text, "none")', msaa)
        self.assertIn('strcasecmp(value_text, "2x")', msaa)
        self.assertIn('strcasecmp(value_text, "4x")', msaa)
        self.assertNotIn('strcmp(value_text, "0")', msaa)
        self.assertNotIn('strcmp(value_text, "2")', msaa)
        self.assertNotIn('strcmp(value_text, "4")', msaa)
        self.assertGreaterEqual(msaa.count("boz_msaa_mode = SCE_GXM_MULTISAMPLE_4X;"), 3)
        self.assertIn("boz_msaa_config_get_mode());", glutil)
        self.assertLess(runtime.index("boz_s3e_load_control_config();"), runtime.index("gl_init();"))
        self.assertIn("# msaa possible values: none, 2x, 4x\nmsaa=4x", readme)
        self.assertIn("empty or invalid value is rewritten to `msaa=4x` at startup", readme)


if __name__ == "__main__":
    unittest.main()
