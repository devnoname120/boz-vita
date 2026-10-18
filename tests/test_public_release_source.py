import os
import pathlib
import re
import unittest


ROOT = pathlib.Path(__file__).resolve().parents[1]


def read_source(relative: str) -> str:
    return (ROOT / relative).read_text(encoding="utf-8")


class PublicReleaseSourceTests(unittest.TestCase):
    def test_public_tree_contains_only_approved_markdown(self):
        approved = {
            "README.md",
            "THIRD-PARTY-NOTICES.md",
            "cmake/LgplLibsReadme.md.in",
            "cmake/LgplRelinkReadme.md.in",
            "docs/multiplayer-protocol.md",
            "tools/boz_multiplayer_server/README.md",
            "tools/boz_multiplayer_server/primary/README.md",
            "tools/boz_multiplayer_server/secondary/README.md",
        }
        ignored_directories = {
            ".git",
            ".pytest_cache",
            "__pycache__",
            "build",
            "vitagl",
        }
        discovered = set()

        for directory, subdirectories, filenames in os.walk(ROOT):
            subdirectories[:] = [
                name
                for name in subdirectories
                if name not in ignored_directories
                and not name.startswith("build-")
                and not name.startswith("cmake-build-")
            ]
            base = pathlib.Path(directory)
            for filename in filenames:
                lowercase = filename.lower()
                if lowercase.endswith((".md", ".markdown", ".md.in", ".markdown.in")):
                    discovered.add((base / filename).relative_to(ROOT).as_posix())

        self.assertEqual(discovered, approved)

    def test_project_is_gplv3_only_and_preserves_third_party_notices(self):
        license_text = read_source("LICENSE")
        notices = read_source("THIRD-PARTY-NOTICES.md")

        self.assertIn("GNU GENERAL PUBLIC LICENSE", license_text)
        self.assertIn("Version 3, 29 June 2007", license_text)
        self.assertIn("SPDX-License-Identifier: GPL-3.0-only", read_source("README.md"))
        self.assertIn("MIT License", notices)
        self.assertIn("Volodymyr Atamanenko", notices)

    def test_vitagl_is_the_only_git_submodule(self):
        modules = read_source(".gitmodules")

        self.assertEqual(modules.count("[submodule "), 1)
        self.assertIn('[submodule "vitagl"]', modules)
        self.assertIn("path = vitagl", modules)
        self.assertIn("url = https://github.com/Rinnegatamante/vitaGL.git", modules)

    def test_kubridge_comes_from_the_supported_toolchain(self):
        self.assertFalse((ROOT / "lib" / "kubridge").exists())
        runtime_text = "\n".join(
            path.read_text(encoding="utf-8", errors="ignore")
            for path in (ROOT / "source").rglob("*")
            if path.suffix in {".c", ".cpp", ".h"}
        )
        self.assertIn("#include <kubridge.h>", runtime_text)
        self.assertNotIn("#include <kubridge/kubridge.h>", runtime_text)
        self.assertIn("`kubridge.skprx` installed and loaded", read_source("README.md"))

    def test_runtime_logging_and_diagnostics_are_absent(self):
        removed = (
            "source/utils/logger.c",
            "source/utils/logger.h",
            "source/boz/boz_join_diag.c",
            "source/boz/boz_join_diag.h",
            "source/boz/boz_game_patches_logging.c",
        )
        for relative in removed:
            self.assertFalse((ROOT / relative).exists(), relative)

        forbidden = (
            "utils/logger.h",
            "_log_print(",
            "logger_set_file_path(",
            "BOZ_DISABLE_LOGGING",
            "DEBUG_BOZ_LOADER",
            "DEBUG_OPENGL",
            "BOZ_PRESENTATION_TRACE",
            "BOZ_JOIN_DIAGNOSTICS",
            "BOZ_NET_DIAG",
            "BOZ_NETWORK_DIAGNOSTICS",
            "BOZ_INPUT_DIAG",
            "BOZ_DOWNLOAD_DIAG",
            "BOZ_ACTION_DIAG",
            "BOZ_ENABLE_EXCEPTION_TRACE",
            "BOZ_VOICE_TEST_TONE",
            "BOZ_TRACE_ALL_FRONT_TOUCHES",
            "BOZ_TRACE_IWUI_DISPATCH",
            "BOZ_TRACE_UNSAFE_GUEST_READS",
            "loader.log",
            "loader logs",
        )
        runtime_text = "\n".join(
            path.read_text(encoding="utf-8", errors="ignore")
            for path in (ROOT / "source").rglob("*")
            if path.suffix in {".c", ".cpp", ".h", ".inc"}
        )
        cmake = read_source("CMakeLists.txt")
        readme = read_source("README.md")
        for token in forbidden:
            self.assertNotIn(token, runtime_text, token)
            self.assertNotIn(token, cmake, token)
            self.assertNotIn(token, readme, token)

        for logger in ("l_debug", "l_info", "l_warn", "l_error", "l_fatal", "l_success", "l_wait"):
            self.assertIsNone(re.search(rf"\b{logger}\s*\(", runtime_text), logger)

        compat = read_source("source/marmalade/s3e_compat.c")
        self.assertNotIn("debug_trace_enabled", compat)
        self.assertNotIn("debug_assert_enabled", compat)
        self.assertIn(
            """case S3E_DEBUG_TRACE_ENABLED:
  case S3E_DEBUG_ASSERT_ENABLED:
  case S3E_DEBUG_AVAILABLE:
    return 0;""",
            compat,
        )

    def test_build_has_one_supported_runtime_path(self):
        cmake = read_source("CMakeLists.txt")
        runtime_text = "\n".join(
            path.read_text(encoding="utf-8", errors="ignore")
            for path in (ROOT / "source").rglob("*")
            if path.suffix in {".c", ".cpp", ".h", ".inc"}
        )
        forbidden = (
            "USE_SCELIBC_IO",
            "SHADER_FORMAT",
            "USE_CG_SHADERS",
            "USE_GXP_SHADERS",
            "USE_GLSL_SHADERS",
            "DUMP_COMPILED_SHADERS",
            "USE_PRECOMPILED_GXP_CACHE",
            "BOZ_GL_FIXED_CPU_CONVERTER",
            "BOZ_ENABLE_CONSOLE_TXT",
            "BOZ_ENABLE_MIPMAPS",
            "BOZ_USE_BUNDLED_VITAGL",
            "BOZ_VITAGL_LIBRARY",
            "BOZ_VITAGL_INCLUDE_DIR",
        )
        for token in forbidden:
            self.assertNotIn(token, cmake, token)
            self.assertNotIn(token, runtime_text, token)

        self.assertIn('set(BOZ_VITAGL_DIR "${CMAKE_SOURCE_DIR}/vitagl")', cmake)
        self.assertIn("git submodule update --init --recursive", read_source("README.md"))

    def test_curl_targets_ignore_user_curlrc(self):
        cmake = read_source("CMakeLists.txt")
        shell_scripts = "\n".join(
            path.read_text(encoding="utf-8")
            for path in (ROOT / "extras" / "scripts").glob("*.sh")
        )
        curl_lines = [
            line.strip()
            for text in (cmake, shell_scripts)
            for line in text.splitlines()
            if "curl " in line
        ]

        self.assertGreater(len(curl_lines), 0)
        for line in curl_lines:
            self.assertIn("curl -q ", line)

    def test_deployment_secrets_use_untracked_env_files(self):
        gitignore = read_source(".gitignore")
        for deployment in ("primary", "secondary"):
            directory = ROOT / "tools" / "boz_multiplayer_server" / deployment
            self.assertFalse((directory / ".env").exists())
            self.assertTrue((directory / ".env.example").exists())
            self.assertIn(f"/tools/boz_multiplayer_server/{deployment}/.env", gitignore)


if __name__ == "__main__":
    unittest.main()
