# Real-Time LED + Music Sequencer

A hard real-time LED and audio sequencer for Raspberry Pi. Synchronizes audio playback (MP3/WAV) with precisely timed LED patterns via GPIO.

## Features

- Real-time operation on Raspberry Pi 1/2/3/4
- Supports MP3 and WAV audio formats
- Dynamic sample rate handling (32kHz, 44.1kHz, 48kHz)
- Direct GPIO register access (memory-mapped)
- Multi-threaded design with SCHED_FIFO real-time scheduling
- LED thread: 10ms period, priority 80
- Audio thread: 30ms period, priority 75
- WAV files: mmap + mlock for hard real-time (no disk I/O during playback)
- MP3 files: ring buffer with ~3 sec pre-buffer for soft real-time
- Graceful shutdown with immediate LED turn-off on SIGTERM/SIGINT
- Optional UDP control mode
- Timing and jitter logging

## Dependencies

```bash
sudo apt-get install libasound2-dev libmpg123-dev
```

## Building

```bash
# For Raspberry Pi 4
make PLATFORM=RPI4

# For Raspberry Pi 1/Zero
make PLATFORM=RPI1

# Set capabilities for non-root execution
make setcap
```

Available platforms: `RPI1`, `RPI2`, `RPI3`, `RPI4`

## Capabilities Setup

The sequencer needs elevated privileges for GPIO access and real-time scheduling. Instead of running as root, use Linux capabilities:

```bash
sudo setcap cap_sys_rawio,cap_sys_nice+ep ./sequencer
```

Or use the Makefile target:
```bash
make setcap
```

This grants:
- `cap_sys_rawio`: GPIO memory mapping
- `cap_sys_nice`: SCHED_FIFO real-time scheduling

Note: Capabilities must be re-applied after each recompile.

## Usage

```bash
# Play a song (loads songname.mp3/.wav and songname.txt from music dir)
./sequencer songname

# Specify custom music directory
./sequencer -m /path/to/music/ songname

# Explicit files (names need not match; format is detected by content)
./sequencer -L auto --audio /path/song.mp3 --show /path/show.cls2
./sequencer -L pwm --audio song.mp3 --show /path/old-show.txt

# Compiled frames (logical 16-bit) and FSEQ, with a rig patch for DMX
./sequencer -L pwm --audio song.mp3 --show song.clsframes
./sequencer -L pwm --audio song.mp3 --show song.fseq --rig ceremony.rig.json

# Verbose mode (print timing stats)
./sequencer -v songname

# Turn all LEDs on and exit
./sequencer -s on

# Turn all LEDs off and exit
./sequencer -s off

# Interactive menu mode
./sequencer
```

## Directory Structure

```
/src        - C source files
/include    - Header files
/test       - Test files
```

## LED Pattern Format

Pattern files (`.txt`) must match the audio filename. Each line:

```
TTTT BBBB.BBBB          # relative: hold this pattern for TTTT ms
@M:SS.mmm BBBB.BBBB     # absolute: switch at this show time
@MILLISECONDS BBBB.BBBB # absolute: switch at that many ms
```

- `TTTT`: Duration in milliseconds (minimum 10ms)
- `@...`: Absolute time; a gap before it holds the previous pattern (the
  show starts dark), so the file lines up with the audio at any point.
  These are the two absolute forms the web simulator saves. All three forms
  can be mixed freely; `#` starts a comment line.
- `BBBB.BBBB`: 8-bit LED pattern (1=on, 0=off), dot is optional separator,
  leftmost bit = channel 0 (the web simulator writes `7654.3210`, so the
  leftmost character is the cab channel)

Example:
```
0100 1010.1100
0050 0101.0011
0200 1111.1111
```

## PWM mode (PCA9685, `-p`)

> Full documentation: [docs/PWM.md](docs/PWM.md)

Instead of 8 on/off GPIO lines, the lights can be driven by an Adafruit
PCA9685 16-channel 12-bit PWM board over I2C (channels 0..7 by default), so
lights can fade, breathe and flash between levels rather than only on/off.

