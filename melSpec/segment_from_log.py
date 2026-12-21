import json
import shutil
import sys
from datetime import datetime
from pathlib import Path

import librosa
import numpy
from scipy.ndimage import maximum_filter1d

from melTransformer import cfg, mel_transform
from Segmentering import cut_window

SAMPLE_RATE = cfg["sample_rate"]
ONSET_HOP_LENGTH = 128


def timestamp_to_seconds(timestamp):
    return datetime.fromisoformat(timestamp.replace("Z", "+00:00")).timestamp()


def read_key_times(log_path):
    session_start = None
    key_timestamps = {"key_down": [], "key_up": []}
    with log_path.open() as log_file:
        for line in log_file:
            if not line.strip():
                continue
            entry = json.loads(line)
            event = entry.get("event")
            if entry.get("type") == "session":
                session_start = timestamp_to_seconds(entry["started_at"])
            elif entry.get("type") == "key" and event in key_timestamps:
                key_timestamps[event].append(timestamp_to_seconds(entry["timestamp"]))

    press_times = numpy.array(key_timestamps["key_down"]) - session_start
    release_times = numpy.array(key_timestamps["key_up"]) - session_start
    return press_times, release_times


def average_click_strength(click_strength, event_times):
    event_strengths = []
    for event_time in event_times:
        frame_index = int(event_time * SAMPLE_RATE / ONSET_HOP_LENGTH)
        if 0 <= frame_index < len(click_strength):
            event_strengths.append(click_strength[frame_index])
    return sum(event_strengths) / len(event_strengths) if event_strengths else 0


def find_time_offset(audio, press_times, release_times):
    raw_strength = librosa.onset.onset_strength(
        y=audio, sr=SAMPLE_RATE, hop_length=ONSET_HOP_LENGTH
    )
    # The click might be a frame or two early or late.
    click_strength = maximum_filter1d(raw_strength, size=5) / raw_strength.mean()

    # The log and the recording may start at different times.
    best_offset, best_score = 0, 0
    for offset in numpy.arange(-0.2, 1.0, 0.001):
        score = average_click_strength(click_strength, press_times - offset)
        score += average_click_strength(click_strength, release_times - offset)
        if score > best_score:
            best_offset, best_score = offset, score
    return best_offset, best_score


def segment_session(session_folder):
    press_times, release_times = read_key_times(session_folder / "info.jsonl")
    if len(press_times) == 0:
        print(f"{session_folder.name}: no key presses, skipped")
        return

    audio, _ = librosa.load(session_folder / "audio.wav", sr=SAMPLE_RATE)
    offset, score = find_time_offset(audio, press_times, release_times)

    spectrogram_folder = session_folder / "spektrogrammer"
    shutil.rmtree(spectrogram_folder, ignore_errors=True)
    spectrogram_folder.mkdir()

    # We use key releases to line up the audio, but only save clips for key presses.
    for sample_number, press_time in enumerate(press_times - offset, start=1):
        onset_sample = int(press_time * SAMPLE_RATE)
        clip, _, _ = cut_window(audio, onset_sample, cfg)
        spectrogram = mel_transform(clip, cfg)
        numpy.save(spectrogram_folder / f"sample_{sample_number:04d}.npy", spectrogram)

    print(
        f"{session_folder.name}: {len(press_times)} spectrograms, "
        f"offset {offset * 1000:.0f} ms, match {score:.1f}x"
    )


if __name__ == "__main__":
    recordings_folder = Path(sys.argv[1] if len(sys.argv) > 1 else "recordings")
    for session_folder in sorted(recordings_folder.glob("session_*")):
        segment_session(session_folder)
