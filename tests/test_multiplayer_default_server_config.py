import pathlib
import unittest


ROOT = pathlib.Path(__file__).resolve().parents[1]


class MultiplayerDefaultServerConfigTests(unittest.TestCase):
    def test_default_server_is_generated_and_loaded(self):
        host_source = (ROOT / "source/boz/boz_s3e_host.c").read_text(encoding="utf-8")

        self.assertIn('#define BOZ_DEFAULT_MULTIPLAYER_SERVER "boz-online.xubi.org"', host_source)
        self.assertIn('"multiplayer_server=boz-online.xubi.org\\n"', host_source)
        self.assertIn('fprintf(fp, "multiplayer_server=%s\\n", BOZ_DEFAULT_MULTIPLAYER_SERVER);', host_source)
        self.assertIn('if (value_text[0]) {\n      snprintf(multiplayer_server, sizeof(multiplayer_server), "%s", value_text);', host_source)

    def test_blank_server_entry_is_replaced_without_overwriting_a_nonblank_value(self):
        host_source = (ROOT / "source/boz/boz_s3e_host.c").read_text(encoding="utf-8")

        self.assertIn("static int control_config_line_has_blank_value(", host_source)
        self.assertIn(
            'fprintf(output, "multiplayer_server=%s", BOZ_DEFAULT_MULTIPLAYER_SERVER)',
            host_source,
        )
        self.assertIn("int replace_blank_server = found_blank_server && !found_nonblank_server;", host_source)
        self.assertIn(
            "normalize_control_config_entries();\n"
            '  FILE *fp = fopen(BOZ_CONFIG_PATH, "rb");',
            host_source,
        )

    def test_obsolete_multiplayer_proxy_setting_is_deleted_instead_of_defaulted(self):
        host_source = (ROOT / "source/boz/boz_s3e_host.c").read_text(encoding="utf-8")

        self.assertNotIn('"multiplayer_proxy=0\\n"', host_source)
        self.assertIn('static const char obsolete_key[] = "multiplayer_proxy";', host_source)
        self.assertIn("control_config_line_has_key", host_source)
        self.assertIn(
            "normalize_control_config_entries();\n"
            '  FILE *fp = fopen(BOZ_CONFIG_PATH, "rb");',
            host_source,
        )
        self.assertIn("rename(temporary_path, BOZ_CONFIG_PATH)", host_source)
        self.assertNotIn("config_has_multiplayer_proxy", host_source)
        self.assertNotIn("udp_proxy_enabled", host_source)


if __name__ == "__main__":
    unittest.main()
