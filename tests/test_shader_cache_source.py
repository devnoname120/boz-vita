import pathlib
import re
import unittest


ROOT = pathlib.Path(__file__).resolve().parents[1]


def read_source(relative: str) -> str:
    return (ROOT / relative).read_text(encoding="utf-8")


class ShaderCacheSourceTests(unittest.TestCase):
    def test_boz_uses_its_cache_tree_as_the_vitagl_shader_cache_root(self):
        paths = read_source("source/boz/boz_paths.h")
        glutil = read_source("source/utils/glutil.c")

        self.assertIn('#define BOZ_SHADER_CACHE_ROOT_PATH BOZ_CACHE_PATH "shaders"', paths)
        self.assertIn("vglSetShaderCachePath(BOZ_SHADER_CACHE_ROOT_PATH);", glutil)
        self.assertLess(
            glutil.index("vglSetShaderCachePath(BOZ_SHADER_CACHE_ROOT_PATH);"),
            glutil.index("vglInitWithCustomSizes("),
        )

    def test_custom_vitagl_shader_cache_path_is_not_scoped_by_titleid(self):
        vitagl = read_source("vitagl/source/vgl.c")

        self.assertRegex(
            vitagl,
            re.compile(
                r'if \(!shader_cache_root\[0\]\)\s*\{?\s*'
                r'sprintf\(shader_cache_root, "ux0:data/shader_cache/%s", titleid\);'
            ),
        )
        self.assertIn(
            'sprintf(vgl_shader_cache_path, "%s/v%d", shader_cache_root, SHADER_CACHE_MAGIC);',
            vitagl,
        )
        self.assertNotIn(
            'sprintf(vgl_shader_cache_path, "%s/%s',
            vitagl,
        )

    def test_legacy_title_shader_cache_is_removed_recursively(self):
        paths = read_source("source/boz/boz_paths.h")
        glutil = read_source("source/utils/glutil.c")

        self.assertIn(
            '#define BOZ_LEGACY_SHADER_CACHE_PATH "ux0:data/shader_cache/BOZ000001"',
            paths,
        )
        self.assertIn("remove_directory_tree(child_path)", glutil)
        self.assertIn("sceIoRemove(child_path)", glutil)
        self.assertIn("sceIoRmdir(path)", glutil)
        self.assertIn("remove_directory_tree(BOZ_LEGACY_SHADER_CACHE_PATH)", glutil)

    def test_boz_fixed_attribute_converter_is_the_only_path(self):
        cmake = read_source("CMakeLists.txt")
        boz_gl = read_source("source/boz/boz_gl.c")

        self.assertNotIn("HAVE_FIXED_ATTRIBUTES=1", cmake)
        self.assertNotIn("BOZ_GL_FIXED_CPU_CONVERTER", cmake)
        self.assertNotIn("BOZ_GL_FIXED_CPU_CONVERTER", boz_gl)
        self.assertIn("typedef struct BozShaderAttribState", boz_gl)
        self.assertIn("typedef struct BozBufferShadow", boz_gl)
        self.assertIn("static int boz_replay_shader_fixed_attribs_for_draw", boz_gl)
        self.assertIn("boz_replace_buffer_shadow(buffer, size, data);", boz_gl)


if __name__ == "__main__":
    unittest.main()
