from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]


def read(path):
    return (ROOT / path).read_text(encoding="utf-8")


def test_y_sensitivity_resolver_result_is_scaled_by_three():
    source = read("source/boz/boz_game_patches.c")
    assert "#define BOZ_CINPUT_MANAGER_GET_AIM_Y_SENSITIVITY_ADDR 0x4A1984DCu" in source
    assert "#define BOZ_CINPUT_MANAGER_GET_AIM_Y_SENSITIVITY_CONTINUE_ADDR 0x4A1984E4u" in source
    assert "#define BOZ_INPUT_SENSITIVITY_GLOBALS_ADDR 0x4A467880u" in source
    assert "#define BOZ_Y_SENSITIVITY_SCALE 3.0f" in source
    assert "return sensitivity * BOZ_Y_SENSITIVITY_SCALE;" in source


def test_y_sensitivity_hook_replays_the_native_prologue_and_scales_the_return_value():
    source = read("source/boz/boz_game_patches.c")
    hook = source.split("static void boz_y_sensitivity_hook(void)", 1)[1].split("static void boz_multiplayer_lobby_nickname_hook", 1)[0]
    assert '"push {r3, lr}\\n"' in hook
    assert '"push {r0, r1, r2, r4, r5, r6, r7, lr}\\n"' in hook
    assert '"mov r4, r0\\n"' in hook
    assert "boz_input_sensitivity_globals_addr" in hook
    assert "boz_y_sensitivity_continue_addr" in hook
    assert '"bl boz_scale_y_sensitivity\\n"' in hook
    assert '"pop {r3, pc}\\n"' in hook


def test_y_sensitivity_hook_validates_and_patches_the_expected_native_function():
    source = read("source/boz/boz_game_patches.c")
    installer = source.split("static void boz_y_sensitivity_install_runtime(void)", 1)[1].split("static void boz_dead_ops_stream_ring_fix_install_runtime", 1)[0]
    assert "0x4604b5f7u" in installer
    assert "0x447d4d48u" in installer
    assert "s3e_vita_runtime_addr(BOZ_CINPUT_MANAGER_GET_AIM_Y_SENSITIVITY_ADDR)" in installer
    assert "s3e_vita_runtime_addr(BOZ_CINPUT_MANAGER_GET_AIM_Y_SENSITIVITY_CONTINUE_ADDR)" in installer
    assert "s3e_vita_runtime_addr(BOZ_INPUT_SENSITIVITY_GLOBALS_ADDR)" in installer
    assert "boz_write_thumb_trampoline(target, (uintptr_t)boz_y_sensitivity_hook)" in installer
    assert "boz_y_sensitivity_install_runtime();" in source


def test_readme_documents_the_tripled_y_sensitivity_range():
    readme = " ".join(read("README.md").split())
    assert "Y-axis sensitivity slider remains active" in readme
    assert "resolved sensitivity multiplied by `3` across the entire slider range" in readme
