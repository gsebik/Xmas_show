#!/usr/bin/env python3
"""
Camera acceptance check for the CLS player on the test rig.

The camera is the independent observer: it does not trust the player's own
reported values. The script:

  1. builds a small CLSF show on the dev machine,
  2. finds every lamp by turning it on alone and locating the brightest
     change in the camera image,
  3. checks the wiring order (0,1,2,3,5,6,7 left to right, 4 separate),
  4. plays a held-state frame show through the real player and captures it,
  5. measures the lamps in the images and asserts what should be lit.

Requires: ssh access to the Pi, v4l2-ctl on the Pi, Python 3 + Pillow here.

    python3 tools/pi_camera_check.py --host linux@192.168.28.170

Exit code 0 = pass, 1 = fail. Artifacts (images, contact sheet, results.json)
are written to --out (default: ~/cls-verify/<timestamp>).
"""
import argparse
import json
import os
import re
import struct
import subprocess
import sys
import time
from datetime import datetime

try:
    from PIL import Image, ImageDraw, ImageFilter
    import numpy as np
except ImportError:
    sys.exit("needs Pillow and numpy: python3 -m pip install pillow numpy")

CHANNELS = 8
STRIP = [0, 1, 2, 3, 5, 6, 7]
SELECTOR = 4
CAP_W, CAP_H = 640, 480
PATCH = 14


def run(cmd, check=True, capture=True):
    r = subprocess.run(cmd, shell=isinstance(cmd, str), text=True,
                       stdout=subprocess.PIPE if capture else None,
                       stderr=subprocess.STDOUT if capture else None)
    if check and r.returncode != 0:
        raise RuntimeError("command failed: %s\n%s" % (cmd, r.stdout or ""))
    return r.stdout or ""


def make_clsf(path, duration_ms, scalars, frames):
    header = {
        "format": "cls-frames", "version": 1,
        "frameStepMs": 10, "durationMs": duration_ms,
        "frameCount": len(frames), "channelCount": len(scalars),
        "scalars": [{"key": s[0], "prop": s[1]} for s in scalars],
    }
    hb = json.dumps(header).encode("utf-8")
    out = bytearray(b"CLSF")
    out += struct.pack("<H", 1)
    out += struct.pack("<I", len(hb))
    out += hb
    for row in frames:
        for v in row:
            out += struct.pack("<H", v)
    with open(path, "wb") as f:
        f.write(out)


def state_show(path):
    """0-5 s: cab 40 %, strip 0, selector off.
       5-10 s: cab 40 %, strip 100 %, selector on."""
    count = 1000
    frames = []
    for k in range(count):
        t = k * 10
        cab = 26214                                   # 40 %
        strip = 65535 if t >= 5000 else 0
        rw = 65535 if t >= 5000 else 0
        frames.append((cab, strip, rw))
    make_clsf(path, 10000, [("cab.level", "level"), ("strip.level", "level"),
                            ("rw.state", "state")], frames)


class Camera:
    def __init__(self, host, device, work, local):
        self.host, self.device, self.work, self.local = host, device, work, local
        os.makedirs(local, exist_ok=True)
        run(["ssh", host, "mkdir -p %s" % work])

    def setup(self):
        run(["ssh", self.host,
             "v4l2-ctl -d %s --set-ctrl=auto_exposure=1 "
             "--set-ctrl=exposure_time_absolute=100 "
             "--set-ctrl=white_balance_automatic=0 "
             "--set-ctrl=white_balance_temperature=4600" % self.device],
            check=False)

    def restore(self):
        run(["ssh", self.host,
             "v4l2-ctl -d %s --set-ctrl=auto_exposure=3 "
             "--set-ctrl=white_balance_automatic=1" % self.device], check=False)

    def capture(self, name):
        run(["ssh", self.host,
             "v4l2-ctl -d %s --set-fmt-video=width=%d,height=%d,pixelformat=MJPG "
             "--stream-mmap --stream-skip=3 --stream-count=1 "
             "--stream-to=%s/%s.jpg" % (self.device, CAP_W, CAP_H, self.work, name)])
        run(["scp", "-q", "%s:%s/%s.jpg" % (self.host, self.work, name),
             os.path.join(self.local, name + ".jpg")])
        return load(os.path.join(self.local, name + ".jpg"))


def load(path):
    return np.asarray(Image.open(path).convert("RGB"), dtype=np.float32)


def lum(img, x, y, r=PATCH):
    p = img[max(0, y - r):y + r, max(0, x - r):x + r]
    return float((p * np.array([0.2126, 0.7152, 0.0722])).sum(axis=2).mean())


def smooth_diff(img, ref):
    d = np.abs(img - ref).sum(axis=2)
    return np.asarray(Image.fromarray(np.clip(d, 0, 255).astype(np.uint8))
                      .filter(ImageFilter.BoxBlur(12)), dtype=np.float32)


