import pathlib
import unittest


ROOT = pathlib.Path(__file__).resolve().parents[1]


def read_source(relative_path):
    return (ROOT / relative_path).read_text(encoding="utf-8")


class OnscreenJoystickConfigTests(unittest.TestCase):
    def test_xperia_controls_are_generated_and_appended_with_enabled_default(self):
        host_source = read_source("source/boz/boz_s3e_host.c")

        self.assertEqual(host_source.count('"xperia_play_controls=1\\n"'), 2)
        self.assertIn("static int config_has_xperia_play_controls = 0;", host_source)
        self.assertIn("config_has_xperia_play_controls = 1;", host_source)
        self.assertIn("if (!config_has_xperia_play_controls)", host_source)

    def test_setting_is_generated_and_appended_with_enabled_default(self):
        host_source = read_source("source/boz/boz_s3e_host.c")

        self.assertEqual(host_source.count('"hide_onscreen_joysticks=1\\n"'), 2)
        self.assertIn("static int hide_onscreen_joysticks = 1;", host_source)
        self.assertIn("static int config_has_hide_onscreen_joysticks = 0;", host_source)
        self.assertIn('strcasecmp(key, "hide_onscreen_joysticks") == 0', host_source)
        self.assertIn("config_has_hide_onscreen_joysticks = 1;", host_source)
        self.assertIn("if (!config_has_hide_onscreen_joysticks)", host_source)

    def test_zero_disables_only_the_joystick_texture_patch(self):
        host_source = read_source("source/boz/boz_s3e_host.c")
        host_header = read_source("source/boz/boz_s3e_host.h")
        overlay_source = read_source("source/boz/boz_resource_overlay.c")
        runtime_source = read_source("source/boz/boz_runtime.c")

        self.assertIn(
            'strcasecmp(key, "hide_onscreen_joysticks") == 0 && parse_int_literal(value_text, &value)',
            host_source,
        )
        self.assertIn("hide_onscreen_joysticks = value;", host_source)
        self.assertIn(
            ".after_file_read = boz_resource_overlay_after_file_read,",
            host_source,
        )
        self.assertNotIn("boz_host.after_file_read = hide_onscreen_joysticks", host_source)
        self.assertIn("int boz_s3e_hide_onscreen_joysticks_enabled(void)", host_source)
        self.assertIn("int boz_s3e_hide_onscreen_joysticks_enabled(void);", host_header)
        self.assertIn("!boz_s3e_hide_onscreen_joysticks_enabled()", overlay_source)
        self.assertLess(
            runtime_source.index("boz_s3e_load_control_config();"),
            runtime_source.index("s3e_vita_init(boz_s3e_host(), boz_module.config_text);"),
        )

    def test_documentation_explains_enabled_and_disabled_values(self):
        readme = read_source("README.md")

        self.assertIn("hide_onscreen_joysticks=1", readme)
        self.assertIn("hide_onscreen_joysticks=0", readme)
        self.assertIn("disables the file-read texture patch", readme)


if __name__ == "__main__":
    unittest.main()
