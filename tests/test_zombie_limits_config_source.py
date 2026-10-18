import pathlib
import unittest


ROOT = pathlib.Path(__file__).resolve().parents[1]


def read_source(relative_path):
    return (ROOT / relative_path).read_text(encoding="utf-8")


class ZombieLimitsConfigSourceTests(unittest.TestCase):
    def test_generated_and_missing_config_entries_use_named_default(self):
        host_source = read_source("source/boz/boz_s3e_host.c")

        self.assertEqual(host_source.count('"max_active_zombies=default\\n"'), 2)
        self.assertEqual(host_source.count('"max_active_zombies_dead_ops=default\\n"'), 2)
        self.assertNotIn('"max_active_zombies=-1\\n"', host_source)
        self.assertNotIn('"max_active_zombies_dead_ops=-1\\n"', host_source)

    def test_named_default_preserves_native_limits_and_legacy_value(self):
        zombie_source = read_source("source/boz/boz_zombie_limits.c")
        readme = read_source("README.md")

        self.assertIn("#define BOZ_ZOMBIE_LIMIT_USE_GAME_DEFAULT (-1)", zombie_source)
        self.assertIn('strncasecmp(text, "default", 7) == 0', zombie_source)
        self.assertIn("value < BOZ_ZOMBIE_LIMIT_USE_GAME_DEFAULT", zombie_source)
        self.assertIn("max_active_zombies=default", readme)
        self.assertIn("legacy value `-1` remains accepted", readme)


if __name__ == "__main__":
    unittest.main()
