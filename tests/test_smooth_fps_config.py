import pathlib


ROOT = pathlib.Path(__file__).resolve().parents[1]


def read_source(relative_path):
    return (ROOT / relative_path).read_text(encoding="utf-8")


def test_smooth_fps_is_generated_and_appended_with_enabled_default():
    host = read_source("source/boz/boz_s3e_host.c")

    assert host.count('"enable_smooth_fps=1\\n"') == 2
    assert "static int enable_smooth_fps = 1;" in host
    assert "static int config_has_enable_smooth_fps = 0;" in host
    assert 'strcasecmp(key, "enable_smooth_fps") == 0' in host
    assert "config_has_enable_smooth_fps = 1;" in host
    assert "if (!config_has_enable_smooth_fps)" in host


def test_zero_disables_every_presentation_smoothing_installer():
    host = read_source("source/boz/boz_s3e_host.c")
    header = read_source("source/boz/boz_s3e_host.h")
    patches = read_source("source/boz/boz_game_patches.c")

    assert "int boz_s3e_smooth_fps_enabled(void) { return enable_smooth_fps != 0; }" in host
    assert "int boz_s3e_smooth_fps_enabled(void);" in header
    assert """if (boz_s3e_smooth_fps_enabled()) {
    boz_menu_smoothing_install_runtime();
    boz_camera_interpolation_install_runtime();
    boz_run_animation_fix_install_runtime();
  }""" in patches
    assert """if (boz_s3e_smooth_fps_enabled()) {
    boz_material_animation_smoothing_install_runtime();
  }""" in patches
    assert patches.count("boz_menu_smoothing_install_runtime();") == 1
    assert patches.count("boz_camera_interpolation_install_runtime();") == 1
    assert patches.count("boz_material_animation_smoothing_install_runtime();") == 1
    assert patches.count("boz_run_animation_fix_install_runtime();") == 1


def test_unrelated_runtime_fixes_remain_outside_the_smoothing_gate():
    patches = read_source("source/boz/boz_game_patches.c")

    assert "Dead Ops CPU/draw optimization is independent" in patches
    assert """}
  /* Dead Ops CPU/draw optimization is independent of presentation smoothing. */
  boz_dead_ops_perf_install_runtime();
  if (boz_s3e_smooth_fps_enabled()) {""" in patches
    for installer in (
        "boz_camera_config_install_runtime();",
        "boz_gamma_config_install_runtime();",
        "boz_zombie_limits_install_runtime();",
        "boz_cheats_install_runtime();",
    ):
        assert installer in patches


def test_readme_documents_the_full_smoothing_scope_and_stock_fallback():
    readme = read_source("README.md")
    normalized = " ".join(readme.split())

    assert "enable_smooth_fps=1" in readme
    assert "main menu, camera, player and model animation" in normalized
    assert "first-person weapons and effects" in normalized
    assert "retains the game's stock presentation behavior" in normalized
