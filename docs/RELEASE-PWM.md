# Releasing PWM output on the controller (eslinux)

The sequencer supports three light outputs:

| `LIGHT_OUTPUT` | Behaviour |
|---|---|
| `gpio` (default) | unchanged: 8 on/off GPIO lines |
| `pwm` | PCA9685 over I2C; refuses to play if the board is missing |
| `auto` | PCA9685 if it answers, otherwise GPIO |

`GPIO` and the PCA9685 may stay wired in parallel on the same lamp drivers:
in PWM mode the sequencer never touches the GPIO pins (they stay inputs).
The direct-control daemon (`-i`) uses the same backend, mapping 0/1 to
0 %/100 %.

Nothing changes until `LIGHT_OUTPUT` is set in `.env`: with it unset the
controller starts the sequencer exactly as before.

## What changed

- Sequencer (`Xmas_show`): `-L gpio|pwm|auto`, PWM support in the `-i`
  daemon, absolute `@M:SS.mmm` times in legacy `.txt` files.
- Controller (`v43/main.js`): reads `LIGHT_OUTPUT` and `PWM_OPTS` and adds
  the corresponding flags to both the song player and the IO daemon.
  Patch: [`controller-pwm.patch`](controller-pwm.patch) (applies with
  `git apply -p1` from `~/v43-christmas-lights`).

## Steps on the Pi

Do this outside show hours (the schedule is 16:30–21:00).

```bash
cd ~/Xmas_show
make PLATFORM=RPI4 && make -n setcap   # build check; then:

# 1. keep the old player for an instant rollback
cp -a sequencer sequencer.gpio-only

# 2. new player + direct-IO capability (needed for GPIO in -i mode)
make PLATFORM=RPI4
sudo setcap cap_sys_rawio,cap_sys_nice,cap_ipc_lock+ep sequencer

# 3. controller: add LIGHT_OUTPUT / PWM_OPTS to .env
grep -q '^LIGHT_OUTPUT=' ~/v43-christmas-lights/v43/.env || \
  echo 'LIGHT_OUTPUT=auto' >> ~/v43-christmas-lights/v43/.env
# optional extra player flags, e.g. per-channel limits:
#   PWM_OPTS=-k 100,100,80,100,100,100,100,100

# 4. apply the main.js patch (once)
cd ~/v43-christmas-lights && git apply -p1 < /path/to/controller-pwm.patch

# 5. I2C at 400 kHz (needed for low latency; default is 100 kHz)
sudo sed -i 's/^#dtparam=i2c_arm=on.*/dtparam=i2c_arm=on,i2c_arm_baudrate=400000/' \
  /boot/firmware/config.txt
sudo reboot
```

After the reboot:

```bash
ls /dev/i2c-1
i2cdetect -y 1                # PCA9685 shows as 40 (and 70)
cd ~/Xmas_show
./pwmtool info                # chip, carrier, bus clock, measured latency
./pwmtool calibrate           # timing report
./pwmtool set 0 100           # one lamp, polarity check (high = on)
./pwmtool off

sudo systemctl restart v43
journalctl -u v43 -n 30       # "Light output: auto (...)" after restart
```

Then play `test.txt` (the metronome) once with `LIGHT_OUTPUT=gpio` and once
with `pwm`, and compare against the audio by eye or scope. The players use
the same 10 ms tick and the PWM engine compensates for the measured I2C
latency, so with `-d 0` they should match. Use `PWM_OPTS=-d 5` (positive =
lights later) only if a consistent offset shows up.

## Rollback

```bash
# one config change, no rebuild:
sed -i 's/^LIGHT_OUTPUT=.*/LIGHT_OUTPUT=gpio/' ~/v43-christmas-lights/v43/.env
sudo systemctl restart v43

# or the old binary:
cd ~/Xmas_show && cp -a sequencer.gpio-only sequencer
sudo systemctl restart v43
```

The PCA9685 can stay connected; in GPIO mode the sequencer never opens the
I2C device.

## Notes

- `auto` cannot detect the case "board still on the bus but the lamps are
  wired back to GPIO": auto would pick PWM and the lamps would stay dark.
  Set `LIGHT_OUTPUT=gpio` explicitly in that situation.
- `pwm` mode fails loudly instead of falling back, which is what you want
  once the GPIO wiring is removed.
- The PCA9685 is push-pull, high = on with the current drivers; `-I`
  inverts if a channel ever sinks current.
