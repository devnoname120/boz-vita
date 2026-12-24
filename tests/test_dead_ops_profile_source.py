import pathlib


ROOT = pathlib.Path(__file__).resolve().parents[1]


def test_dead_ops_profiler_is_opt_in():
    cmake = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
    header = (ROOT / "source/boz/boz_dead_ops_profile.h").read_text(
        encoding="utf-8"
    )

    assert "option(BOZ_DEAD_OPS_PROFILE " in cmake
    assert 'dead_ops_profile_NN.csv" OFF)' in cmake
    gated = cmake.split("if(BOZ_DEAD_OPS_PROFILE)", 1)[1].split("endif()", 1)[0]
    assert "source/boz/boz_dead_ops_profile.c" in gated
    assert cmake.count("source/boz/boz_dead_ops_profile.c") == 1
    assert "static inline void boz_dead_ops_profile_install_runtime(void) {}" in header


def test_dead_ops_profiler_validates_every_hook_before_writing_any():
    source = (ROOT / "source/boz/boz_dead_ops_profile.c").read_text(
        encoding="utf-8"
    )

    install = source.split("void boz_dead_ops_profile_install_runtime(void)", 1)[1]
    assert install.count("{0x4A0") == 11
    assert "{BOZ_ENTITY_CREATE_ADDR, boz_profile_entity_create, " in install
    assert "{BOZ_DIRECTOR_RENDER_ADDR, boz_profile_director_render, " in install
    assert install.index("memcmp(") < install.index("boz_profile_replace(")


def test_dead_ops_profiler_never_reads_a_sampled_object_when_logging():
    source = (ROOT / "source/boz/boz_dead_ops_profile.c").read_text(
        encoding="utf-8"
    )

    naming = source.split("static void boz_profile_class_name", 1)[1].split(
        "static void boz_profile_append_file", 1
    )[0]
    assert "vtable[-1]" in naming
    assert "boz_profile_class_name(entry->vtable, " in source


def test_dead_ops_profiler_needs_no_privileged_thread_calls():
    # Retail units reject the VM thread attribute with ILLEGAL_ATTR.
    for name in ("boz_dead_ops_profile.c", "boz_runtime.c"):
        source = (ROOT / "source/boz" / name).read_text(encoding="utf-8")
        assert "ForVM" not in source
        assert "THREAD_ATTR" not in source
