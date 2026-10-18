import pathlib
import unittest


ROOT = pathlib.Path(__file__).resolve().parents[1]


def read_source(relative_path):
    return (ROOT / relative_path).read_text(encoding="utf-8")


class MultiplayerSoloCountdownSourceTests(unittest.TestCase):
    def test_disabled_default_is_generated_and_appended_when_missing(self):
        host_source = read_source("source/boz/boz_s3e_host.c")

        self.assertEqual(
            host_source.count('"multiplayer_solo_countdown_enabled=0\\n"'),
            2,
        )
        self.assertIn("config_has_multiplayer_solo_countdown_enabled", host_source)
        self.assertIn("boz_multiplayer_lobby_reset_config();", host_source)
        self.assertIn(
            "boz_multiplayer_lobby_parse_config_entry(key, value_text)", host_source
        )

    def test_config_uses_only_the_new_numeric_boolean(self):
        host_source = read_source("source/boz/boz_s3e_host.c")
        lobby_source = read_source("source/boz/boz_multiplayer_lobby.c")
        readme = read_source("README.md")
        combined = host_source + lobby_source + readme

        self.assertIn('strcasecmp(key, "multiplayer_solo_countdown_enabled")', lobby_source)
        self.assertIn('strcmp(value_text, "1") == 0', lobby_source)
        self.assertIn("multiplayer_solo_countdown_enabled = 0;", lobby_source)
        self.assertNotIn("multiplayer_lobby_solo_countdown", combined)
        self.assertNotIn("multiplayer_lobby_solo_countdown_seconds", combined)
        self.assertNotIn("SOLO_DEFAULT_SECONDS", combined)
        self.assertNotIn("SOLO_MAX_SECONDS", combined)

    def test_runtime_patch_is_disabled_unless_requested(self):
        cmake_source = read_source("CMakeLists.txt")
        patch_source = read_source("source/boz/boz_game_patches.c")
        lobby_source = read_source("source/boz/boz_multiplayer_lobby.c")

        self.assertIn("source/boz/boz_multiplayer_lobby.c", cmake_source)
        self.assertIn('#include "boz/boz_multiplayer_lobby.h"', patch_source)
        self.assertIn("boz_multiplayer_lobby_install_runtime();", patch_source)
        self.assertIn(
            "if (!multiplayer_solo_countdown_enabled || multiplayer_lobby_patch_installed)",
            lobby_source,
        )

    def test_enabled_mode_changes_only_the_two_stock_player_count_gates(self):
        lobby_source = read_source("source/boz/boz_multiplayer_lobby.c")

        self.assertIn(
            "#define BOZ_MULTIPLAYER_LOBBY_SOLO_INIT_COMPARE_ADDR 0x4A1860EEu",
            lobby_source,
        )
        self.assertIn(
            "#define BOZ_MULTIPLAYER_LOBBY_SOLO_CANCEL_COMPARE_ADDR 0x4A1861A2u",
            lobby_source,
        )
        self.assertIn("static const uint16_t expected_compare = 0x2801u;", lobby_source)
        self.assertIn("static const uint16_t replacement_compare = 0x2800u;", lobby_source)
        self.assertNotIn("RESET_COUNTDOWN_ADDR", lobby_source)
        self.assertNotIn("write_thumb_trampoline", lobby_source)
        self.assertNotIn("reset_countdown_hook", lobby_source)
        self.assertNotIn("countdown_ms", lobby_source)

    def test_frontend_clock_is_not_patched(self):
        overlay_source = read_source("source/boz/boz_resource_overlay.c")
        readme = read_source("README.md")

        self.assertNotIn("boz_patch_multiplayer_countdown_swf", overlay_source)
        self.assertNotIn("boz_menu_swf_countdown", overlay_source)
        self.assertNotIn("BOZ_MENU_SWF_COUNTDOWN", overlay_source)
        self.assertNotIn("bozTimerText", overlay_source)
        self.assertNotIn("terms_of_use", overlay_source)
        self.assertNotIn("two-digit display", readme)
        self.assertIn("game's normal countdown duration and clock", readme)


if __name__ == "__main__":
    unittest.main()