```bash
make pwmtool                 # standalone bench tool, no audio libs needed
./pwmtool info               # chip found? frequency, bus clock, latency
./pwmtool calibrate          # latency / jitter report for this bus
./pwmtool demo               # breathing, wave, cross-fade, strobe
./pwmtool all 50             # all channels at 50% (perceptual)
./pwmtool set 3 100          # only channel 3 fully on
./pwmtool all 12.5           # decimals are fine
./pwmtool tickcheck 50       # scheduled vs measured edge timing (wire needed)
./pwmtool framecheck song.clsframes      # print PWM/DMX values, no hardware
./pwmtool -D mock frames song.clsframes  # play frames on the bench clock
./pwmtool rig train.rig.json             # write the default train rig

./sequencer -p songname      # plays songname.cls2 (else legacy songname.txt)
./sequencer -p -c            # calibrate;  -p -t  demo;  -p -s on|off
make test                    # host unit tests (no hardware)
```

### Choosing the output (`-L`)

`-p` is a shortcut for `-L pwm`. `-L` picks the backend explicitly:

| `-L` | Behaviour |
|---|---|
| `gpio` | default, unchanged: 8 on/off GPIO lines |
| `pwm` | PCA9685 required; exits with an error if the board is missing |
| `auto` | PCA9685 if it answers, otherwise GPIO |

In PWM mode the GPIO lines are not touched at all (not even switched to
outputs), so GPIO and the PCA9685 can stay wired in parallel on the same
lamp drivers and only the active backend drives them. That makes swapping
back a matter of unplugging the board and setting `-L gpio` (or `auto` with
it unplugged). `-i` works with either backend: the direct-control daemon
maps its 0/1 pattern to 0 %/100 %, with the same 10 ms timing as GPIO.

PWM options (both tools): `-D dev` (default `/dev/i2c-1`, `mock` = no
hardware), `-A 0x40`, `-f 1000` carrier Hz, `-g 2.2` gamma, `-I` invert for
sink-wired LEDs, `-r 100` engine rate, `-d ms` audio-sync trim,
`-k 100,100,60,...` per-channel max % (e.g. dim a too-bright strip),
`-O hz` measured oscillator.

### Switch channels

The red/white relay on channel 4 must not be driven at intermediate duty
cycles. It is a **switch** by default: any non-zero brightness in a row is
applied as 100 % instantly and a row with 0 turns it off instantly, whatever
the fade says. `-S` changes which channels behave that way (`-S none` to
disable). The website follows the same rule, so a file written with e.g. 40 %
on channel 3 lights the relay fully rather than buzzing at 40 %.

### Metronome timing test

`test/generate_tick.py` writes a matching `tick.wav`/`tick.mp3`, `tick.txt`
and `tick.cls2` (a click every 500 ms, chase through the lamps, accent every
4th beat). Play the same folder with `-L gpio` and `-L pwm` and the lamps
should hit the clicks identically.

For a measured check, wire PCA9685 channel 15 (`PWM` pin) to GPIO 16
(physical pin 36, GND already shared) and run:

```bash
./pwmtool tickcheck 100
```

It flashes channel 15 on a 200 ms schedule, timestamps the edge on GPIO 16,
and reports the error against the scheduled time plus the spread. `-G` and
`-C` choose another GPIO/channel.

### Camera acceptance check

The test rig's camera is used as an independent observer of the output path:

```bash
python3 tools/pi_camera_check.py --host linux@192.168.28.170
```

It finds every lamp by turning it on alone, checks the physical order and the
separate selector, then plays a held-state frame show and measures the
captures. Exit code 0 = pass; images and `results.json` go to
`~/cls-verify/<timestamp>/`. See [docs/VERIFY.md](docs/VERIFY.md).

For a complete song, `tools/pi_rehearsal.py` plays the audio and frames
together and checks the camera at stable moments across the song; see
[docs/REHEARSAL.md](docs/REHEARSAL.md).

### Compiled frames and FSEQ

