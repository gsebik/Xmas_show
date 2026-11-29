# CLSF frame format — producer guide (v1)

This is the contract for **any tool that wants to drive the CLS players**. A
producer writes one file; the player reads it and maps logical channels to
PWM and DMX through a separate rig patch. No knowledge of fades, effects,
beat detection, PWM registers or DMX slots is needed here.

- Extension: `.clsframes`
- Byte order: little endian
- Version: `1`
- Reference implementations: `show-project.js` (JS), `src/clsframes.c` (C)
- Conformance data: `test/example.clsframes`, `test/test_frames.c`

Produced by the web editor's **Frames** button, by the CLI
(`node tools/show-project.js frames song.show.json song.clsframes`) and by
any tool that follows this guide. The editable project format
(`*.show.json`) is a different document; see [SHOW-FORMAT.md](SHOW-FORMAT.md).
Use CLSF when you have already rendered the values.

---

## 1. Container layout

```
offset   size   field
0        4      magic "CLSF" (0x43 0x4C 0x53 0x46)
4        2      version, uint16, must be 1
6        4      manifest length N in bytes, uint32
10       N      manifest: UTF-8 JSON, no NUL terminator
10+N     ...    payload: frameCount * channelCount * 2 bytes
```

The payload starts immediately after the manifest. There is no padding,
alignment, checksum or compression.

Validate **before** enabling outputs:

- magic is exactly `CLSF`
- version is 1
- `10 + N` is inside the file
- the manifest parses and `format` is `"cls-frames"`
- `frameStepMs > 0`, `1 ≤ channelCount ≤ 65536`, `frameCount > 0`
- the payload has at least `frameCount * channelCount * 2` bytes
- reject a file with extra trailing bytes only if you require exactness; the
  reference reader ignores them

A reader must not infer anything from the file name.

---

## 2. Manifest

UTF-8 JSON object.

```json
{
  "format": "cls-frames",
  "version": 1,
  "frameStepMs": 10,
  "durationMs": 2000,
  "frameCount": 200,
  "channelCount": 7,
  "scalars": [
    { "key": "cab.level",     "prop": "level", "component": null },
    { "key": "strip.level",   "prop": "level", "component": null },
    { "key": "rw.state",      "prop": "state", "component": null },
    { "key": "front.level",   "prop": "level", "component": null },
    { "key": "front.color.r", "prop": "color", "component": 0 },
    { "key": "front.color.g", "prop": "color", "component": 1 },
    { "key": "front.color.b", "prop": "color", "component": 2 }
  ]
}
```

| Field | Required | Meaning |
|---|---|---|
| `format` | yes | exactly `"cls-frames"` |
| `version` | yes | `1` |
| `frameStepMs` | yes | milliseconds between frames, > 0 |
| `durationMs` | yes | exact song/show length in ms |
| `frameCount` | yes | number of frames in the payload |
| `channelCount` | yes | scalars per frame |
| `scalars` | yes | length must equal `channelCount` |

A scalar entry:

| Field | Meaning |
|---|---|
| `key` | logical name, `<fixture>.<property>`, used by the rig patch |
| `prop` | `"level"`, `"state"` or `"color"` |
| `component` | `0/1/2` for colour, otherwise `null` |

`key` is opaque to the player except for rig lookup. Keep it stable; the rig
patch names channels by it. Keys must be unique in a file.

Channel order is the order of `scalars` and the order of values inside each
frame. A producer may choose any order; the manifest is authoritative.

---

## 3. Values

Every value is an unsigned 16-bit integer. Values are **logical**, not device
codes: no gamma, no 12-bit PWM count, no DMX byte and no calibration is
baked in.

| prop | Authored meaning | Encoded |
|---|---|---|
| `level` | perceived brightness 0..100 % | `round(percent / 100 * 65535)` |
| `state` | boolean relay | `0` or `65535` exactly |
| `color` | encoded component 0..255 | `round(component / 255 * 65535)` |

Consequences:

- Half brightness is `32768`, not `32767` or `32767.5`.
- A switch never has an intermediate value. A player must never fade it.
- `color` components are independent; there is no packed integer.
- A fixture with both level and colour has separate scalars. Colour does not
  imply level: a colour change alone must not switch a lamp on.
- `0` means off/black; `65535` means full.

The player applies gamma, per-channel trim, PWM counts and DMX slot mapping
from its rig patch. Do not pre-apply them.

---

## 4. Time model

- Frame `k` is the value at time `k * frameStepMs`.
- `frameCount = max(1, ceil(durationMs / frameStepMs))`.
- Frames cover `[0, durationMs)`. The last frame is at
  `(frameCount - 1) * frameStepMs`, which is before `durationMs` unless the
  duration is an exact multiple of the step.
- Playback stops at `durationMs`. Do not append a padded blackout frame;
  end-of-show behaviour belongs to the player.
- Lookup at time `t` is `index = floor(t / frameStepMs)`, clamped to the
  frame range. Seeking is constant-time and must not depend on playback
  history. This is why the format is uncompressed and frame-major.

