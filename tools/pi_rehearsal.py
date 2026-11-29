#!/usr/bin/env python3
"""
Full-song rehearsal on the test rig, checked by the camera.

Plays a complete show through the real sequencer with its audio, captures the
rig at stable moments chosen from the frame file, and compares what the camera
sees with what the file says should be lit.

The camera cannot hear the audio, so what is verified is: the right lamps are
lit at the right points of one consistent timeline, and playback runs to the
end. The constant startup latency (ssh + PWM init + audio open) is measured,
not treated as a sync error.

Example:
  python3 tools/pi_rehearsal.py \
      --audio '~/audio/jbr/jingle-bell-rock.mp3' \
      --show  '~/audio/jbr/jbr.clsframes' \
      --checkpoints 9500,30000,64250,101250
"""
import argparse
import json
import os
import struct
import subprocess
import sys
import time
from datetime import datetime

import numpy as np
from PIL import Image, ImageDraw

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from pi_camera_check import Camera, load, lum, peak, CHANNELS

TRAIN_KEYS = ["cab.level", "strip.level", "rp.level", "fp.level",
              "rw.state", "top.level", "left.level", "right.level"]


def read_clsf(path):
    b = open(path, "rb").read()
    if b[:4] != b"CLSF":
        raise SystemExit("not a CLSF file: " + path)
    n = struct.unpack("<I", b[6:10])[0]
    return json.loads(b[10:10 + n]), b[10 + n:]


