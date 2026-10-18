import pathlib
import unittest


ROOT = pathlib.Path(__file__).resolve().parents[1]


def read_source(relative_path):
    return (ROOT / relative_path).read_text(encoding="utf-8")


class CheatsSourceTests(unittest.TestCase):
    def test_developer_cheats_are_parsed_but_never_generated(self):
        cheat_source = read_source("source/boz/boz_cheats.c")
        host_source = read_source("source/boz/boz_s3e_host.c")

        for key in (
            "infinite_health",
            "infinite_damage",
            "infinite_stamina",
            "infinite_points",
            "infinite_ammo",
            "jesus_mode",
            "ops_god_mode",
            "ops_many_lives",
            "ops_infinite_bomb_boost",
            "free_fly",
            "run_speed_factor",
        ):
            self.assertIn(f'"{key}"', cheat_source)
            self.assertNotIn(key, host_source)

        self.assertIn("boz_cheats_parse_config_entry(key, value_text);", host_source)
        self.assertNotIn('strcasecmp(key, "god_mode")', cheat_source)
        self.assertNotIn('strcasecmp(key, "many_lives")', cheat_source)
        self.assertNotIn('strcasecmp(key, "infinite_bomb_boost")', cheat_source)
        self.assertNotIn('strcasecmp(key, "do_god_mode")', cheat_source)
        self.assertNotIn('strcasecmp(key, "do_many_lives")', cheat_source)
        self.assertNotIn('strcasecmp(key, "do_infinite_bomb_boost")', cheat_source)
        self.assertIn("run_speed_factor = 1.0f;", cheat_source)
        self.assertIn("strtof(text, &end)", cheat_source)
        self.assertIn("(parsed.bits & 0x7f800000u) == 0x7f800000u", cheat_source)

    def test_developer_cheats_require_devnoname120(self):
        host_source = read_source("source/boz/boz_s3e_host.c")

        self.assertIn('strcasecmp(key, "devnoname120") == 0', host_source)
        self.assertIn('devnoname120_enabled = strcmp(value_text, "1") == 0;', host_source)
        self.assertIn(
            "fclose(fp);\n"
            "  if (!devnoname120_enabled) {\n"
            "    boz_cheats_reset_config();\n"
            "  }\n"
            "  append_missing_config_defaults();",
            host_source,
        )
        self.assertNotIn('"devnoname120=1\\n"', host_source)

    def test_each_cheat_is_wired_to_an_independent_runtime_patch(self):
        cheat_source = read_source("source/boz/boz_cheats.c")

        self.assertIn("#define BOZ_PLAYER_HEALTH_UNLIMITED_READ_ADDR 0x4A1D5C00u", cheat_source)
        self.assertIn("#define BOZ_HEALTH_DECREASE_APPLY_ADDR 0x4A19A564u", cheat_source)
        self.assertIn("#define BOZ_WEAPON_UNLIMITED_AMMO_READ_ADDR 0x4A21B640u", cheat_source)
        self.assertIn("#define BOZ_GRENADE_UNLIMITED_AMMO_READ_ADDR 0x4A22170Au", cheat_source)
        self.assertIn("#define BOZ_WATER_MOVE_FIXED_READ_ADDR 0x4A1D943Cu", cheat_source)
        self.assertIn("#define BOZ_DEAD_OPS_PERSISTENT_STORAGE_CTOR_TAIL_ADDR 0x4A14F898u", cheat_source)
        self.assertIn("#define BOZ_PLAYER_FREE_FLY_INIT_TAIL_ADDR 0x4A1DDCD8u", cheat_source)
        self.assertIn("#define BOZ_PLAYER_STAMINA_UNLIMITED_READ_ADDR 0x4A1DA822u", cheat_source)
        self.assertIn("#define BOZ_PLAYER_RUN_SPEED_APPLY_ADDR 0x4A1DACE8u", cheat_source)
        self.assertIn('"movw r6, #0xfffe\\n"', cheat_source)
        self.assertIn('"movt r6, #0x7fff\\n"', cheat_source)
        self.assertNotIn('"rsb.w r7, r1, r11\\n"', cheat_source)
        self.assertIn("boz_cheats_install_infinite_health();", cheat_source)
        self.assertIn("boz_cheats_install_infinite_damage();", cheat_source)
        self.assertIn("boz_cheats_install_infinite_stamina();", cheat_source)
        self.assertIn("boz_cheats_install_infinite_ammo();", cheat_source)
        self.assertIn("boz_cheats_install_jesus_mode();", cheat_source)
        self.assertIn("boz_cheats_install_dead_ops_options();", cheat_source)
        self.assertIn("boz_cheats_install_free_fly();", cheat_source)
        self.assertIn("boz_cheats_install_run_speed_factor();", cheat_source)
        self.assertIn("boz_player_free_fly_queue_or_activate", cheat_source)
        self.assertIn("boz_cheats_on_player_controller_ready", cheat_source)
        self.assertIn("BOZ_PLAYER_CONTROLLER_TRANSFORM_OFFSET", cheat_source)
        self.assertIn("boz_cheats_on_player_controller_ready(controller);", read_source("source/boz/boz_camera_interpolation.c"))
        self.assertIn("if ((target & 3u) != 0u)", cheat_source)
        self.assertIn("0xe8bdb00eu", cheat_source)
        self.assertIn("0xbf0087f0u", cheat_source)


    def test_documentation_marks_cheats_as_developer_only(self):
        readme = read_source("README.md")

        self.assertIn("devnoname120=1", readme)
        self.assertIn("infinite_health=1", readme)
        self.assertIn("infinite_damage=1", readme)
        self.assertIn("infinite_stamina=1", readme)
        self.assertIn("infinite_points=1", readme)
        self.assertIn("infinite_ammo=1", readme)
        self.assertIn("jesus_mode=1", readme)
        self.assertIn("ops_god_mode=1", readme)
        self.assertIn("ops_many_lives=1", readme)
        self.assertIn("ops_infinite_bomb_boost=1", readme)
        self.assertIn("free_fly=1", readme)
        self.assertIn("run_speed_factor=1.5", readme)
        self.assertIn("ignored unless", readme)
        self.assertIn("never generated or appended", " ".join(readme.split()))


if __name__ == "__main__":
    unittest.main()
