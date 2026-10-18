import pathlib
import unittest


ROOT = pathlib.Path(__file__).resolve().parents[1]


def read_source(relative: str) -> str:
    return (ROOT / relative).read_text(encoding="utf-8")


class BozTweaksGuardSourceTests(unittest.TestCase):
    def test_guard_runs_before_the_runtime_thread_is_created(self):
        runtime = read_source("source/boz/boz_runtime.c")
        guard_call = runtime.index("boz_tweaks_guard_block_if_loaded();")
        thread_create = runtime.index('sceKernelCreateThread("boz_runtime"')
        self.assertLess(guard_call, thread_create)

    def test_guard_matches_the_exact_known_plugin_identity(self):
        source = read_source("source/boz/boz_tweaks_guard.c")
        self.assertIn('#define BOZ_TWEAKS_MODULE_NAME "boz_tweaks"', source)
        self.assertIn('#define BOZ_TWEAKS_PLUGIN_NAME "boz_tweaks.suprx"', source)
        self.assertIn("#define BOZ_TWEAKS_MODULE_NID 0x11c8fbcfu", source)
        self.assertIn("taiGetModuleInfo(BOZ_TWEAKS_MODULE_NAME", source)

    def test_guard_disables_both_taihen_config_locations_and_keeps_backups(self):
        source = read_source("source/boz/boz_tweaks_guard.c")
        self.assertIn('boz_disable_tweaks_in_config("ux0:tai/config.txt")', source)
        self.assertIn('boz_disable_tweaks_in_config("ur0:tai/config.txt")', source)
        self.assertIn('"%s.boz-tweaks.bak"', source)
        self.assertIn("updated[output_size++] = '#';", source)

    def test_guard_stops_the_module_and_never_continues_same_process(self):
        source = read_source("source/boz/boz_tweaks_guard.c")
        self.assertIn("sceKernelStopUnloadModule(", source)
        self.assertIn("kernel_info->stop_entry", source)
        self.assertIn("sceKernelUnloadModule(", source)
        self.assertGreaterEqual(source.count("fatal_error("), 2)
        self.assertIn("sceAppUtilInit(", source)
        self.assertIn('"Please remove boz_tweaks.suprx from your Vita. BOZ will now "', source)
        self.assertIn('"Reboot the Vita, then launch BOZ again.");', source)
        self.assertNotIn("config entry has been disabled", source)

    def test_plugin_file_is_never_renamed_or_removed(self):
        source = read_source("source/boz/boz_tweaks_guard.c")
        self.assertNotIn("disabled-by-boz-port", source)
        self.assertNotIn("remove(kernel_info.path", source)
        self.assertNotIn("rename(kernel_info.path", source)


if __name__ == "__main__":
    unittest.main()
