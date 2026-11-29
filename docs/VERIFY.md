# Camera acceptance check

The camera on the test rig is the independent observer. The player is not
asked whether it worked: a known show is played, the camera captures it, and
the image is measured against the binaries that were actually driven.

```
python3 tools/pi_camera_check.py --host linux@192.168.28.170
```

Exit code 0 means every check passed. Artifacts go to
`~/cls-verify/<timestamp>/`:

- `off1.jpg`, `off2.jpg` — reference frames with every output off
- `ch0.jpg` … `ch7.jpg` — each channel at 100 % alone
- `s1.jpg`, `s2.jpg` — the two held states of the played show
- `contact-sheet.png` — all of the above, labelled
- `results.json` — centres, measurements and every check

## What it checks

1. **Every lamp is found by itself.** Each PWM channel is turned on alone and
   the brightest camera change is located. This is how the physical map is
   verified, rather than trusting channel numbers.
2. **Wiring order.** Channels 0,1,2,3,5,6,7 must appear left to right along the
   strip, and channel 4 (the red/white selector) must be physically separate.
3. **Held-state frame playback.** A CLSF show is played through the real
   player:

   | time | cab | strip | selector |
   |---|---|---|---|
   | 0–5 s | 40 % | off | off |
   | 5–10 s | 40 % | 100 % | on |

   Captures at ~2.5 s and ~7.5 s must show: the cab lit in both (and at a
   similar level), the strip going from off to full, and the selector
   switching on.

## Pass criteria used

- Strip x positions strictly increase in the order above.
- Selector centre is at least 40 px away from the strip group.
- Cab is above 20 % of its full-on reference in both states, and the two
  readings differ by less than 30 points.
- Strip is below 20 % in state 1 and above 75 % in state 2.
- Selector is below 15 % in state 1 and above 75 % in state 2.

Brightness is measured relative to that lamp's own full-on frame, so the
camera's exposure and gamma do not need to be calibrated. The camera is set
to manual exposure and white balance during the run and restored afterwards.

## Full song

`tools/pi_rehearsal.py` is the longer gate: it plays a whole song with its
audio, captures several stable moments and checks that one timeline explains
all of them. Procedure and the Jingle Bell Rock result are in
[REHEARSAL.md](REHEARSAL.md).

## Related numeric check (no camera needed)

A colour fixture compiles to DMX slots and is checked through the C sampler:

```
front.level -> slot 100, front.color.r/g/b -> 101/102/103
500 ms:  100=128  101=191  102=64   (50 % level, red 75 %, green 25 %)
1000 ms: 100=255  101=128  102=128  (red and green half way)
```

`./pwmtool framecheck rgb.clsframes rgb.rig.json` on the Pi prints exactly
those values. This verifies the slot mapping and 16-bit → 8-bit conversion,
but not the DMX wire.

## What it does not replace

- Numeric frame/CLS2 conformance (`make test`, `node test/...`) — the camera
  cannot see a 1-code rounding difference.
- DMX: there is no adapter on the bench yet, so DMX stays mock-tested.
- Audio sync: the held states are seconds wide on purpose; this checks the
  output path, not millisecond alignment.

## Last run

`20261129-195914` on `linux@192.168.28.170`:

```
ch0..ch7 centres x = 274,304,339,367, [520 selector], 402,438,468
state1: cab 79.9%, strip 7.5%, selector -0.3%
state2: cab 82.9%, strip 101.2%, selector 99.7%
RESULT: PASS
```
