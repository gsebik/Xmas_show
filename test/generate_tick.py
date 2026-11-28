#!/usr/bin/env python3
"""Metronome timing test.

Produces one audio file and both light-show formats for it, all with the
same timing, so GPIO and PWM playback can be compared against the clicks:

  tick.wav / tick.mp3   click every INTERVAL_MS (accent every 4th)
  tick.txt              legacy on/off: one lamp per click, chase
  tick.cls2             CLS2: same chase with fade 0, accent = all lamps

Run from this directory: python3 generate_tick.py
"""
import math
import shutil
import subprocess
import wave
from array import array

DURATION_SECONDS = 60
INTERVAL_MS = 500          # beat period
ON_MS = 50                 # how long the lamp stays on after a click
ACCENT_EVERY = 4
SAMPLE_RATE = 44100
TICK_HZ = 1000
ACCENT_HZ = 1500
VOLUME = 0.9               # normal click amplitude (0..1)
ACCENT_VOLUME = 1.0

WAV = "tick.wav"
MP3 = "tick.mp3"
TXT = "tick.txt"
CLS2 = "tick.cls2"


def is_accent(i):
    return i % ACCENT_EVERY == 0


def generate_wav():
    num = int(DURATION_SECONDS * SAMPLE_RATE)
    samples = array('h', [0] * num)
    step = int(SAMPLE_RATE * INTERVAL_MS / 1000.0)
    tick_len = int(SAMPLE_RATE * 30 / 1000.0)   # 30 ms burst, sharp edge

    for i, start in enumerate(range(0, num, step)):
        freq = ACCENT_HZ if is_accent(i) else TICK_HZ
        amp = ACCENT_VOLUME if is_accent(i) else VOLUME
        for n in range(tick_len):
            idx = start + n
            if idx >= num:
                break
            # fast attack, exponential decay: a clean transient
            env = math.exp(-n / (SAMPLE_RATE * 0.006))
            samples[idx] = int(amp * 32767 * env * math.sin(2 * math.pi * freq * n / SAMPLE_RATE))

    with wave.open(WAV, 'w') as wf:
        wf.setnchannels(1)
        wf.setsampwidth(2)
        wf.setframerate(SAMPLE_RATE)
        wf.writeframes(samples.tobytes())
    print(f"wrote {WAV}")


def ms(t):
    m = t // 60000
    s = (t % 60000) // 1000
    f = t % 1000
    return f"{m:02d}:{s:02d}.{f:03d}"


def pattern(bits):
    """bits: list of 8 values, leftmost = channel 0."""
    b = ''.join('1' if x else '0' for x in bits)
    return b[:4] + '.' + b[4:]


def generate_txt():
    lines = []
    beats = DURATION_SECONDS * 1000 // INTERVAL_MS
    for i in range(beats):
        t = i * INTERVAL_MS
        if is_accent(i):
            on = [1] * 8
        else:
            on = [0] * 8
            on[i % 8] = 1
        if is_accent(i):
            on_ms = 100
        else:
            on_ms = ON_MS
        lines.append(f"@{ms(t)} {pattern(on)}")
        lines.append(f"@{ms(t + on_ms)} {pattern([0] * 8)}")
    with open(TXT, "w") as f:
        f.write('\n'.join(lines) + '\n')
    print(f"wrote {TXT} ({len(lines)} rows)")


def generate_cls2():
    lines = ["CLS2 8"]
    beats = DURATION_SECONDS * 1000 // INTERVAL_MS
    for i in range(beats):
        t = i * INTERVAL_MS
        if is_accent(i):
            on = [100] * 8
            on_ms = 100
        else:
            on = [0] * 8
            on[i % 8] = 100
            on_ms = ON_MS
        lines.append(f"{t} 0 " + ' '.join(str(v) for v in on))
        lines.append(f"{t + on_ms} 0 " + ' '.join('0' for _ in range(8)))
    with open(CLS2, "w") as f:
        f.write('\n'.join(lines) + '\n')
    print(f"wrote {CLS2} ({len(lines) - 1} rows)")


def convert_mp3():
    if shutil.which("ffmpeg") is None:
        print("ffmpeg not found, skipping MP3")
        return
    subprocess.run(["ffmpeg", "-y", "-loglevel", "error", "-i", WAV,
                    "-codec:a", "libmp3lame", "-b:a", "192k", MP3], check=True)
    print(f"wrote {MP3}")


if __name__ == "__main__":
    generate_wav()
    generate_txt()
    generate_cls2()
    convert_mp3()