A project (`*.show.json`) compiles to `.clsframes` (our own 16-bit logical
container) or `.fseq` (8-bit FSEQ v2 for xLights/FPP and DMX gateways).
Hardware addresses live in a rig patch (`*.rig.json`), never in the show.
The web editor has `Frames`, `FSEQ` and `Export rig` buttons, plus a
Reflectors panel for `rgb` / `rgb-dimmer` fixtures with colour and level cues.

- [docs/CLSF-FORMAT.md](docs/CLSF-FORMAT.md) — producer guide, byte layout and
  a reference writer that reproduces the conformance file byte for byte.
- [docs/SHOW-FORMAT.md](docs/SHOW-FORMAT.md) — the project format.


`--show` chooses the loader by content, so `.txt`, `.cls2`, `.clsframes` and
`.fseq` all play, and existing files are unchanged. By song name the lookup
order is `<song>.clsframes`, `<song>.fseq`, `<song>.cls2`, `<song>.txt`, so a
converted show is picked up automatically and CLS2 remains the fallback.
With audio, the frame player is clocked from the ALSA playback position;
without audio it runs on a monotonic clock.

### CLS2 file format (`<song>.cls2`)

```
CLS2 8                      # header: number of channels (1..16)
# time_ms fade_ms  ch0 ch1 ... ch7      (brightness 0..100 %, decimals ok)
0      0     0   0    ...
1000   500   100 12.5 ...     # at t=1.0 s, fade to these over 500 ms
```

- Absolute timestamps (non-decreasing), 1 ms resolution; `fade 0` = instant.
- A new line during a running fade starts from the *current* brightness.
- Values are perceptual: the engine applies gamma (2.2) and interpolates in
  the perceptual domain, so fades look linear. 100 -> true 100 % duty (full-on bit).
- Legacy pattern files still play in PWM mode (as 0/100 %), including the
  `@M:SS.mmm` / `@ms` absolute forms, and map leftmost bit -> channel 0,
  same as the GPIO wiring order.
- See `test/example.cls2`.

### How timing works

Every 10 ms (SCHED_FIFO 80, `-r` to change) the engine evaluates the show,
applies gamma + trim, and sends **one** burst I2C write for all channels, and
only if something changed. At start it measures the real transaction time of
that burst on your bus and evaluates the show that far ahead, so the light
*lands* when the timeline says. `-d` adds a manual trim (lights later) to line
the show up with ALSA output latency. `./pwmtool calibrate` reports the I2C
clock (from the device tree), burst time, jitter and max sustainable rate.

Burst time (8 ch = 34 bytes): ~3.1 ms at 100 kHz, ~0.8 ms at 400 kHz. Prefer
400 kHz: add `dtparam=i2c_arm=on,i2c_arm_baudrate=400000` to
`/boot/firmware/config.txt`. The PCA9685 tops out at ~1.5 kHz PWM (not
4-10 kHz) and its oscillator is +/-~10%, so use `-O` if you measure it.
Channel ON edges are staggered to avoid a current surge when many lights
light at once.

## Hardware Requirements

- Raspberry Pi (1/2/3/4)
- 8 LEDs connected to GPIO pins
- Audio output (3.5mm jack or HDMI)
- ALSA-compatible audio

## Signal Handling

The sequencer handles SIGTERM and SIGINT for graceful shutdown:

1. Signal handler immediately turns off all LEDs via GPIO
2. Sets `stop_requested` flag for threads to check
3. Threads exit their loops after current sleep cycle
4. Main thread waits for threads to join
5. Final GPIO cleanup and exit

This ensures LEDs are turned off immediately when playback is stopped externally (e.g., via the v43 controller).

## Integration with v43-christmas-lights

This sequencer is designed to work with the v43-christmas-lights Node.js controller. The controller spawns the sequencer as a child process for each song playback and sends SIGTERM to stop playback.

See `/home/linux/v43-christmas-lights/` for the controller setup.

---

## Technical Reference: How It Works

### Architecture Overview

