import pathlib
import unittest


ROOT = pathlib.Path(__file__).resolve().parents[1]


def read_source(relative_path):
    return (ROOT / relative_path).read_text(encoding="utf-8")


class CameraConfigSourceTests(unittest.TestCase):
    def test_camera_config_defaults_are_exposed_in_loader_config(self):
        host_source = read_source("source/boz/boz_s3e_host.c")

        self.assertIn('"camera_fov=50.0\\n"', host_source)
        self.assertIn('"camera_nearClip=50.0\\n"', host_source)
        self.assertIn('"camera_farClip=50000.0\\n"', host_source)
        self.assertIn("boz_camera_config_reset_config();", host_source)
        self.assertIn("boz_camera_config_parse_config_entry(key, value_text)", host_source)
        self.assertIn("config_file_ends_with_newline", host_source)
        self.assertIn("if (!config_file_ends_with_newline)", host_source)
        self.assertNotIn("fputc('\\n', fp);", host_source)

    def test_camera_config_runtime_hook_is_wired_to_known_camera_constructor(self):
        cmake_source = read_source("CMakeLists.txt")
        patch_source = read_source("source/boz/boz_game_patches.c")
        camera_source = read_source("source/boz/boz_camera_config.c")

        self.assertIn("source/boz/boz_camera_config.c", cmake_source)
        self.assertIn('#include "boz/boz_camera_config.h"', patch_source)
        self.assertIn("boz_camera_config_install_runtime();", patch_source)
        self.assertIn("#define BOZ_CISCAMERA_CTOR_TAIL_ADDR 0x4A0B96C4u", camera_source)
        self.assertIn('"str r1, [r4, #0x38]\\n"', camera_source)
        self.assertIn('"str r2, [r4, #0x3C]\\n"', camera_source)
        self.assertIn('"str r3, [r4, #0x40]\\n"', camera_source)
        self.assertIn("#define BOZ_CAMERA_DEFAULT_FOV_BITS 0x42480000u", camera_source)
        self.assertIn("#define BOZ_CAMERA_DEFAULT_NEAR_CLIP_BITS 0x42480000u", camera_source)
        self.assertIn("#define BOZ_CAMERA_DEFAULT_FAR_CLIP_BITS 0x47435000u", camera_source)
        self.assertIn("boz_camera_config_needs_hook()", camera_source)
        self.assertNotIn("fov_probe", camera_source)


if __name__ == "__main__":
    unittest.main()
