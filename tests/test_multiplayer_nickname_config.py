import pathlib
import unittest


ROOT = pathlib.Path(__file__).resolve().parents[1]


class MultiplayerNicknameConfigTests(unittest.TestCase):
    def test_empty_nickname_is_generated_and_appended_when_missing(self):
        host_source = (ROOT / "source/boz/boz_s3e_host.c").read_text(encoding="utf-8")

        self.assertEqual(host_source.count('"multiplayer_nickname=\\n"'), 2)
        self.assertIn(
            '"# multiplayer_nickname: min 3 characters, max 31; letters, numbers, dashes, and underscores only\\n"',
            host_source,
        )
        self.assertIn("config_has_multiplayer_nickname", host_source)
        self.assertIn("static char multiplayer_nickname[32];", host_source)
        self.assertIn('strcasecmp(key, "multiplayer_nickname") == 0', host_source)
        self.assertIn("const char *boz_s3e_multiplayer_nickname(void)", host_source)

    def test_nickname_validation_is_client_side_and_falls_back_silently(self):
        host_source = (ROOT / "source/boz/boz_s3e_host.c").read_text(encoding="utf-8")
        patch_source = (ROOT / "source/boz/boz_game_patches.c").read_text(encoding="utf-8")
        server_source = (ROOT / "tools/boz_multiplayer_server/server.go").read_text(encoding="utf-8")
        readme = (ROOT / "README.md").read_text(encoding="utf-8")

        self.assertIn("if (length < 3 || length > 31)", host_source)
        self.assertIn("if (strlen(value_text) < sizeof(multiplayer_nickname))", host_source)
        self.assertIn("multiplayer_nickname[0] = '\\0';", host_source)
        self.assertIn("multiplayer_nickname_character_is_allowed", host_source)
        self.assertIn("character == '-' || character == '_'", host_source)
        self.assertIn('string_contains_case(nickname, "noname")', host_source)
        self.assertIn('string_contains_case(nickname, "n0name")', host_source)
        self.assertIn(
            'return multiplayer_nickname_is_valid(multiplayer_nickname) ? multiplayer_nickname : "";',
            host_source,
        )
        self.assertIn("if (!nickname || !nickname[0])", patch_source)
        self.assertNotIn("devnoname120", server_source)
        self.assertIn("3-31 letters, numbers, dashes, or underscores", readme)
        self.assertIn("Names containing `noname` or `n0name` are also ignored", readme)
        self.assertNotIn("accepts up to 31 bytes", readme)

    def test_devnoname120_override_is_checked_but_not_generated(self):
        host_source = (ROOT / "source/boz/boz_s3e_host.c").read_text(encoding="utf-8")

        self.assertIn('strcasecmp(key, "devnoname120") == 0', host_source)
        self.assertIn('devnoname120_enabled = strcmp(value_text, "1") == 0;', host_source)
        self.assertIn("!devnoname120_enabled", host_source)
        self.assertNotIn('"devnoname120=1\\n"', host_source)
        self.assertNotIn("config_has_devnoname120", host_source)

    def test_hook_changes_only_lobby_identity(self):
        patch_source = (ROOT / "source/boz/boz_game_patches.c").read_text(encoding="utf-8")

        self.assertIn("#define BOZ_GAME_NETWORK_NAME_SET_SETUP_ADDR 0x4A18E464u", patch_source)
        self.assertIn("#define BOZ_GAME_NETWORK_NAME_GET_LOBBY_ADDR 0x4A0CAAC0u", patch_source)
        self.assertIn("#define BOZ_GAME_NETWORK_NAME_SET_CONTINUE_ADDR 0x4A18E46Cu", patch_source)
        self.assertIn("if (!nickname || !nickname[0])", patch_source)
        self.assertIn("0xf73c4605u", patch_source)
        self.assertIn("0x4621fb2bu", patch_source)
        self.assertIn("boz_multiplayer_lobby_nickname_hook", patch_source)
        self.assertNotIn("BOZ_CREATE_ROOM_PLAYER_NAME", patch_source)
        self.assertNotIn("boz_multiplayer_descriptor_nickname_hook", patch_source)
        self.assertNotIn("#define BOZ_GUEST_STRCPY_ADDR", patch_source)


if __name__ == "__main__":
    unittest.main()
