from pathlib import Path
import re
import unittest


ROOT = Path(__file__).resolve().parents[1]
SOURCE_PATH = ROOT / "source" / "marmalade" / "s3e_compat.c"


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


class AudioStreamingSourceTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.source = SOURCE_PATH.read_text(encoding="utf-8")

    def test_music_api_enqueues_instead_of_decoding_on_the_caller(self):
        play = function_body(self.source, "s3eAudioPlay")
        play_from_buffer = function_body(self.source, "s3eAudioPlayFromBuffer")

        self.assertIn("audio_stream_enqueue", play)
        self.assertIn("audio_stream_enqueue", play_from_buffer)
        for body in (play, play_from_buffer):
            self.assertNotIn("mpg123_read", body)
            self.assertNotIn("sf_readf_short", body)
        self.assertNotIn("audio_decode_file", self.source)
        self.assertNotIn("audio_decode_buffer", self.source)

    def test_music_pcm_storage_is_bounded_and_worker_driven(self):
        self.assertRegex(self.source, r"#define\s+BOZ_AUDIO_RING_FRAMES\s+65536")
        self.assertIn("static int16 audio_ring[BOZ_AUDIO_RING_FRAMES * 2]", self.source)
        self.assertIn("pthread_create(&audio_worker_thread", self.source)
        self.assertIn("pthread_cond_wait(&audio_cond", self.source)
        self.assertNotIn("realloc(decoded", self.source)

    def test_decoder_and_file_io_do_not_run_in_the_mixer(self):
        mixer = function_body(self.source, "audio_mix_stream")
        decoder = function_body(self.source, "audio_stream_decoder_read")

        for forbidden in ("mpg123_read", "sf_readf_short", "fopen", "malloc", "realloc"):
            self.assertNotIn(forbidden, mixer)
        self.assertIn("mpg123_read", decoder)
        self.assertIn("sf_readf_short", decoder)

    def test_stop_and_replacement_invalidate_stale_worker_generations(self):
        stop = function_body(self.source, "s3eAudioStop")
        enqueue = function_body(self.source, "audio_stream_enqueue")
        worker = function_body(self.source, "audio_stream_worker_main")

        self.assertIn("audio_stream_next_generation_locked", stop)
        self.assertIn("audio_stream_next_generation_locked", enqueue)
        self.assertIn("audio_stream_request_current_locked", worker)
        self.assertIn("pthread_cond_broadcast(&audio_cond)", stop)


if __name__ == "__main__":
    unittest.main()
