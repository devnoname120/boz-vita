import pathlib
import re


ROOT = pathlib.Path(__file__).resolve().parents[1]


def read_source(relative_path):
    return (ROOT / relative_path).read_text(encoding="utf-8")


def read_byte_array(source, name):
    match = re.search(
        rf"static const uint8_t {re.escape(name)}\[\] = \{{(.*?)\n\}};",
        source,
        re.DOTALL,
    )
    assert match is not None
    return bytes(int(value, 16) for value in re.findall(r"0x([0-9a-fA-F]{2})", match.group(1)))


def test_cotd_labels_are_supplied_by_eboot_hooks():
    source = read_source("source/boz/boz_cotd_cast.c")

    assert "#define BOZ_LOCALIZED_STRING_BY_HASH_ADDR 0x4A32B694u" in source
    assert "#define BOZ_GAMESWF_LOCALIZE_CALLBACK_RETURN_ADDR 0x4A062FCAu" in source
    assert "__builtin_return_address(0)" in source
    assert "!gameswf_key_call && boz_is_cotd_map()" in source
    assert "boz_cotd_localize_by_key_hook" not in source
    for name in (
        '"DANNY TREJO"',
        '"MICHAEL ROOKER"',
        '"ROBERT ENGLUND"',
        '"SARAH MICHELLE GELLAR"',
    ):
        assert name in source
    for selector_name in (
        '"DANNY\\nTREJO"',
        '"MICHAEL\\nROOKER"',
        '"ROBERT\\nENGLUND"',
        '"SARAH\\nMICHELLE\\nGELLAR"',
    ):
        assert selector_name in source


def test_cotd_runtime_uses_exact_map_name_and_distinct_voice_list():
    source = read_source("source/boz/boz_cotd_cast.c")

    assert 'strcmp(map_name, "callofthedead") == 0' in source
    assert 'strcmp((const char *)game + BOZ_CGAME_MAP_NAME_OFFSET, "callofthedead") == 0' in source
    assert '"CharacterSoundListCotd"' in source
    assert '"trejo|rooker|englund|smg"' in source


def test_cotd_original_cast_config_defaults_off_and_is_appended_when_missing():
    host = read_source("source/boz/boz_s3e_host.c")
    cast = read_source("source/boz/boz_cotd_cast.c")

    assert host.count('"cotd_original_cast_enabled=0\\n"') == 2
    assert "config_has_cotd_original_cast_enabled" in host
    assert "boz_cotd_cast_reset_config();" in host
    assert "boz_cotd_cast_parse_config_entry(key, value_text)" in host
    assert 'strcasecmp(key, "cotd_original_cast_enabled") != 0' in cast
    assert 'strcmp(value_text, "1") == 0' in cast


def test_cotd_hooks_and_selector_overlay_are_disabled_by_default():
    cast = read_source("source/boz/boz_cotd_cast.c")
    overlay = read_source("source/boz/boz_resource_overlay.c")

    assert "if (!cotd_original_cast_enabled)" in cast
    assert "if (boz_cotd_original_cast_enabled())" in overlay
    assert "boz_patch_cotd_character_selector_swf(event);" in overlay


def test_cotd_runtime_hooks_always_fall_back_to_stock_in_multiplayer():
    source = read_source("source/boz/boz_cotd_cast.c")

    assert "#define BOZ_CGAME_NETWORK_GLOBAL_ADDR 0x4A460844u" in source
    assert "#define BOZ_CGAME_NETWORK_ROOM_OFFSET 0x24u" in source
    assert "cotd_original_cast_enabled && !boz_multiplayer_room_active()" in source
    assert "if (!boz_cotd_original_cast_runtime_enabled())" in source
    assert 'strcmp(map_name, "callofthedead") == 0 &&' in source


def test_cotd_runtime_leaves_remote_actor_models_on_the_stock_cast():
    source = read_source("source/boz/boz_cotd_cast.c")

    assert "BOZ_CHARACTER_MODEL_LIST_SELECTOR_ADDR" not in source
    assert "BOZ_CHARACTER_MODEL_LIST_RESOLVE_ADDR" not in source
    assert "MPCharactersCotd" not in source
    assert "boz_character_model_list_selector_hook" not in source
    assert "boz_install_cotd_models" not in source


