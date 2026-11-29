# CLS show protocol (v1)

Three files, three jobs. The authoring project is the source; frames are what
the player reads; the rig patch is the only file that mentions hardware.

| File | Written by | Read by | Contains |
|---|---|---|---|
| `song.show.json` | editor, generator, any tool | editor, compiler | fixtures, clips, optional generator recipe |
| `song.clsframes` | compiler | `sequencer` | versioned manifest + logical 16-bit frames |
| `ceremony.rig.json` | the operator | `sequencer` | output devices, patch, calibration |

Classic `.txt` and CLS2 `.cls2` playback stay exactly as they are. They are
*exports*, not the source of truth for a hand-tuned show.

**Why a project file at all:** a CLS2 row has one fade for every channel, and
only linear fades. That is enough for the train, and it is kept unchanged, but
it cannot say "the cab eases up over 1 s while the strip fades linearly for
2 s and the reflector turns from red to gold" as three independent, editable
ideas. The project can; the compiler flattens it to CLS2 for the train.

---

## 1. Project file

UTF-8 JSON, extension `*.show.json`. Unknown keys are ignored; `version`
gates incompatible changes. Schemas and the semantic rules below are the
contract; `show-project.js` is the reference implementation and
`test/test-show-project.js` is the conformance suite.

```json
{
  "format": "cls-show",
  "version": 1,
  "durationMs": 2000,
  "fixtures": [
    { "id": "cab",   "type": "dimmer" },
    { "id": "strip", "type": "dimmer" },
    { "id": "rw",    "type": "switch" },
    { "id": "front", "type": "rgb-dimmer" }
  ],
  "clips": [
    { "id": "cab-rise", "track": "cab.level", "kind": "fade",
      "startMs": 0, "durationMs": 1000, "from": 0, "to": 80,
      "ease": "inQuad", "after": "hold" },

    { "id": "strip-rise", "track": "strip.level", "kind": "fade",
      "startMs": 0, "durationMs": 2000, "from": 0, "to": 100,
      "ease": "linear", "after": "hold" },

    { "id": "select-red", "track": "rw.state", "kind": "set",
      "startMs": 1000, "to": true },

    { "id": "front-on", "track": "front.level", "kind": "set",
      "startMs": 0, "to": 100 },

    { "id": "front-color", "track": "front.color", "kind": "fade",
      "startMs": 0, "durationMs": 2000,
      "from": "#FF0000", "to": "#FFCC00", "ease": "linear", "after": "hold" }
  ]
}
```

### Fixtures

| Type | Properties |
|---|---|
| `dimmer` | `level` 0..100 |
| `switch` | `state` true/false (no fades) |
| `rgb` | `color` `#RRGGBB` |
| `rgb-dimmer` | `level` and `color`, independent |

A fixture's `id` is the name clips and the generator use. Hardware addresses
are **not** part of the project; they live in the rig patch (section 6).

### Clips

A clip is a window on one property. It names either `track` (`fixture.property`)
or a `fixtures` list plus `property` (a group effect).

Common fields: `id`, `startMs`, `durationMs` (0 = instant), `kind`, `after`,
`ease`, and `from`.

- `from` is optional. If omitted, the value visible **immediately before** the
  clip takes the track is captured, so effects chain without a jump.
- `after` is `hold` (keep the end value) or `reveal` (give the track back to
  the lower layer). The default is `hold`, except for `flash`, `chase` and
  `wave`, which are temporary accents and default to `reveal`.
- Group effects accept `stepMs` (chase/wave stagger) and `join` (flourish
  entrance stagger, 0..0.6).

### Ordering

Per track, a clip with a later `startMs` wins; equal starts use the order in
the `clips` array. A clip owns only its own property. Changing a color never
cancels a brightness fade. Ambiguous overlaps are defined, not undefined, but
the editor should point them out.

---

## 2. Evaluation rules

These are normative:

1. **Time** is absolute integer milliseconds from the start of the audio.
   `durationMs` is authoritative and is never rounded to a frame boundary.
2. **Initial state**: level 0, switch off, color black. Color and level are
   independent; setting a color does not turn a fixture on.
3. **At time `t`**, for each track, find the last clip with `startMs <= t`.
   - inside the clip: evaluate its shape at `t`;
   - after the clip: `hold` returns the shape at the clip end, `reveal` falls
     through to the previous clip and evaluates **it at `t`** (not at the
     flash start), repeating until a clip that holds or the initial state.
4. **Seeking** is a pure function of `t`: playing forward, looping and jumping
   backward must all give the same value. No evaluation state is carried
   between samples.