Example: `durationMs = 2005`, step 10 → 201 frames, last frame at 2000 ms,
covering the last 5 ms until the player stops.

A player may refresh an output slower than the frame rate. It sends the
newest due frame; it must not slow show time.

---

## 5. Worked example

Project: 2 s; cab eases in quadratically to 80 % over 1 s; strip rises
linearly to 100 % over 2 s; selector switches on at 1 s; reflector level is
100 % from the start; reflector colour goes `#FF0000` → `#FFCC00` linearly.

Manifest: the one in section 2 (200 frames × 7 channels, 10 ms).
File size: `10 + N + 200 * 7 * 2`.

Values:

| time | frame | cab.level | strip.level | rw.state | front.level | R | G | B |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| 0 ms | 0 | 0 | 0 | 0 | 65535 | 65535 | 0 | 0 |
| 500 ms | 50 | 13107 | 16384 | 0 | 65535 | 65535 | 13107 | 0 |
| 1000 ms | 100 | 52428 | 32768 | 65535 | 65535 | 65535 | 26214 | 0 |
| 1500 ms | 150 | 52428 | 49151 | 65535 | 65535 | 65535 | 39321 | 0 |
| 1990 ms | 199 | 52428 | 65207 | 65535 | 65535 | 65535 | 52166 | 0 |

The last frame is 1990 ms, not 2000 ms: 200 frames at 10 ms cover
`[0, 2000)`.

Cross-checks:

```
node tools/show-project.js golden     # the project values
./pwmtool framecheck example.clsframes
./test/test_frames                    # C reader, same values
```

---

## 6. Reference producer (Python, no dependencies)

This writes the example above. It is deliberately explicit; a real producer
only has to follow sections 1–4.

```python
import json, struct

STEP, DURATION, COUNT = 10, 2000, 200

scalars = [
    ("cab.level", "level", None),
    ("strip.level", "level", None),
    ("rw.state", "state", None),
    ("front.level", "level", None),
    ("front.color.r", "color", 0),
    ("front.color.g", "color", 1),
    ("front.color.b", "color", 2),
]

manifest = {
    "format": "cls-frames", "version": 1,
    "frameStepMs": STEP, "durationMs": DURATION,
    "frameCount": COUNT, "channelCount": len(scalars),
    "scalars": [{"key": k, "prop": p, "component": c} for k, p, c in scalars],
}

def rnd(x):   return int(x + 0.5)            # round half up, like the reference
def lvl(p):   return rnd(max(0.0, min(100.0, p)) / 100.0 * 65535)
def col(c):   return rnd(max(0, min(255, c)) / 255.0 * 65535)

frames = bytearray()
for k in range(COUNT):
    t = k * STEP
    u = min(1.0, t / 1000.0)
    cab = lvl(80.0 * u * u)                 # inQuad
    strip = lvl(100.0 * min(1.0, t / 2000.0))
    rw = 65535 if t >= 1000 else 0
    uc = min(1.0, t / 2000.0)
    g = col(0 + 204 * uc)                   # #00 -> #CC
    row = [cab, strip, rw, 65535, 65535, g, 0]
    frames += struct.pack("<" + "H" * len(row), *row)

head = json.dumps(manifest, separators=(",", ":")).encode("utf-8")
out = bytearray(b"CLSF") + struct.pack("<HI", 1, len(head)) + head + frames
open("example.clsframes", "wb").write(out)
```

Notes:

- The manifest may be pretty-printed; its length is stored, so offsets are
  never guessed.
- Use round-half-up. Python's built-in `round` is half-to-even and differs
  by 1 code on exact .5 cases; the helper above matches the reference
  implementation byte for byte.
- Keep one `struct.pack` shape for the whole file; endianness is LE.

---

## 7. Relationship to FSEQ

FSEQ v2 is the interchange format for xLights/Falcon Player: 8-bit channels,
no names, fixed step. Converting a CLSF file to FSEQ applies
`round(value / 65535 * 255)` per channel and pads to whole 512-channel
universes. Our exporter also writes `<file>.fseq.json` with the scalar keys
so the player can map names; FPP ignores that sidecar.

CLSF keeps 16-bit values and names. Prefer it for the train's 12-bit PWM;
prefer FSEQ when another ecosystem must read the file.

---

## 8. Conformance checklist for a new producer

1. Header fields and magic are exactly as in section 1.
2. `channelCount == len(scalars)`; keys are unique.
3. Payload length is exact; every frame has every channel.
4. `level` uses 0..65535, `state` is only 0/65535, colour components are
   independent.
5. `frameCount == ceil(durationMs / frameStepMs)`.
6. Frame 50 of the example is `cab=13107, strip=16384, rw=0, G=13107`.
7. A seek to frame 50 after reading the end returns the same values.
8. No hardware value (gamma, 4095, 255 DMX) leaks into the file.

If all eight hold, the file plays on the train and on DMX with the matching
rig patch.
