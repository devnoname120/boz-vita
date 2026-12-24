import pathlib


ROOT = pathlib.Path(__file__).resolve().parents[1]


def test_held_buttons_do_not_repeat_in_dead_ops():
    source = (ROOT / "source/marmalade/s3e_compat.c").read_text(encoding="utf-8")

    body = source.split("static void apply_keyboard_repeat_edges(void) {", 1)[1]
    body = body.split("\n}\n", 1)[0]
    assert body.index("if (dead_ops_is_running()) {") < body.index("for (int key")