5. **A set** applies from its start and holds. Switches accept only `set`.
6. **Values**: `level` in perceived brightness 0..100, `state` boolean,
   `color` encoded `#RRGGBB`.
7. **Color interpolation** is component-wise in encoded space, which is what
   v1 promises and what the tests check. A future linear-light or hue mode
   must be an explicit field, never a silent change.

### Easing

| Name | f(x) |
|---|---|
| `linear` | `x` |
| `inQuad` | `x²` |
| `outQuad` | `1-(1-x)²` |
| `smoothstep` | `x²(3-2x)` (default) |
| `hold` | `0` until `x = 1` |

All map 0→0 and 1→1 and are clamped to `[0,1]`.

---

## 3. Effect shapes

`u = (t - startMs) / durationMs`, clamped to `[0,1]`; `b` is the captured
`from` (or the explicit `from`); `to`, `peak` default to 100.

**set** — `to`.

**fade** — `b + (to - b) * ease(u)`.

**flash** — accent that returns to the base:

```
attack = 12%, hold = 45%, fall = 43%
u < attack:            b + (peak - b) * u/attack
attack <= u < 57%:     peak
otherwise:             peak + (b - peak) * ease((u-0.57)/0.43)
```

**flourish** — attack, partial dip, swell, sustain, release:

```
attack 8%, dip 6%, swell ends at 40%, hold ends at sustain (default 78%)
u < 0.08:          b + (peak - b) * u/0.08
u < 0.14:          peak - (peak - dip) * (u-0.08)/0.06     (dip default 55)
u < swell:         dip + (peak - dip) * smoothstep((x - join)/(1 - join))
u < sustain:       peak
otherwise:         peak + (b - peak) * smoothstep((u-sustain)/(1-sustain))
```

`join` staggers a group so the gesture expands across the fixtures. `sustain`
is editable in 35..95 % and moves only the hold, not the attack or release.

**chase / wave** — each fixture in the group starts `stepMs` later and decays
from `peak` with time constant `0.7 * stepMs`, over the underlying level.

**envelope** — explicit points `[{ "at": 0..1, "value": ... }]`, linear between
points. This is the escape hatch so another generator can draw any shape
without adopting our named effects.

---

## 4. Generator descriptor (optional)

If `generator` is present, the compiler can reproduce the base clips from the
audio. **The generated clips are also saved**, so opening a show never
re-analyses the song or silently changes because the detector improved.

```json
"generator": {
  "name": "pwm-generator", "revision": 3,
  "profile": "festive", "seed": 1, "sync": 0.6,
  "depth": 1.0, "floor": 3, "hit": 100, "finale": true,
  "cues": { "revealMs": null, "climaxMs": null },
  "analysis": { "sensitivity": 2.5, "bands": ["kick","snare","hihat"] }
}
```

The current generator's policy (implemented in `pwm-generator.js`, described
here so a result can be understood):

- beat grid from tracked beats, sections on bar lines by energy;
- section types by p25/p75 of bar energy;
- per section a lead/support/rest hierarchy and one motif per type
  (`breathe`, `settle`, `shadow`, `pingpong`, `swell`, `answer`, `wave`,
  `power`, `chase`), cycling per section instance;
- hits only on downbeats (light), beats 1 and 3 (mid) or every beat (heavy);
- pairs (left/right, rear/front panto) answer each other; `sync` is the
  probability of moving together and converges at the climax;
- a flourish on the last strong onset, a bright finale with travelling
  contrast, then a staggered fade to black.

Which artistic choices are made is the generator's business. **What a saved
clip means is the protocol's business** and is fixed by section 2.

---

## 5. Compiled frames (`*.clsframes`)

Little-endian binary. Header, JSON manifest, then frames.

| Offset | Size | Field |
|---|---|---|
| 0 | 4 | magic `CLSF` |
| 4 | 2 | version (1) |
| 6 | 4 | manifest length in bytes |
| 10 | n | manifest, UTF-8 JSON |
| 10+n | ... | payload: `frameCount * channelCount` uint16 LE |

Manifest:

```json
{
  "format": "cls-frames",
  "version": 1,
  "frameStepMs": 10,
  "durationMs": 2000,
  "frameCount": 200,
  "channelCount": 7,
  "scalars": [
    { "key": "cab.level", "prop": "level" },
    { "key": "strip.level", "prop": "level" },
    { "key": "rw.state", "prop": "state" },
    { "key": "front.level", "prop": "level" },
    { "key": "front.color.r", "prop": "color", "component": 0 },
    { "key": "front.color.g", "prop": "color", "component": 1 },
    { "key": "front.color.b", "prop": "color", "component": 2 }
  ]
}
```