class Show:
    def __init__(self, path):
        self.manifest, self.data = read_clsf(path)
        self.ch = self.manifest["channelCount"]
        self.step = self.manifest["frameStepMs"]
        self.count = self.manifest["frameCount"]
        self.duration = self.manifest["durationMs"]
        self.index = {}
        for i, s in enumerate(self.manifest["scalars"]):
            self.index[s["key"]] = i

    def value(self, t_ms, key):
        i = self.index.get(key)
        if i is None:
            return 0
        k = min(self.count - 1, max(0, int(t_ms) // self.step))
        return struct.unpack_from("<H", self.data, (k * self.ch + i) * 2)[0]

    def pattern(self, t_ms):
        return tuple(1 if self.value(t_ms, k) > 13000 else 0 for k in TRAIN_KEYS)

    def stable(self, t_ms, window_ms=600):
        p = self.pattern(t_ms)
        for d in (-window_ms, -window_ms // 2, window_ms // 2, window_ms):
            if 0 <= t_ms + d < self.duration and self.pattern(t_ms + d) != p:
                return False
        return True

    def pick_checkpoints(self, n=4):
        cand = []
        for t in range(0, self.duration, 250):
            p = self.pattern(t)
            if 1 <= sum(p) <= 4 and self.stable(t):
                cand.append(t)
        if not cand:
            return []
        picks = []
        for i in range(n):
            target = self.duration * (i + 1) / (n + 1)
            t = min(cand, key=lambda x: abs(x - target))
            if t not in picks:
                picks.append(t)
        return sorted(picks)


def pct(img, centres, off, full, ch):
    x, y = centres[ch]
    lo, hi, v = lum(off, x, y), lum(full[ch], x, y), lum(img, x, y)
    return 100.0 * (v - lo) / max(1.0, hi - lo)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="linux@192.168.28.170")
    ap.add_argument("--repo", default="~/Xmas_show")
    ap.add_argument("--device", default="/dev/video0")
    ap.add_argument("--audio", required=True, help="audio path on the Pi")
    ap.add_argument("--show", required=True, help="CLSF path on the Pi")
    ap.add_argument("--rig", default=None)
    ap.add_argument("--checkpoints", default=None,
                    help="comma separated ms; default: auto from the frames")
    ap.add_argument("--out", default=os.path.expanduser(
        "~/cls-rehearsal/" + datetime.now().strftime("%Y%m%d-%H%M%S")))
    ap.add_argument("--no-build", action="store_true")
    args = ap.parse_args()

    os.makedirs(args.out, exist_ok=True)
    work = "/tmp/cls-rehearsal"
    cam = Camera(args.host, args.device, work, args.out)

    local_show = os.path.join(args.out, "show.clsframes")
    subprocess.run(["scp", "-q", "%s:%s" % (args.host, args.show), local_show], check=True)
    show = Show(local_show)
    print("show: %.2f s, %d frames x %d channels" %
          (show.duration / 1000.0, show.count, show.ch))

    checkpoints = ([int(x) for x in args.checkpoints.split(",") if x.strip()]
                   if args.checkpoints else show.pick_checkpoints())
    if not checkpoints:
        raise SystemExit("no stable checkpoint could be found; pass --checkpoints")
    print("checkpoints:", ", ".join("%.2f s" % (t / 1000.0) for t in checkpoints))

    results = {"host": args.host, "audio": args.audio, "show": args.show,
               "durationMs": show.duration, "checkpoints": [], "ok": False}
    player = None
    try:
        if not args.no_build:
            print("building on", args.host)
            subprocess.run(["ssh", args.host, "cd %s && make -s sequencer" % args.repo],
                           check=True)
        subprocess.run(["ssh", args.host, "mkdir -p %s" % work], check=True)

        cam.setup()
        # Find the lamps once; the camera does not move.
        subprocess.run(["ssh", args.host, "cd %s && ./pwmtool off" % args.repo],
                       stdout=subprocess.DEVNULL, check=False)
        time.sleep(0.4)
        off = (cam.capture("off1") + cam.capture("off2")) / 2.0
        centres, full = {}, {}
        for ch in range(CHANNELS):
            subprocess.run(["ssh", args.host,
                            "cd %s && ./pwmtool set %d 100" % (args.repo, ch)],
                           stdout=subprocess.DEVNULL, check=False)
            time.sleep(0.4)
            img = cam.capture("ch%d" % ch)
            full[ch] = img
            x, y, v = peak(img, off)
            centres[ch] = (x, y)
            results.setdefault("centres", {})[str(ch)] = [x, y, round(v, 1)]
            subprocess.run(["ssh", args.host, "cd %s && ./pwmtool off" % args.repo],
                           stdout=subprocess.DEVNULL, check=False)
            time.sleep(0.1)

        cmd = "cd %s && ./sequencer -L pwm --audio %s --show %s" % (
            args.repo, args.audio, args.show)
        if args.rig:
            cmd += " --rig %s" % args.rig
        print("playing:", cmd)
        t0 = time.time()
        player = subprocess.Popen(["ssh", args.host, cmd],
                                  stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)

        for t in checkpoints:
            wait = t / 1000.0 - 0.25 - (time.time() - t0)
            if wait > 0:
                time.sleep(wait)
            before = time.time() - t0
            img = cam.capture("t%d" % t)
            after = time.time() - t0
            measured = tuple(1 if pct(img, centres, off, full, ch) > 25 else 0
                             for ch in range(CHANNELS))
            pcts = {str(ch): round(pct(img, centres, off, full, ch), 1)
                    for ch in range(CHANNELS)}
            results["checkpoints"].append({
                "nominalMs": t, "captureFromSec": round(before, 2),
                "captureToSec": round(after, 2),
                "measured": list(measured), "percent": pcts,
            })

        out = player.communicate(timeout=max(30, show.duration / 1000.0 + 30))[0]
        elapsed = time.time() - t0
        player = None
        results["elapsedSec"] = round(elapsed, 2)
        print("played %.2f s (show %.2f s)" % (elapsed, show.duration / 1000.0))
        if out:
            tail = [l for l in out.strip().splitlines() if l][-3:]
            print("  player:", " / ".join(tail))

        # One timeline for all checkpoints: find the startup offset that fits
        # every capture, instead of judging each capture in isolation.
        best = None
        for o in range(-2500, 1501, 50):
            scores, expected = [], []
            for rec in results["checkpoints"]:
                ep = show.pattern(rec["nominalMs"] + o)
                mp = tuple(rec["measured"])
                scores.append(sum(1 for a, b in zip(ep, mp) if a == b) / 8.0)
                expected.append(ep)
            worst = min(scores)
            if best is None or worst > best[0]:
                best = (worst, o, scores, expected)
        worst, offset, scores, expected = best
        results["globalOffsetMs"] = offset
        for rec, sc, ep in zip(results["checkpoints"], scores, expected):
            rec["expected"] = list(ep)
            rec["score"] = round(sc, 3)
            rec["actualMs"] = rec["nominalMs"] + offset
            print("  %6.2f s -> %6.2f s  match %.2f  %s vs %s" %
                  (rec["nominalMs"] / 1000.0, rec["actualMs"] / 1000.0, sc,
                   list(ep), rec["measured"]))
        print("startup offset: %+d ms (constant; camera has no audio)" % offset)

        checks = []
        checks.append(("one timeline fits every checkpoint", worst >= 0.85,
                       "worst %.2f at %+d ms" % (worst, offset)))
        checks.append(("played to the end",
                       abs(elapsed - show.duration / 1000.0) < 6.0,
                       "%.1f s vs %.1f s" % (elapsed, show.duration / 1000.0)))
        for name, ok, detail in checks:
            print(("PASS  " if ok else "FAIL  ") + name + "  " + detail)
        results["checks"] = [{"name": n, "ok": bool(o), "detail": d} for n, o, d in checks]
        results["ok"] = all(c[1] for c in checks)

        names = ["off1"] + ["ch%d" % c for c in range(CHANNELS)] + \
                ["t%d" % t for t in checkpoints]
        thumbs = []
        for n in names:
            p = os.path.join(args.out, n + ".jpg")
            if not os.path.exists(p):
                continue
            im = Image.open(p).convert("RGB").resize((320, 240))
            d = ImageDraw.Draw(im)
            d.rectangle([0, 0, 90, 18], fill=(0, 0, 0))
            d.text((4, 3), n, fill=(255, 255, 0))
            thumbs.append(im)
        if thumbs:
            cols = 4
            rows = (len(thumbs) + cols - 1) // cols
            sheet = Image.new("RGB", (cols * 320, rows * 240), (10, 10, 10))
            for k, im in enumerate(thumbs):
                sheet.paste(im, ((k % cols) * 320, (k // cols) * 240))
            sheet.save(os.path.join(args.out, "contact-sheet.png"))

    finally:
        if player is not None:
            try:
                player.kill()
            except Exception:
                pass
        subprocess.run(["ssh", args.host, "cd %s && ./pwmtool off" % args.repo],
                       stdout=subprocess.DEVNULL, check=False)
        cam.restore()
        with open(os.path.join(args.out, "results.json"), "w") as f:
            json.dump(results, f, indent=2)
        print("\nartifacts:", args.out)
        print("RESULT:", "PASS" if results["ok"] else "FAIL")

    return 0 if results["ok"] else 1


if __name__ == "__main__":
    sys.exit(main())
