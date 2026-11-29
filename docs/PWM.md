# PWM Lighting (PCA9685)

Smooth brightness control for the light show: instead of 8 on/off GPIO lines,
the sequencer can drive an Adafruit **PCA9685 16-channel 12-bit PWM board**
over I2C. Lights can fade, breathe, cross-fade and flash between levels.

The original GPIO mode is unchanged and remains the default. PWM mode is
enabled with `-p` (or `-L pwm`, see below). With `-L auto` the board is used
when it answers and GPIO otherwise.

- [1. Overview](#1-overview)
- [2. Hardware and setup](#2-hardware-and-setup)
- [3. Quick start](#3-quick-start)
- [4. CLS2 file format](#4-cls2-file-format)
- [5. Command reference](#5-command-reference)
- [6. How it works](#6-how-it-works)
- [7. Timing, latency and calibration](#7-timing-latency-and-calibration)
- [8. Tuning guide](#8-tuning-guide)
- [9. Source layout](#9-source-layout)
- [10. Troubleshooting](#10-troubleshooting)
- [11. Limits and future work](#11-limits-and-future-work)

---

## 1. Overview

| | GPIO mode (default) | PWM mode (`-p`) |
|---|---|---|
| Output | 8 GPIO pins, on/off | PCA9685 channels 0..7, 0..100 % |
| Show file | `song.txt` (`TTTT BBBB.BBBB`) | `song.cls2` (keyframes + fades), or legacy `song.txt` |
| Brightness | none | 12-bit, gamma-corrected |
| Fades | none | per-keyframe, any length up to 65.5 s |
| Hardware | direct GPIO | I2C (`/dev/i2c-1`) |

The controller is deliberately "dumb": it knows nothing about music. It plays
brightness keyframes precisely and in sync with the audio. All the artistry
belongs in whatever generates the `.cls2` file.

Output selection is a command-line choice (`-L gpio|pwm|auto`, `-p` = `-L pwm`):

- `gpio` (default): exactly the old behaviour, GPIO only, board untouched.
- `pwm`: the PCA9685 must answer, otherwise the sequencer exits with an
  error. GPIO is never initialised, so a parallel-wired board and the GPIO
  lines can share the lamp drivers.
- `auto`: try the PCA9685, fall back to GPIO with a warning.

Format selection (PWM mode) is **by file name**, not by content:

1. `song.cls2` exists -> parsed as CLS2.
2. otherwise `song.txt` -> parsed as the legacy on/off format and played as
   0 % / 100 %.

Without `-p`, only `song.txt` is read, and it drives the GPIO pins.

## 2. Hardware and setup

### Wiring

| PCA9685 | Raspberry Pi 4 |
|---|---|
| VCC | 3.3 V (pin 1) |
| GND | GND (pin 6) |
| SDA | GPIO 2 / SDA1 (pin 3) |
| SCL | GPIO 3 / SCL1 (pin 5) |
| V+ | LED supply (optional, only for servos/loads on the screw terminal) |

LEDs are on channels 0..7 (`LED0`..`LED7`). Every output has a 220 ohm series
resistor on the Adafruit board; size any further LED current limiting for
your LEDs. The board's default address is **0x40** (solder jumpers A0..A5
change it; use `-A`).

**LED polarity:** outputs are push-pull. If the LED is wired from the output
to GND, 100 % = lit (default). If it is wired from V+ to the output (the
output *sinks* current), brightness appears inverted: add `-I`.

### Enable I2C on the Pi (once)

```bash
sudo apt install -y i2c-tools
sudo raspi-config nonint do_i2c 0
# 400 kHz bus, about 4x faster updates than the 100 kHz default:
echo 'dtparam=i2c_arm_baudrate=400000' | sudo tee -a /boot/firmware/config.txt
sudo reboot
```

Verify after reboot:

```bash
ls /dev/i2c-1            # must exist
i2cdetect -y 1           # chip shows as 40 (and 70, the all-call address)
```

The PCA9685 supports up to 1 MHz (`i2c_arm_baudrate=1000000`) if your wiring
is short and clean.

### Build

```bash
make pwmtool             # bench tool, no audio libraries needed
make sequencer           # full player; needs libasound2-dev libmpg123-dev
make test                # host unit tests (mock device, no hardware)
make setcap              # optional: real-time priority without sudo
```

`make setcap` grants `cap_sys_nice` (real-time scheduling) and
`cap_ipc_lock` (memory locking). `pwmtool` works without them but then runs
at normal priority.

## 3. Quick start

```bash
cd ~/Xmas_show
./pwmtool info              # chip found? prints frequency, bus clock, latency
./pwmtool calibrate         # timing report for this bus
./pwmtool demo              # 19 s demo: breathing, wave, cross-fade, strobe
./pwmtool all 50            # all channels at 50 %
./pwmtool set 3 100         # channel 3 fully on, others off
./pwmtool off
./pwmtool play test/example.cls2

./sequencer -p -m ~/music/ mysong     # plays mysong.mp3 + mysong.cls2
```

## 4. CLS2 file format

Plain text, whitespace separated, `#` starts a comment.

```
CLS2 8                              # header: number of channels (1..16)
# time_ms fade_ms  ch0  ch1  ... ch7        (brightness 0..100 %)
0      0     0    0    ... 0
200    1500  25   25   ... 0         # slow build over 1.5 s
5000   0     100  100  ... 100       # instant hard accent
5080   0     30   30   ... 30        # drop to 30 %, not black
5300   1500  0    0    ... 0         # fade out
```

| Field | Range | Meaning |
|---|---|---|
| `CLS2 N` | 1..16 | Header, must be the first non-comment line. N = columns per row. |
| `time_ms` | 0..16 777 215 | **Absolute** time from show start. Non-decreasing. |
| `fade_ms` | 0..65 535 | Duration of the transition *into* this row's values. `0` = instant. |
| `chX` | 0..100 | Target brightness in percent. Decimals allowed (0.1 % resolution), e.g. `12.5`. |

Semantics:

- **A row starts a transition at `time_ms`.** From whatever the brightness is
  *at that moment* (even in the middle of a previous fade) it moves linearly
  to the targets over `fade_ms`, then holds.
- Before the first row everything is 0.
- The show ends at the last row's `time_ms + fade_ms`.
- **Values are perceived brightness.** The engine applies a gamma curve
  (default 2.2) and fades in the perceptual domain, so a 0 -> 100 fade looks
  even to the eye, and 50 looks about half as bright, not 73 %.
- **`100` is a true 100 % duty cycle** (the chip's full-on bit, solid high,
  no PWM gap). `0` is the chip's full-off bit.
- Several rows with the same timestamp are allowed and are applied in
  order. Each row starts from the value the previous row reached at that
  instant, so a same-time pair can snap one lamp and begin a new fade from
  it (see the worked example below).
- Blinking = rows with `fade 0`. Smooth effects = rows with a fade. There are
  no separate blink/chase commands; those are just sequences of rows.

Limits: up to 200 000 rows per file. Errors (bad number, wrong column count,
value over 100, timestamps going backwards, missing header) abort the load
with the line number.

Tip: because 12-bit PWM with gamma 2.2 maps anything below about 1.5 % to
"off", use 2..3 % as your lowest visible level, or lower `-g` (see tuning).

### Channel map on the train

| Channel | Light |
|---|---|
| 0 | driver cab interior |
| 1 | top edge strip |
| 2 | rear pantograph |
| 3 | front pantograph |
| 4 | red/white selector (relay: 0 or 100 only) |
| 5 | top lamp |
| 6 | left lamp |
| 7 | right lamp |

Channel 4 is a relay, not a dimmer. Drive it only with 0 or 100, and use a
`fade 0` row so it cannot be swept through intermediate values. `-S 4` (the
default) also makes the player ignore any fade on that channel.

### Writing effects from code

A row is **not** a per-channel command. At its `time_ms`, every channel
starts moving from its *current* level towards that row's targets, all over
the same `fade_ms`. Two consequences matter for a generator:

1. **Different lamps need different motion, so you need extra rows.** Insert
   a row at the moment a second lamp must change.
2. **An inserted row must carry the other lamps' in-progress values**, or it
   will interrupt their fades.

For example, to keep the cab at 40 %, swell the strip from 0 to 100 % over
two seconds, and flash the top lamp for 100 ms at the one-second mark:

```
CLS2 8
# time  fade  cab strip rp fp rw top L R
0       0     40  0     0  0  0  0   0 0
0       2000  40  100   0  0  0  0   0 0   # strip starts rising
1000    0     40  50    0  0  0  100 0 0   # top flash; strip carries its 50 %
1000    1000  40  100   0  0  0  100 0 0   # strip continues to 100 % by 2000
1100    0     40  55    0  0  0  0   0 0   # top off; strip carries its 55 %
1100    900   40  100   0  0  0  0   0 0   # strip continues to 2000
```

Resulting levels:

| Time | cab | strip | top |
|---|---|---|---|
| 0 ms | 40 | 0 | 0 |
| 500 ms | 40 | 25 | 0 |
| 1000 ms | 40 | 50 | 100 |
| 1050 ms | 40 | 52.5 | 100 |
| 1100 ms | 40 | 55 | 0 |
| 1500 ms | 40 | 75 | 0 |
| 2000 ms | 40 | 100 | 0 |

Two rows share a timestamp where the strip snaps to its in-progress value;
the second row continues from there. This is the same mechanism the CLS2
writer uses, and the table is checked by both `test/test_cls2.c` here and by
`test/test-cls-format.js` in the web simulator, so a new generator can
verify its output against it.

The web generator (`pwm-generator.js`) does exactly this automatically: it
builds one dense brightness curve per lamp (10 ms steps), then thins the
curves into rows. The browser editor uses the same curves for its Flash,
Fade, Flourish and Chase tools, so hand-made and generated shows obey the
same rules.

### Legacy format (`song.txt`)

Three line forms are accepted, freely mixed:

```
TTTT BBBB.BBBB            relative: hold for TTTT ms
@M:SS.mmm BBBB.BBBB       absolute: switch at that show time
@MILLISECONDS BBBB.BBBB   absolute: switch at that millisecond
```

8 bits, leftmost = channel 0 (`.` optional), `#` starts a comment line. In PWM
mode a pattern is converted on load to 0 %/100 % keyframes (`fade 0`), with
the same 10 ms rounding as the GPIO player; absolute rows become an instant
switch at that time, with the previous pattern held in between and everything
dark before the first one. Existing shows work unchanged, and the files the
web simulator saves (absolute by default) now play in both modes.

## 5. Command reference

### Options (shared by `sequencer -p` and `pwmtool`)

| Option | Default | Description |
|---|---|---|
| `-D dev` | `/dev/i2c-1` | I2C device. `mock` = no hardware (tests, dry runs). |
| `-A addr` | `0x40` | PCA9685 address. |
| `-f hz` | `1000` | PWM carrier frequency, 24..1526 Hz. Rounded to the nearest prescale (1000 -> 1017.25). |
| `-O hz` | `25000000` | Measured oscillator frequency (the chip's clock is about +/-10 %). |
| `-g gamma` | `2.2` | Perceptual curve exponent, 1.0 (linear) .. 4.0. |
| `-I` | off | Invert outputs (LED wired to sink current). |
| `-r hz` | `100` | Engine update rate, 20..500. |
| `-d ms` | `0` | Shift lights **later** by ms (negative = earlier). Audio sync trim. |
| `-k p0,p1,..` | all 100 | Per-channel maximum brightness in percent, e.g. `-k 100,100,60` dims channel 2. |
| `-n N` | `8` | (`pwmtool` only) channels driven, counted from 0. |
| `-S list` | `4` | Switch channels (on/off only). Non-zero targets are applied as 100 % instantly, fades ignored; `-S none` disables. |
| `-v` | off | Verbose: print latency, jitter and I2C statistics. |

### `sequencer`

```
sequencer [-L gpio|pwm|auto] [PWM options] [-m musicdir] [-v] [-o] songname
sequencer --audio FILE --show FILE [-L ...]   # explicit files, no songname
sequencer -L auto -c       # calibrate and exit
sequencer -L auto -t       # run the built-in demo and exit
sequencer -L auto -s on|off  # all channels 100 % / off and exit
```

`-o` turns the lights off when the song ends (default: keep the last state).
SIGINT/SIGTERM always turn the lights off immediately. `-i` (the
direct-control daemon) works with every backend; in PWM mode it maps the
0/1 pattern to 0 %/100 % and reports the last written state on `query`.

### `pwmtool`

| Command | Description |
|---|---|
| `info` | Open the chip, print frequency/bus/latency. |
| `tickcheck [N]` | Flash channel 15, timestamp the edge on GPIO 16, report timing error (see below). |
| `convert IN [OUT]` | Rewrite a legacy show as CLS2 (no hardware needed). |
| `calibrate [N]` | Timing report over N ticks (default 500). |
| `demo` | Built-in test show. |
| `play FILE` | Play a CLS2 file (no audio). |
| `legacy FILE` | Play a legacy `TTTT BBBB.BBBB` file through PWM. |
| `all PERCENT` | All channels to PERCENT (0..100, decimals ok). Values over 100 clamp. |
| `set CH PERCENT` | One channel on, others off. |
| `off` | All channels off. |

## 6. How it works

```
 show file          engine thread (SCHED_FIFO 80, every 10 ms)
 +-----------+      +-----------------------------------------------------+
 | song.cls2 |----->| show time = elapsed + I2C latency - manual delay    |
 +-----------+      |   -> CLS2 interpolation (perceptual, 0.1 % steps)   |
                    |   -> gamma lookup (4097 entries) -> 12-bit          |
                    |   -> per-channel trim (-k)                          |
                    |   -> ONE burst I2C write, only if a value changed   |
                    +-----------------------------------------------------+
                                           |
                       /dev/i2c-1 --> PCA9685 --> LED0..LED7
```

Key points:

- **Absolute-time scheduler.** The thread sleeps with `clock_nanosleep(...,
  TIMER_ABSTIME)`, so there is no accumulated drift, and it evaluates the
  show at the *actual* wake time, so jitter changes timing by microseconds
  but never repeats or skips a keyframe.
- **Single burst.** All 8 channels (34 bytes: address, register, 8 x 4) are
  written in one I2C transaction using the chip's register auto-increment,
  so all channels update together.
- **No redundant traffic.** If no channel changed since the last tick, nothing
  is sent (holds, silent passages).
- **Full-on / full-off bits** give exact 0 % and 100 % with no PWM glitch.
- **Staggered edges.** Each channel's PWM ON edge is offset by 1/16 of the
  period, so a full-bright show does not switch all LEDs at the same instant
  (smaller current surge on the supply).
- **No blink at song start.** If the chip is already configured with the
  requested frequency and polarity, it is left running and not reset.
- **Memory locking.** The thread calls `mlockall` (best effort) to avoid page
  faults during playback.
- **Static data.** Shows are parsed up front, nothing is allocated during
  playback.

Gamma: `PWM = 4095 * (brightness / 100) ^ gamma`. Fades interpolate
brightness linearly *before* this curve.

## 7. Timing, latency and calibration

### Why latency matters

A brightness value computed at time *t* only reaches the chip after the I2C
transaction completes. At startup the engine measures the real duration of a
full 8-channel burst on your bus (median of 50 writes) and evaluates the
show that much **ahead**, so the light changes when the timeline says it
should. This is automatic.

What it does *not* know is your **audio** latency (ALSA buffer, DAC, speaker
distance). Use `-d ms` to trim: positive delays the lights relative to the
timeline; negative advances them.

### Calibration report

```bash
./pwmtool calibrate
```

Measured on the target Pi 4 (400 kHz bus, standard kernel, no real-time
priority):

```
I2C bus clock : 400000 Hz
PWM carrier   : 1017.25 Hz (prescale 5)
Burst         : 8 channels = 34 bytes on wire
Theoretical   : 770.0 us at 400000 Hz
  burst write      min 1760  avg 1956  p99 1966  max 1978 us
  wake jitter      min   66  avg   73  p99   91  max  122 us
  I2C errors: 0
Output latency (compensated automatically): 1.955 ms
Bus occupancy at 100 Hz updates: 19.6 %
Max sustainable update rate: ~511 Hz
```

How to read it:

| Line | Meaning | Healthy |
|---|---|---|
| Burst write | Time for one full update. Theory + Linux driver overhead (here about 1.2 ms extra). | < 25 % of the update period |
| Wake jitter | How late the thread wakes versus its schedule. | well under 1 ms |
| Bus occupancy | burst time / update period. | < 30 % |
| Max sustainable rate | `1 / burst time`. | >= 2x the update rate |
| I2C errors | NACKs / failed writes. | 0 |

The burst time scales with bus clock and channel count:

| Bus clock | Theoretical 8 ch | Practical (400 kHz row measured; others estimated by adding the same ~1.2 ms driver overhead) |
|---|---|---|
| 100 kHz | ~3.1 ms | ~4.3 ms |
| 400 kHz | ~0.77 ms | ~1.95 ms |
| 1 MHz | ~0.31 ms | ~1.5 ms |

### PWM frequency and flicker

The chip's carrier is set by `prescale = round(osc / (4096 * f)) - 1`:

- Range 24..1526 Hz (the chip cannot go higher). Default 1 kHz, giving a
  1017 Hz actual carrier.
- Fine for the eye; cameras and slow-motion video may show banding. The
  intentional blinks in a show are a separate, much slower effect.
- The internal oscillator is nominally 25 MHz but varies about +/-10 % per
  chip. If you measure the output with a scope or frequency counter, pass the
  true value with `-O` for accurate frequency.

### Real-time priority

The engine requests `SCHED_FIFO` priority 80. Without privilege it falls back
to normal priority and says so (`realtime no`). Grant it with:

```bash
make setcap        # or:  sudo setcap cap_sys_nice,cap_ipc_lock+ep ./pwmtool
```

Capabilities must be re-applied after every rebuild. The standard Pi kernel
already gives ~70-130 us wake jitter; an `PREEMPT_RT` kernel (see the main
README) tightens the worst case further. It is not required for this
workload.

## 8. Tuning guide

| Goal | What to do |
|---|---|
| Lights appear before/after the music | `-d 40` (lights 40 ms later) or `-d -40` (earlier). Adjust by ear/eye. |
| Low brightness steps look too dark/coarse | Lower gamma: `-g 1.8`. |
| Mid-tones look too bright | Raise gamma: `-g 2.6`. |
| One group much brighter than the rest (roof strip, headlamps) | `-k 100,100,100,100,60,60,100,100`. |
| LEDs are off when they should be on | Add `-I` (sink-wired LEDs). |
| Visible shimmer on camera | Raise the carrier: `-f 1500` (max). |
| Bus is busy / long burst times | Raise the bus clock (`i2c_arm_baudrate=1000000`), reduce channels (`-n`), or lower `-r 50`. |
| Smoother fades | Fades already interpolate at full precision; raise `-r` to 200 if the burst time allows. |

Design tips for show authors:

- Keep most of the performance between 10 % and 70 %; full brightness then
  reads as a real peak.
- Use `fade 0` rows for percussive hits and drop to 30 % rather than black
  between flashes.
- For public displays, avoid sustained rapid full-train flashing.

## 9. Source layout

| File | Responsibility |
|---|---|
| `src/pca9685.c`, `include/pca9685.h` | Register-level driver: open, configure frequency/polarity, burst write, full-on/off encoding, bus clock lookup. `dev = "mock"` for tests. |
| `src/cls2.c`, `include/cls2.h` | CLS2 + legacy parsers, keyframe precompute, `cls2_eval()` interpolation. Pure computation, no hardware. |
| `src/pwm_engine.c`, `include/pwm_engine.h` | Options, gamma LUT, latency probe, real-time playback thread, calibration, demo show. |
| `src/pwmtool.c` | Standalone bench tool. |
| `src/player.c`, `src/main.c` | Integration: `-p`, file selection, thread start/stop. |
| `test/test_cls2.c` | Host tests: interpolation, mid-fade restarts, legacy conversion, parser errors, mock-device engine run. |
| `test/example.cls2` | Small example show. |

## 10. Troubleshooting

| Symptom | Cause / fix |
|---|---|
| `cannot open /dev/i2c-1: No such file` | I2C is not enabled. See section 2 and reboot. |
| `cannot open ... Permission denied` | Your user must be in the `i2c` group (`sudo usermod -aG i2c $USER`, log in again). |
| `cannot open ... @0x40: Remote I/O error` / probe fails | Chip not answering: check SDA/SCL/GND/VCC, run `i2cdetect -y 1`, verify the address (`-A`). |
| `i2cdetect: command not found` | `sudo apt install i2c-tools`. |
| LEDs always off | Check LED polarity (`-I`), the chip's **OE** pin (must be low/unconnected), and that you drive channels 0..7. |
| LEDs always on at any value | Probably inverted wiring; try `-I`. |
| `realtime no (need cap_sys_nice)` | Run `make setcap` or `sudo setcap ...`; cosmetic unless jitter is high. |
| `I2C errors` in the report | Loose wiring, long cables, or a bus speed too high for the pull-ups; lower `i2c_arm_baudrate`. |
| Lights drift against the music | They should not (absolute time base). Check `-d` and that the audio path latency is constant (`-v` shows ALSA underruns). |
| `Cannot load light show: line N: ...` | Fix the reported line in the `.cls2`. |
| `make sequencer` fails on the Pi | `sudo apt install libasound2-dev libmpg123-dev`. `make pwmtool` never needs them. |
| `bash: ./pwmtool: No such file` | You are not in the project directory (`cd ~/Xmas_show`). |

## 10a. Timing test and switch channels

### Measured timing

Wire PCA9685 channel 15's `PWM` pin to GPIO 16 (physical pin 36; GND is
already shared) and run:

```bash
./pwmtool tickcheck 100
```

The tool self-calibrates the write-to-edge delay, then schedules 100 edges
200 ms apart, writing each one that delay early (the same compensation the
show engine uses) and timestamping the actual edge. It prints the error
against the scheduled time (median/mean/p99/max) and the spread. On the test
Pi: median +117 us, spread 24 us.

### Switch channels

Channel 4 is the red/white relay and is a switch by default: a row with any
non-zero value applies 100 % immediately, a row with 0 turns it off
immediately, and fades are ignored. `-S 4,7` adds channels, `-S none` turns
the behaviour off. This protects a relay from being driven with PWM.

### Metronome files

`python3 test/generate_tick.py` writes `tick.wav`/`tick.mp3`, `tick.txt` and
`tick.cls2`: a click every 500 ms, one lamp chasing per click, every fourth
accented with all lamps. Play the folder in both modes to compare.

## 11. Limits and future work

- One PCA9685, one chip address; 16 channels maximum (CLS2 header allows 1..16,
  the player drives the first `-n` / 8).
- No seek: playback starts at show time 0.
- The GPIO direct-IO daemon (`-i`) is GPIO-only; there is no PWM equivalent.
- The audio output latency is not measured; compensate by hand with `-d`.
- Not implemented: a compact binary CLS2 file, CRC check, per-channel gamma,
  and automatic show generation from audio analysis. The engine is designed
  so these can be added without changing the playback code: a generator only
  needs to write `.cls2` files.