- Channel order is fixture order, expanded by type (dimmer: 1, switch: 1,
  rgb: 3, rgb-dimmer: 4). The manifest is authoritative; the player does not
  guess from fixture order alone.
- **Values are logical**, not device codes:
  - `level`: `round(v/100 * 65535)`
  - `state`: `0` or `65535`
  - `color`: `round(c/255 * 65535)` per component
- No gamma, PWM count, DMX slot or calibration is baked in. Each output
  applies those once, from the rig patch.
- `frameCount = max(1, ceil(durationMs / frameStepMs))`, so frames cover
  `[0, durationMs)`. Stop at `durationMs`; do not play a padded extra frame.
- Frame index for time `t` is `floor(t / frameStepMs)`, direct lookup. Seek is
  therefore constant-time and independent of playback history.
- Default `frameStepMs` is **10 ms**, matching the train's PWM update. A
  device that refreshes slower keeps sending the newest due frame; it does
  not change show time or slow the other outputs.

### Train export

The same project compiles to `.cls2` for existing players: level/switch
fixtures mapped to channels 0..7, sampled at 10 ms, thinned to rows, and
written with channel 4 as a hard switch. The authored end state is kept; the
exporter does not append a blackout. A DMX-only fixture is reported as
omitted.

---

## 6. Rig patch (separate file)

The patch is the only place that names hardware. A first shape:

```json
{
  "format": "cls-rig", "version": 1,
  "outputs": [
    { "id": "pwm", "type": "pca9685", "device": "/dev/i2c-1",
      "address": "0x40", "frequencyHz": 1000, "gamma": 2.2 },
    { "id": "dmx", "type": "dmx-usb", "device": "auto", "universe": 1 }
  ],
  "map": [
    { "scalar": "cab.level",   "output": "pwm", "channel": 0 },
    { "scalar": "rw.state",    "output": "pwm", "channel": 4 },
    { "scalar": "front.color.r","output": "dmx", "universe": 1, "slot": 100 },
    { "scalar": "front.color.g","output": "dmx", "universe": 1, "slot": 101 },
    { "scalar": "front.color.b","output": "dmx", "universe": 1, "slot": 102 }
  ]
}
```

Rules: PWM channels are 0-based, DMX slots are 1-based; two scalars may not
write one physical slot; the selector is written as a hard 0/100; missing
optional fixtures are reported; a fixture profile (not the song) defines its
R/G/B offsets. `train`, `reflectors` and `ceremony` are separate patch files
over one show.

The patch format is not implemented yet; it is specified here so the frame
format does not grow hardware fields.

---

## 7. Conformance example

The project in section 1. Expected logical values:

| Time | cab.level | strip.level | rw.state | front.color |
|---|---:|---:|---|---|
| 0 ms | 0 | 0 | off | `#FF0000` |
| 500 ms | 20 | 25 | off | `#FF3300` |
| 1000 ms | 80 | 50 | **on** | `#FF6600` |
| 1500 ms | 80 | 75 | on | `#FF9900` |
| 2000 ms | 80 | 100 | on | `#FFCC00` |

`front.level` is 100 from 0 ms. At 10 ms per frame that is 200 frames; the
cab level at 500 ms is code `13107`, the strip `16384`, the selector `0`
(then `65535` at and after 1000 ms), and the reflector green at 500 ms is
`13107` (51/255).

A compiler is conformant when it reproduces these within 1 % / 1 code value,
gives the same values after a backward seek, and keeps the exact
`durationMs` for a song that does not end on a frame boundary (for example
2005 ms → 201 frames).

### Reveal test

Add a 400 ms `flash` on `strip.level` starting at 400 ms with
`after: "reveal"`. At 500 ms the strip is at the flash peak; at 900 ms it is
back on the original fade at **45 %** (900/2000), not at the 20 % it had when
the flash began. That is the difference between an accent and an override.

---

## 8. Status

| Piece | State |
|---|---|
| CLS2 / legacy playback | done, unchanged |
| Project validation, evaluation, clips | done (`show-project.js`) |
| Frame compile + binary reader/writer | done (`show-project.js`, JS) |
| Golden tests | done (`test/test-show-project.js`) |
| Train `.cls2` export from a project | done |
| Editor uses projects for save/open | to build |
| Native (C) frame reader | done (`clsframes.c`, `test/test_frames.c`) |
| Audio-locked playback + output routing | to build |
| Rig patch + DMX output | to build |
| Addressable pixel output | later, after frame playback is proven |

The native reader is implemented and checks the same golden frames as the JS
compiler. The next step is playback: derive show time from the audio actually
played, send the newest due frame to PWM, and add the rig patch and DMX output
on the test rig.
