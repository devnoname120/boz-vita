from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
SOURCE = (ROOT / "source" / "marmalade" / "s3e_compat.c").read_text(encoding="utf-8")


def test_generated_audio_processes_end_before_zero_output_exit():
    start = SOURCE.index("static int sound_mix_generated_audio_channel")
    end = SOURCE.index("static void audio_mix_stream", start)
    body = SOURCE[start:end]

    end_sample = body.index("if (info.m_EndSample)")
    handle_end = body.index("sound_handle_generated_audio_end", end_sample)
    zero_exit = body.index("if (!produced)", handle_end)

    assert end_sample < handle_end < zero_exit


def test_infinite_raw_repeat_reports_minus_one_to_end_callback():
    assert "channel->repeat == 0 ? -1 : channel->repeat - 1" in SOURCE
    assert "sound_channel_queue_end_locked(channel, channel_index, -1)" in SOURCE
    assert "info->m_RepsRemaining < 0 ? 0" in SOURCE


def test_generated_audio_without_end_callback_preserves_infinite_repeat():
    assert "channel->repeat = channel->repeat == 0 ? 0 : reps_remaining" in SOURCE
