#!/usr/bin/env python3
"""Reference CLSF producer from docs/CLSF-FORMAT.md (v1).

    python3 clsf_producer.py out.clsframes

Writes the 2-second conformance example. The output is byte-identical to
test/example.clsframes, which the JS compiler produces.
"""
import json, struct
STEP, DURATION, COUNT = 10, 2000, 200
scalars = [
    ("cab.level", "level", None), ("strip.level", "level", None),
    ("rw.state", "state", None), ("front.level", "level", None),
    ("front.color.r", "color", 0), ("front.color.g", "color", 1),
    ("front.color.b", "color", 2),
]
manifest = {"format": "cls-frames", "version": 1, "frameStepMs": STEP,
    "durationMs": DURATION, "frameCount": COUNT, "channelCount": len(scalars),
    "scalars": [{"key": k, "prop": p, "component": c} for k, p, c in scalars]}
def rnd(x): return int(x + 0.5)
def lvl(p): return rnd(max(0.0, min(100.0, p)) / 100.0 * 65535)
def col(c): return rnd(max(0, min(255, c)) / 255.0 * 65535)
frames = bytearray()
for k in range(COUNT):
    t = k * STEP
    u = min(1.0, t / 1000.0)
    cab = lvl(80.0 * u * u)
    strip = lvl(100.0 * min(1.0, t / 2000.0))
    rw = 65535 if t >= 1000 else 0
    uc = min(1.0, t / 2000.0)
    g = col(0 + 204 * uc)
    row = [cab, strip, rw, 65535, 65535, g, 0]
    frames += struct.pack("<" + "H" * len(row), *row)
head = json.dumps(manifest, separators=(",", ":")).encode("utf-8")
out = bytearray(b"CLSF") + struct.pack("<HI", 1, len(head)) + head + frames
import sys
open(sys.argv[1] if len(sys.argv) > 1 else "example.clsframes", "wb").write(out)
