import pathlib
import unittest


ROOT = pathlib.Path(__file__).resolve().parents[1]


class PlayOnlineLabelSourceTests(unittest.TestCase):
    def setUp(self):
        self.source = (ROOT / "source/boz/boz_resource_overlay.c").read_text(encoding="utf-8")

    def test_only_the_two_label_colors_are_patched(self):
        self.assertIn("BOZ_MENU_SWF_PLAY_ONLINE_COLOR_OFFSET 0x0006730cu", self.source)
        self.assertIn("BOZ_MENU_SWF_PLAY_ONLINE_HTML_COLOR_OFFSET 0x00067355u", self.source)
        self.assertIn("color_original[] = {0xcc, 0xcc, 0xcc, 0xff}", self.source)
        self.assertIn("color_patch[] = {0xff, 0xff, 0xff, 0xff}", self.source)

    def test_patch_applies_without_the_cotd_option(self):
        hook = self.source[self.source.index("void boz_resource_overlay_after_file_read") :]
        self.assertLess(
            hook.index("boz_patch_play_online_label_swf(event);"),
            hook.index("if (boz_cotd_original_cast_enabled())"),
        )

    def test_original_bytes_are_checked_before_writing(self):
        apply = self.source[self.source.index("static void boz_apply_menu_swf_patches(") :]
        self.assertLess(apply.index("memcmp("), apply.index("memcpy("))


if __name__ == "__main__":
    unittest.main()
