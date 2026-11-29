# Full-song rehearsal on the test rig

The release Pi is **not** part of this. Rehearsal happens only on the test Pi
(`linux@192.168.28.170`), with the camera watching the rig, and the existing
production files stay untouched.

## Policy

- Production keeps its existing `.txt` show, binary and launch command.
- New choreography is edited as `.show.json` and played as `.clsframes` on the
  test build.
- A song is only considered for release after a full rehearsal passes.
- Nothing is batch-converted. The old `.cls2`/`.txt` stays beside the new
  files as the fallback.

## Procedure

1. **Convert one song** (locally, in the web-editor repository):

   ```bash
   node tools/show-project.js cls2frames audio/jingle-bell-rock.cls2 jbr.clsframes
   node tools/show-project.js cls2project audio/jingle-bell-rock.cls2 jbr.show.json
   ```

   The project is the editable source; the frames are what the player reads.

2. **Copy them next to the audio on the test Pi.** Use names that do not
   trigger the automatic lookup until the show is approved, for example
   `jbr.clsframes` rather than `jingle-bell-rock.clsframes`:

   ```bash
   scp jbr.clsframes jbr.show.json linux@192.168.28.170:~/audio/jbr/
   ```

3. **Rehearse the whole song** with the camera:

   ```bash
   python3 tools/pi_rehearsal.py \
       --audio '~/audio/jbr/jingle-bell-rock.mp3' \
       --show  '~/audio/jbr/jbr.clsframes' \
       --checkpoints 9500,30000,64250,101250
   ```

   Quote the remote paths so the local shell does not expand `~`.

   The script finds the lamps, plays the entire audio and show, captures the
   rig at stable moments, and compares the lit pattern with the frame file.
   Artifacts go to `~/cls-rehearsal/<timestamp>/`.

## What it checks

- **Content at one timeline.** A single startup offset must explain every
  capture: each checkpoint's lit lamps must match the frame file at
  `checkpoint + offset` with a score of at least 0.85 (out of 8 lamps).
- **Playback reaches the end.** Wall time must be within 6 s of the show
  duration, and the player must print `Playback finished`.
- **The startup offset is measured, not judged.** It contains ssh, PCA9685
  init and audio open (~0.75 s here). The camera has no microphone, so A/V
  delay is not measurable from the image; the audio-locked clock is verified
  separately by playback timing.

Checkpoints are chosen where 1–4 lamps are lit and the pattern is stable for
±0.6 s, so a capture can be a few hundred ms late without changing the answer.

## Result — Jingle Bell Rock, 2026-11-29

```
show: 152.18 s, 15219 frames x 8 channels
played 152.51 s (show 152.18 s)
  9.50 s ->   8.75 s  match 1.00
 30.00 s ->  29.25 s  match 1.00
 64.25 s ->  63.50 s  match 1.00
101.25 s -> 100.50 s  match 0.88
startup offset: -750 ms
RESULT: PASS
```

One lamp differed at 101.25 s (the cab read as lit while the file had it off),
which is one of eight; the pattern at that point is otherwise correct and the
other three checkpoints are exact. Artifacts:
`~/cls-rehearsal/20261129-211327/`.

## Release decision

This run proves the new player and the converted frames on the test rig. It
does **not** approve the release Pi. If the show is worth deploying:

1. back up the release binary, the show file and the exact launch command,
2. deploy the same build that passed the rehearsal,
3. run one supervised show,
4. keep the old `.txt` setup ready for rollback.

DMX is a separate decision and needs a real reflector test first.