```
    [Main Thread]
         |
         | spawns threads
         |
    +----+--------+--------------+
    |             |              |
    v             v              v
+--------+   +--------+   +------------+
|  LED   |   | Audio  |   |  Decoder   | (MP3 only)
| Thread |   | Thread |   |   Thread   |
+--------+   +--------+   +------------+
    |             |              |
    | reads       | reads        | writes
    v             v              v
+--------+   +---------------------+
|Pattern |   | mmap'd WAV         |
| Array  |   |        or          |
+--------+   | Ring Buffer (MP3)  |
    |        +---------------------+
    |             |
    | writes      | writes
    v             v
[GPIO pins]  [ALSA/Speaker]
```

### Real-Time Scheduling (SCHED_FIFO)

The program uses Linux's SCHED_FIFO (First-In-First-Out) real-time scheduling policy:

- **LED thread**: Priority 80 (highest) - ensures LED timing is never interrupted
- **Audio thread**: Priority 75 - high priority but yields to LED thread
- **Decoder thread**: Normal priority - runs in background filling buffer

SCHED_FIFO threads preempt all normal processes and run until they voluntarily yield via `clock_nanosleep()`.

Both real-time threads use **absolute time sleeps** to prevent timing drift:

```c
clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next_time, NULL);
// do work...
next_time.tv_nsec += PERIOD_MS * 1000000;  // schedule next wake
```

### Audio Playback

**WAV files (hard real-time):**
1. File is `mmap()`'d into memory at startup
2. `mlock()` pins it to RAM - prevents page faults during playback
3. Audio thread reads directly via `memcpy()` - no disk I/O during playback

**MP3 files (soft real-time):**
1. Decoder thread calls `mpg123_read()` to decode MP3 → PCM
2. Decoded samples written to ring buffer (~3 seconds capacity)
3. Audio thread reads from ring buffer
4. 100ms pre-buffer before playback starts

**ALSA configuration:**
- Period size: ~10ms of audio (e.g., 480 frames at 48kHz)
- Buffer size: ~120ms (12 periods) - provides tolerance for scheduling jitter
- Audio thread writes samples via `snd_pcm_writei()`
- Hardware consumes buffer via DMA at constant rate

### GPIO Control

The program uses memory-mapped GPIO for minimal latency:

1. Opens `/dev/gpiomem` and maps GPIO registers into userspace
2. Writes directly to GPSET0/GPCLR0 registers (no syscalls)
3. `__sync_synchronize()` memory barrier ensures write ordering

### RT_PREEMPT Kernel

For best real-time performance, use an RT_PREEMPT kernel. This makes the Linux kernel fully preemptible.

| Kernel Type | Typical Jitter | Worst-Case Jitter |
|-------------|----------------|-------------------|
| Standard    | 10-100 µs      | 1-10 ms (spikes)  |
| RT_PREEMPT  | 10-50 µs       | 50-150 µs         |

**Benefits of RT_PREEMPT:**
- Hardware interrupt handlers become preemptible kernel threads
- Your SCHED_FIFO threads can preempt most interrupt handlers
- Full priority inheritance prevents priority inversion
- Consistent timing even under system load

**When you need RT_PREEMPT:**
- Running other services alongside the sequencer
- Need guaranteed timing for professional light shows
- Verbose mode (`-v`) shows frequent deadline misses

**Standard kernel is usually fine if:**
- Raspberry Pi is dedicated to this program
- Low system load
- Occasional small glitches are acceptable

### Installing RT Kernel on Raspberry Pi OS (kernel v6.12+)

```bash
# Install the RT kernel package
sudo apt install linux-image-rpi-v8-rt

# Edit boot configuration
sudo vim /boot/firmware/config.txt

# Add this line near the top (after initial comments):
kernel=kernel8_rt.img

# Reboot to use the RT kernel
sudo reboot
```

**Verify RT kernel is active:**
```bash
uname -a
# Should show "PREEMPT_RT" in the output

cat /sys/kernel/realtime
# Returns "1" if RT_PREEMPT is active
```