def peak(img, ref):
    s = smooth_diff(img, ref)
    y, x = np.unravel_index(int(np.argmax(s)), s.shape)
    return int(x), int(y), float(s[y, x])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="linux@192.168.28.170")
    ap.add_argument("--repo", default="~/Xmas_show")
    ap.add_argument("--device", default="/dev/video0")
    ap.add_argument("--out", default=os.path.expanduser("~/cls-verify/" +
                    datetime.now().strftime("%Y%m%d-%H%M%S")))
    ap.add_argument("--no-build", action="store_true")
    args = ap.parse_args()

    os.makedirs(args.out, exist_ok=True)
    work = "/tmp/cls-verify"
    cam = Camera(args.host, args.device, work, args.out)
    results = {"host": args.host, "time": datetime.now().isoformat(),
               "centres": {}, "measurements": {}, "checks": []}

    def check(name, ok, detail=""):
        results["checks"].append({"name": name, "ok": bool(ok), "detail": detail})
        print(("PASS  " if ok else "FAIL  ") + name + ("  " + detail if detail else ""))

    try:
        if not args.no_build:
            print("building on", args.host)
            run(["ssh", args.host, "cd %s && make -s pwmtool" % args.repo])

        show = os.path.join(args.out, "state.clsframes")
        state_show(show)
        run(["scp", "-q", show, "%s:%s/state.clsframes" % (args.host, work)])

        cam.setup()
        run(["ssh", args.host, "cd %s && ./pwmtool off" % args.repo], check=False)
        time.sleep(0.4)

        print("capturing reference and channel walk")
        off1 = cam.capture("off1")
        off2 = cam.capture("off2")
        off = (off1 + off2) / 2.0
        np.save(os.path.join(args.out, "off.npy"), off)

        full = {}
        for ch in range(CHANNELS):
            run(["ssh", args.host, "cd %s && ./pwmtool set %d 100" % (args.repo, ch)])
            time.sleep(0.45)
            img = cam.capture("ch%d" % ch)
            full[ch] = img
            run(["ssh", args.host, "cd %s && ./pwmtool off" % args.repo], check=False)
            time.sleep(0.15)

        for ch in range(CHANNELS):
            x, y, v = peak(full[ch], off)
            results["centres"][str(ch)] = [x, y, round(v, 1)]
            print("  ch%d centre (%d,%d) peak %.0f" % (ch, x, y, v))

        # strip order and the independent selector
        xs = [results["centres"][str(c)][0] for c in STRIP]
        check("strip lamps found in order 0,1,2,3,5,6,7",
              all(xs[i] < xs[i + 1] for i in range(len(xs) - 1)),
              "x = " + ",".join(map(str, xs)))
        sel_x = results["centres"][str(SELECTOR)][0]
        check("selector (ch4) is separate from the strip",
              sel_x > xs[-1] + 40 or sel_x < xs[0] - 40,
              "selector x=%d" % sel_x)

        # held-state frame playback
        print("playing the held-state show through the frame player")
        player = subprocess.Popen(
            ["ssh", args.host, "cd %s && ./pwmtool frames %s/state.clsframes" %
             (args.repo, work)],
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        time.sleep(2.3)
        s1 = cam.capture("s1")
        time.sleep(4.6)
        s2 = cam.capture("s2")
        try:
            out = player.communicate(timeout=12)[0]
        except subprocess.TimeoutExpired:
            player.kill()
            out = ""
        if out and "frames" in out:
            print("  player:", " / ".join(out.strip().splitlines()[-2:]))

        def pct(img, ch):
            x, y = results["centres"][str(ch)][:2]
            lo, hi, v = lum(off, x, y), lum(full[ch], x, y), lum(img, x, y)
            return 100.0 * (v - lo) / max(1.0, hi - lo)

        measurements = {}
        for name, img in (("state1", s1), ("state2", s2)):
            measurements[name] = {str(ch): round(pct(img, ch), 1) for ch in (0, 1, 4)}
            results["measurements"][name] = measurements[name]
            print("  %s: cab %.1f%%, strip %.1f%%, selector %.1f%%" %
                  (name, measurements[name]["0"], measurements[name]["1"],
                   measurements[name]["4"]))

        m1, m2 = measurements["state1"], measurements["state2"]
        check("cab is held at 40 % in both states",
              m1["0"] > 20 and m2["0"] > 20 and abs(m1["0"] - m2["0"]) < 30,
              "%.1f%% -> %.1f%%" % (m1["0"], m2["0"]))
        check("strip is off, then steps to full",
              m1["1"] < 20 and m2["1"] > 75,
              "%.1f%% -> %.1f%%" % (m1["1"], m2["1"]))
        check("selector is off, then switches on",
              m1["4"] < 15 and m2["4"] > 75,
              "%.1f%% -> %.1f%%" % (m1["4"], m2["4"]))

        # contact sheet
        names = ["off1"] + ["ch%d" % c for c in range(CHANNELS)] + ["s1", "s2"]
        thumbs = []
        for n in names:
            p = os.path.join(args.out, n + ".jpg")
            if not os.path.exists(p):
                continue
            im = Image.open(p).convert("RGB").resize((320, 240))
            d = ImageDraw.Draw(im)
            d.rectangle([0, 0, 80, 18], fill=(0, 0, 0))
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
        run(["ssh", args.host, "cd %s && ./pwmtool off" % args.repo], check=False)
        cam.restore()
        results["ok"] = all(c["ok"] for c in results["checks"]) and bool(results["checks"])
        with open(os.path.join(args.out, "results.json"), "w") as f:
            json.dump(results, f, indent=2)
        print("\nartifacts:", args.out)
        print("RESULT:", "PASS" if results["ok"] else "FAIL")

    return 0 if results.get("ok") else 1


if __name__ == "__main__":
    sys.exit(main())
