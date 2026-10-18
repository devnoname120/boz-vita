from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import textwrap
import unittest


ROOT = Path(__file__).resolve().parents[1]
S3E_SOURCE = ROOT / "source" / "marmalade" / "s3e_compat.c"
SOUND_RECORD_HEADER = ROOT / "source" / "marmalade" / "sound_record_compat.h"
CONFIG_PATCH_SOURCE = ROOT / "source" / "boz" / "boz_config_patches.c"
HOST_SOURCE = ROOT / "source" / "boz" / "boz_s3e_host.c"
CMAKE_SOURCE = ROOT / "CMakeLists.txt"


def function_body(source: str, name: str) -> str:
    match = re.search(rf"\b{name}\s*\([^;]*?\)\s*\{{", source, re.DOTALL)
    if not match:
        raise AssertionError(f"function not found: {name}")
    start = source.find("{", match.start())
    depth = 0
    for index in range(start, len(source)):
        if source[index] == "{":
            depth += 1
        elif source[index] == "}":
            depth -= 1
            if depth == 0:
                return source[start : index + 1]
    raise AssertionError(f"unterminated function: {name}")


class VoiceChatSourceTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.s3e_source = S3E_SOURCE.read_text(encoding="utf-8")
        cls.sound_record_header = SOUND_RECORD_HEADER.read_text(encoding="utf-8")
        cls.config_patch_source = CONFIG_PATCH_SOURCE.read_text(encoding="utf-8")
        cls.host_source = HOST_SOURCE.read_text(encoding="utf-8")
        cls.cmake_source = CMAKE_SOURCE.read_text(encoding="utf-8")

    def test_vita_audio_input_is_imported_and_linked(self):
        self.assertIn("#include <psp2/audioin.h>", self.s3e_source)
        self.assertRegex(self.cmake_source, r"\bSceAudioIn_stub\b")

    def test_sound_record_extension_exposes_the_marmalade_abi(self):
        self.assertRegex(
            self.s3e_source,
            r"#define\s+BOZ_S3E_SOUND_RECORD_HASH\s+0x579dbf78u",
        )
        self.assertRegex(
            self.s3e_source,
            r"#define\s+BOZ_S3E_SOUND_RECORD_FUNCS_SIZE\s+\(6u\s*\*\s*sizeof\(void \*\)\)",
        )
        resolver = function_body(self.s3e_source, "s3eExtGetHash")
        for index, name in enumerate(
            (
                "sound_record_get_error_string",
                "sound_record_get_error",
                "sound_record_get_int",
                "sound_record_set_int",
                "sound_record_register",
                "sound_record_unregister",
            )
        ):
            self.assertIn(f"table[{index}] = (void *){name};", resolver)

    def test_marmalade_property_numbers_and_callback_abi_are_exact(self):
        expected_properties = {
            "BOZ_SOUND_RECORD_STATUS": 0,
            "BOZ_SOUND_RECORD_VOLUME": 1,
            "BOZ_SOUND_RECORD_STEREO": 2,
            "BOZ_SOUND_RECORD_FREQUENCY": 3,
            "BOZ_SOUND_RECORD_INPUT_AVAILABLE": 4,
            "BOZ_SOUND_RECORD_HINT_MILLISECONDS": 5,
        }
        for name, value in expected_properties.items():
            self.assertRegex(
                self.sound_record_header,
                rf"\b{name}\s*=\s*{value}\b",
            )

        self.assertNotIn("BOZ_SOUND_RECORD_NUM_SAMPLES", self.s3e_source)
        self.assertNotIn("BOZ_SOUND_RECORD_OPTION", self.s3e_source)
        self.assertRegex(
            self.sound_record_header,
            r"typedef struct\s*\{\s*int16_t\s*\*m_Data;\s*"
            r"int32_t\s+m_NumSamples;\s*"
            r"BozSoundRecordError\s+m_Error;\s*"
            r"\}\s*BozSoundRecordData;",
        )
        self.assertIn(
            "_Static_assert(sizeof(BozSoundRecordData) == 12",
            self.sound_record_header,
        )

    def test_sound_record_settings_have_executable_contract_tests(self):
        compiler = shutil.which("gcc") or shutil.which("clang")
        if not compiler:
            self.skipTest("A host C compiler is required for the sound-record contract test")

        harness = textwrap.dedent(
            r"""
            #include <assert.h>
            #include <stddef.h>
            #include "source/marmalade/sound_record_compat.h"

            int main(void) {
              assert(BOZ_SOUND_RECORD_VOLUME == 1);
              assert(BOZ_SOUND_RECORD_STEREO == 2);
              assert(BOZ_SOUND_RECORD_FREQUENCY == 3);
              assert(BOZ_SOUND_RECORD_INPUT_AVAILABLE == 4);
              assert(BOZ_SOUND_RECORD_HINT_MILLISECONDS == 5);
              assert(offsetof(BozSoundRecordData, m_Data) == 0);
              assert(offsetof(BozSoundRecordData, m_NumSamples) == sizeof(void *));
              assert(offsetof(BozSoundRecordData, m_Error) == sizeof(void *) + sizeof(int32_t));

              BozSoundRecordSettings settings;
              boz_sound_record_settings_init(&settings);
              assert(settings.volume == 256);
              assert(settings.stereo == 0);
              assert(settings.frequency == 44100);
              assert(settings.hint_milliseconds == 64);

              assert(boz_sound_record_settings_set(
                         &settings, BOZ_SOUND_RECORD_VOLUME, 128, 1) ==
                     BOZ_SOUND_RECORD_ERR_NONE);
              assert(settings.volume == 128);
              assert(boz_sound_record_settings_set(
                         &settings, BOZ_SOUND_RECORD_VOLUME, 999, 1) ==
                     BOZ_SOUND_RECORD_ERR_NONE);
              assert(settings.volume == 256);

              assert(boz_sound_record_settings_set(
                         &settings, BOZ_SOUND_RECORD_STEREO, 1, 1) ==
                     BOZ_SOUND_RECORD_ERR_STATE);
              assert(boz_sound_record_settings_set(
                         &settings, BOZ_SOUND_RECORD_STEREO, 1, 0) ==
                     BOZ_SOUND_RECORD_ERR_NONE);
              assert(settings.stereo == 1);

              assert(boz_sound_record_settings_set(
                         &settings, BOZ_SOUND_RECORD_FREQUENCY, 8000, 0) ==
                     BOZ_SOUND_RECORD_ERR_NONE);
              assert(boz_sound_record_settings_set(
                         &settings, BOZ_SOUND_RECORD_HINT_MILLISECONDS, 64, 0) ==
                     BOZ_SOUND_RECORD_ERR_NONE);
              assert(boz_sound_record_callback_samples(&settings) == 512);
              assert(boz_sound_record_settings_set(
                         &settings, BOZ_SOUND_RECORD_HINT_MILLISECONDS, 10, 0) ==
                     BOZ_SOUND_RECORD_ERR_NONE);
              assert(settings.hint_milliseconds == 50);
              assert(boz_sound_record_callback_samples(&settings) == 400);
              return 0;
            }
            """
        )

        with tempfile.TemporaryDirectory() as temp_dir:
            source = Path(temp_dir) / "sound_record_contract.c"
            executable = Path(temp_dir) / "sound_record_contract.exe"
            source.write_text(harness, encoding="utf-8")
            compile_result = subprocess.run(
                [
                    compiler,
                    "-std=c11",
                    "-Wall",
                    "-Wextra",
                    "-Werror",
                    "-I",
                    str(ROOT),
                    str(source),
                    "-o",
                    str(executable),
                ],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(
                compile_result.returncode,
                0,
                msg=compile_result.stdout + compile_result.stderr,
            )
            run_result = subprocess.run(
                [str(executable)],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(
                run_result.returncode,
                0,
                msg=run_result.stdout + run_result.stderr,
            )

    def test_vita_capture_is_fixed_and_callback_dispatch_is_buffered(self):
        register = function_body(self.s3e_source, "sound_record_register")
        convert = function_body(self.s3e_source, "sound_record_convert_samples")
        capture_worker = function_body(
            self.s3e_source, "sound_record_capture_thread_main"
        )
        dispatch_worker = function_body(
            self.s3e_source, "sound_record_dispatch_thread_main"
        )

        self.assertIn("sceAudioInOpenPort(SCE_AUDIO_IN_PORT_TYPE_VOICE", register)
        self.assertIn("BOZ_SOUND_RECORD_CAPTURE_GRAIN", register)
        self.assertNotIn("settings.volume", register.split("sceAudioInOpenPort", 1)[1].split(");", 1)[0])
        self.assertIn("capture[i * 2]", convert)
        self.assertIn("capture[i * 2 + 1]", convert)
        self.assertIn("sceAudioInInput(port, capture)", capture_worker)
        self.assertIn("sound_record_ring_write_locked", capture_worker)
        self.assertNotIn("callback(&info, user_data)", capture_worker)
        self.assertIn("pthread_cond_wait", dispatch_worker)
        self.assertIn("sound_record_ring_read_locked", dispatch_worker)
        self.assertIn("callback(&info, user_data)", dispatch_worker)

    def test_android_record_volume_stereo_and_hint_semantics_are_matched(self):
        setter = function_body(self.s3e_source, "sound_record_set_int")
        capture_worker = function_body(
            self.s3e_source, "sound_record_capture_thread_main"
        )
        dispatch_worker = function_body(
            self.s3e_source, "sound_record_dispatch_thread_main"
        )

        self.assertIn("boz_sound_record_settings_set", setter)
        self.assertNotIn("sound_record.settings.volume", capture_worker)
        self.assertNotIn("boz_sound_record_apply_volume", capture_worker)
        self.assertIn("platformAppliesVolume=false", capture_worker)
        self.assertIn("sound_record.settings.stereo", dispatch_worker)
        self.assertRegex(
            dispatch_worker,
            r"callback_samples\[i \* 2\]\s*=\s*sample;",
        )
        self.assertRegex(
            dispatch_worker,
            r"callback_samples\[i \* 2 \+ 1\]\s*=\s*sample;",
        )
        self.assertIn("boz_sound_record_callback_samples", dispatch_worker)

    def test_status_availability_and_error_contracts_are_marmalade_values(self):
        getter = function_body(self.s3e_source, "sound_record_get_int")
        get_error = function_body(self.s3e_source, "sound_record_get_error")
        capture_worker = function_body(
            self.s3e_source, "sound_record_capture_thread_main"
        )
        dispatch_worker = function_body(
            self.s3e_source, "sound_record_dispatch_thread_main"
        )

        self.assertIn("value = sound_record.status;", getter)
        self.assertIn("case BOZ_SOUND_RECORD_INPUT_AVAILABLE:", getter)
        self.assertRegex(
            getter,
            r"case BOZ_SOUND_RECORD_INPUT_AVAILABLE:\s*/\*[\s\S]*?\*/\s*value = 1;",
        )
        self.assertNotIn("sceAudioInGetAdopt", getter)
        self.assertIn(
            "sound_record.error = BOZ_SOUND_RECORD_ERR_NONE;",
            get_error,
        )
        self.assertIn("sound_record_fail_input_locked", capture_worker)
        self.assertIn("sound_record.pending_callback_error", dispatch_worker)
        self.assertIn(".m_Data = NULL", dispatch_worker)
        self.assertIn(".m_NumSamples = 0", dispatch_worker)
        self.assertIn(".m_Error = callback_error", dispatch_worker)
        self.assertIn(".m_Error = BOZ_SOUND_RECORD_ERR_NONE", dispatch_worker)

    def test_opening_state_locks_format_properties_before_port_open(self):
        register = function_body(self.s3e_source, "sound_record_register")
        setter = function_body(self.s3e_source, "sound_record_set_int")
        opening_assignment = register.index("sound_record.opening = 1;")
        open_call = register.index("sceAudioInOpenPort(")
        self.assertLess(opening_assignment, open_call)
        self.assertIn("sound_record.opening ||", setter)

    def test_recording_stops_and_releases_the_port_during_shutdown(self):
        worker = function_body(
            self.s3e_source, "sound_record_capture_thread_main"
        )
        unregister = function_body(self.s3e_source, "sound_record_unregister")
        shutdown = function_body(self.s3e_source, "s3e_vita_shutdown")

        self.assertIn("sceAudioInReleasePort(port)", worker)
        self.assertIn("pthread_join(capture_thread, NULL)", unregister)
        self.assertIn("pthread_join(dispatch_thread, NULL)", unregister)
        self.assertNotIn("was_running", unregister)
        self.assertIn("sound_record_shutdown()", shutdown)

    def test_native_game_voice_chat_is_enabled_without_custom_config(self):
        self.assertRegex(
            self.config_patch_source,
            r"#define\s+BOZ_CONFIG_VOICE_CHAT_ENABLED_HASH\s+0x47e453a6u",
        )
        apply_patch = function_body(
            self.config_patch_source, "boz_config_patches_apply_embedded"
        )
        self.assertIn(
            "BOZ_CONFIG_VOICE_CHAT_ENABLED_HASH, '1'",
            apply_patch,
        )
        patch_key = function_body(
            self.config_patch_source, "patch_embedded_config_key_hash_to_digit"
        )
        self.assertIn("patch_count++", patch_key)
        self.assertIn("return patch_count;", patch_key)
        self.assertNotIn("return 1;", patch_key)
        self.assertNotIn('"VoiceChatEnabled"', self.host_source)


if __name__ == "__main__":
    unittest.main()