def test_cotd_selector_formats_and_positions_existing_actor_fields():
    source = read_source("source/boz/boz_resource_overlay.c")

    assert "stack-balanced AVM1 bytecode" in source
    assert "BOZ_MENU_SWF_COTD_SELECTOR_MAIN_OFFSET 0x00089e4au" in source
    assert "BOZ_MENU_SWF_COTD_SELECTOR_TAIL_OFFSET 0x00089f56u" in source
    assert "BOZ_MENU_SWF_COTD_SWITCH_DEFAULT_JUMP_OFFSET 0x00089ca2u" in source
    assert "BOZ_MENU_SWF_COTD_SWITCH_DEADOPS_JUMP_OFFSET 0x00089d0bu" in source
    assert "boz_menu_swf_cotd_selector_main_patch" in source
    assert "boz_menu_swf_cotd_selector_tail_patch" in source
    assert "boz_menu_swf_cotd_switch_default_jump_patch" in source
    assert "boz_menu_swf_cotd_switch_deadops_jump_patch" in source
    assert "boz_menu_swf_cotd_actor_matrix_patch" in source
    assert "measured translations" in source
    for translated_matrix in (
        "0x3f, 0xf1, 0x48, 0xbe, 0xa0",
        "0x3f, 0xb0, 0x68, 0x00, 0xf0",
        "0x3f, 0xb0, 0x0f, 0x99, 0x50",
        "0x3f, 0xf0, 0x36, 0xf7, 0x70",
    ):
        assert translated_matrix in source


def test_cotd_selector_localization_uses_plain_text_with_explicit_lines():
    source = read_source("source/boz/boz_cotd_cast.c")

    assert "BOZ_COTD_SELECTOR_HTML_PREFIX" not in source
    assert "CCAdamKubert" not in source
    for plain_text in (
        '"DANNY\\nTREJO"',
        '"MICHAEL\\nROOKER"',
        '"ROBERT\\nENGLUND"',
        '"SARAH\\nMICHELLE\\nGELLAR"',
    ):
        assert plain_text in source


def test_cotd_selector_reassigns_plain_text_after_the_timeline_change():
    source = read_source("source/boz/boz_resource_overlay.c")
    main = read_byte_array(source, "boz_menu_swf_cotd_selector_main_patch")
    tail = read_byte_array(source, "boz_menu_swf_cotd_selector_tail_patch")
    patch = main + tail

    assert b"text\0" in patch
    assert b"textColor\0" not in patch
    for label in (
        b"DANNY\nTREJO\0",
        b"MICHAEL\nROOKER\0",
        b"ROBERT\nENGLUND\0",
        b"SARAH\nMICHELLE\nGELLAR\0",
    ):
        assert patch.count(label) == 1
    assert "fontId=21" in source
    assert "fontId=575" in source


def test_cotd_selector_switch_exits_land_on_an_action_boundary():
    source = read_source("source/boz/boz_resource_overlay.c")
    main = read_byte_array(source, "boz_menu_swf_cotd_selector_main_patch")
    tail = read_byte_array(source, "boz_menu_swf_cotd_selector_tail_patch")
    patch = main + tail

    arrow_offset = 0x181
    assert patch[arrow_offset : arrow_offset + 8] == bytes(
        (0x96, 0x04, 0x00, 0x04, 0x01, 0x08, 0x1F, 0x4E)
    )
    arrow_file_offset = 0x89E4A + arrow_offset
    default_delta = int.from_bytes(
        read_byte_array(source, "boz_menu_swf_cotd_switch_default_jump_patch"),
        "little",
        signed=True,
    )
    deadops_delta = int.from_bytes(
        read_byte_array(source, "boz_menu_swf_cotd_switch_deadops_jump_patch"),
        "little",
        signed=True,
    )
    assert 0x89CA4 + default_delta == arrow_file_offset
    assert 0x89D0D + deadops_delta == arrow_file_offset


def test_cotd_actor_label_fix_does_not_change_persistent_font_metrics_or_timeline():
    source = read_source("source/boz/boz_resource_overlay.c")

    assert "FONT_HEIGHT_OFFSET" not in source
    assert "actor_font_height" not in source
    assert "gotoAndPlay(charframe)" not in source
    assert "ACTOR_LOCALIZE_OFFSET" not in source
    assert "actor_localize_skip_patch" not in source


def test_no_game_frontend_resource_is_bundled_or_redirected():
    cmake = read_source("CMakeLists.txt")
    compat = read_source("source/marmalade/s3e_compat.c")

    assert "FE_V4_CS4_swf.bin" not in cmake
    assert "app0:/boz/FE_V4_CS4_swf.bin" not in compat
    assert not (ROOT / "extras/boz/FE_V4_CS4_swf.bin").exists()
