#!/usr/bin/env python3
"""End-to-end test of niri-snip in a nested Niri session.

    python3 tests/e2e.py [BUILD_DIR]        (normally: make test)

The outer half starts `dbus-run-session -- niri` as a window of the current Wayland session,
with its own runtime directory, a generated picture shown fullscreen by mpv as the screen content
and no files of the user. Niri starts the inner half (this file with --inner), which drives the
programs with a virtual pointer and wtype, reads the screen back with grim and compares pixels.
Results go to a file; the outer half prints them. Exit status 0 only if every case passed.

Needs: niri, dbus-run-session, mpv, wl-clipboard, wtype, grim, python-pillow, a running Wayland
session to host the nested one. Environment: NIRI_SNIP_E2E_KEEP=1 keeps the temp directory,
NIRI_SNIP_E2E_DEMO=FILE saves the picture used in the README.
"""
import glob
import io
import json
import os
import random
import re
import shutil
import signal
import subprocess
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TIMEOUT = 300  # the whole nested session, seconds
SCALE = 2.25
# grim is not pixel-exact: its picture is one row shorter than the capture, and it resamples. So
# "equal" below means a mean difference under TOL (0..255); a picture shifted by a few pixels
# scores 15 or more, which the cases check as well.
TOL = 1.5
TOL_PICTURE = 3.0  # for the high-contrast test pattern, where the resampling shows more


def make_background(path, width, height):
    """A picture with edges and texture everywhere, so that a shift of one pixel is visible."""
    from PIL import Image, ImageDraw, ImageFont
    rnd = random.Random(7)
    img = Image.new("RGB", (width, height))
    px = img.load()
    for y in range(height):  # diagonal gradient
        for x in range(0, width, 1):
            t = (x / width * 0.6 + y / height * 0.4)
            px[x, y] = (int(30 + 40 * t), int(50 + 90 * t), int(90 + 110 * (1 - t)))
    d = ImageDraw.Draw(img)
    font = ImageFont.load_default(size=max(14, width // 60))
    for _ in range(90):  # cards
        w, h = rnd.randint(width // 14, width // 5), rnd.randint(height // 14, height // 5)
        x, y = rnd.randint(0, width - w), rnd.randint(0, height - h)
        col = tuple(rnd.randint(40, 235) for _ in range(3))
        d.rounded_rectangle((x, y, x + w, y + h), radius=rnd.randint(2, 14), fill=col, outline=(255, 255, 255), width=2)
        d.text((x + 8, y + 6), "card %d" % rnd.randint(100, 999), fill=(20, 20, 20), font=font)
        for k in range(1, 5):
            d.line((x + 8, y + 10 + k * height // 60, x + w - 8, y + 10 + k * height // 60 + rnd.randint(-6, 6)),
                   fill=tuple(rnd.randint(0, 255) for _ in range(3)), width=2)
    for _ in range(400):  # dots and short strokes
        x, y, r = rnd.randint(0, width), rnd.randint(0, height), rnd.randint(2, 7)
        d.ellipse((x - r, y - r, x + r, y + r), fill=tuple(rnd.randint(0, 255) for _ in range(3)))
    img.save(path)


# ---------------------------------------------------------------- outer half

def outer():
    build = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 and not sys.argv[1].startswith("--") else os.path.join(ROOT, "build"))
    missing = [t for t in ("niri", "dbus-run-session", "mpv", "wtype", "grim", "wl-paste", "wl-copy", "timeout")
               if not shutil.which(t)]
    for f in ("niri-snip", "niri-snipd", "vpointer"):
        if not os.access(os.path.join(build, f), os.X_OK):
            missing.append(os.path.join(build, f) + " (run make)")
    try:
        import PIL  # noqa: F401
    except ImportError:
        missing.append("python-pillow")
    if not os.environ.get("WAYLAND_DISPLAY"):
        missing.append("a running Wayland session (WAYLAND_DISPLAY) to host the nested Niri")
    if missing:
        print("e2e: cannot run, missing: " + ", ".join(missing), file=sys.stderr)
        print("e2e: wtype and grim may be put on PATH from any directory", file=sys.stderr)
        return 2

    tmp = tempfile.mkdtemp(prefix="niri-snip-e2e-")
    run = os.path.join(tmp, "run")
    os.makedirs(run, mode=0o700)
    host = os.environ["WAYLAND_DISPLAY"]
    if not os.path.isabs(host):
        host = os.path.join(os.environ.get("XDG_RUNTIME_DIR", ""), host)
    cfg = os.path.join(tmp, "config.kdl")
    with open(cfg, "w") as f:
        f.write(f'''output "winit" {{ scale {SCALE}; }}
hotkey-overlay {{ skip-at-startup; }}
animations {{ off; }}
prefer-no-csd
layout {{
    gaps 0
    focus-ring {{ off; }}
    border {{ off; }}
}}
spawn-at-startup "{sys.executable}" "-B" "-I" "{os.path.abspath(__file__)}" "--inner" "{tmp}" "{build}"
''')
    env = {k: v for k, v in os.environ.items()
           if not k.startswith(("QT_", "NIRI_", "XDG_SESSION", "DBUS_")) and k not in ("WAYLAND_SOCKET", "DISPLAY")}
    env.update(XDG_RUNTIME_DIR=run, WAYLAND_DISPLAY=host, HOME=os.path.join(tmp, "home"),
               XDG_CONFIG_HOME=os.path.join(tmp, "home/.config"), XDG_DATA_HOME=os.path.join(tmp, "home/share"),
               XDG_CACHE_HOME=os.environ.get("XDG_CACHE_HOME", os.path.expanduser("~/.cache")),
               LC_ALL="C.UTF-8", LANG="C.UTF-8", RUST_BACKTRACE="1")
    os.makedirs(env["HOME"])
    if os.environ.get("NIRI_SNIP_E2E_DEMO"):
        env["NIRI_SNIP_E2E_DEMO"] = os.environ["NIRI_SNIP_E2E_DEMO"]
    ok = subprocess.run(["niri", "validate", "-c", cfg], capture_output=True, env=env)
    if ok.returncode:
        print("e2e: the generated niri config is invalid:\n" + (ok.stdout + ok.stderr).decode(errors="replace"), file=sys.stderr)
        return 2
    print(f"e2e: starting a nested niri (timeout {TIMEOUT} s, temp dir {tmp})", flush=True)
    log = open(os.path.join(tmp, "niri.log"), "w")
    proc = subprocess.Popen(["dbus-run-session", "--", "niri", "-c", cfg], env=env, stdout=log, stderr=log,
                            start_new_session=True)
    try:
        proc.wait(TIMEOUT)
    except subprocess.TimeoutExpired:
        print("e2e: timeout, ending the nested session", file=sys.stderr)
    finally:
        kill_session(proc, run)
    results = os.path.join(tmp, "results.txt")
    lines = open(results).read().splitlines() if os.path.exists(results) else []
    print("\n".join(lines))
    failed = [l for l in lines if l.startswith(("FAIL", "ERROR"))]
    complete = bool(lines) and lines[-1] == "DONE"
    ok = complete and not failed
    if not ok:
        # A hidden window gets about one frame per second, which breaks every click and wheel timing.
        print("e2e: keep the test window visible for the whole run; if it was hidden, run the test again", file=sys.stderr)
    if not complete:
        print("e2e: the test did not finish; see " + tmp, file=sys.stderr)
    elif failed:
        print(f"e2e: {len(failed)} case(s) FAILED", file=sys.stderr)
    else:
        print("e2e: all cases passed")
    if not ok:
        print("e2e: keeping " + tmp, file=sys.stderr)
    elif not os.environ.get("NIRI_SNIP_E2E_KEEP"):
        shutil.rmtree(tmp, ignore_errors=True)
    return 0 if ok else 1


def kill_session(proc, run):
    """End niri and everything that was started inside (the daemon starts its own session)."""
    try:
        os.killpg(proc.pid, signal.SIGTERM)
    except ProcessLookupError:
        pass
    for _ in range(50):
        left = session_pids(run)
        if not left and proc.poll() is not None:
            return
        time.sleep(0.1)
    for pid in session_pids(run):
        try:
            os.kill(pid, signal.SIGKILL)
        except ProcessLookupError:
            pass
    try:
        os.killpg(proc.pid, signal.SIGKILL)
    except ProcessLookupError:
        pass


def session_pids(run):
    pids = []
    for e in glob.glob("/proc/[0-9]*/environ"):
        try:
            if ("XDG_RUNTIME_DIR=" + run).encode() in open(e, "rb").read().split(b"\0"):
                pids.append(int(e.split("/")[2]))
        except OSError:
            pass
    return [p for p in pids if p != os.getpid()]


# ---------------------------------------------------------------- inner half

def inner(tmp, build):
    from PIL import Image, ImageChops, ImageStat
    results = open(os.path.join(tmp, "results.txt"), "w", buffering=1)
    failures = []

    def say(line):
        print(line, file=results)

    def check(name, ok, detail=""):
        say(("PASS " if ok else "FAIL ") + name + (" | " + str(detail) if detail != "" else ""))
        if not ok:
            failures.append(name)
        return ok

    client, daemon, vpointer = (os.path.join(build, n) for n in ("niri-snip", "niri-snipd", "vpointer"))
    shots = os.path.join(tmp, "shots")
    saved = os.path.join(tmp, "saved")
    os.makedirs(shots)
    runtime = os.environ["XDG_RUNTIME_DIR"]
    dlog = os.path.join(tmp, "daemon.log")
    counter = os.path.join(tmp, "clicks")
    open(counter, "w").close()
    editor = os.path.join(tmp, "editor.sh")
    with open(editor, "w") as f:
        f.write(f'#!/bin/sh\ncp "$1" "{tmp}/edited.png" && echo "$1" > "{tmp}/edited.path"\n')
    os.chmod(editor, 0o755)
    env = {**os.environ, "NIRI_SNIP_TIMING": "1", "QT_FORCE_STDERR_LOGGING": "1", "NIRI_SNIP_DIR": saved,
           "NIRI_SNIP_EDITOR": editor}

    def sh(*a, **k):
        return subprocess.run(a, capture_output=True, timeout=15, **k)

    def niri(*a):
        return sh("niri", "msg", *a).stdout.decode()

    def wait(f, t=6.0):
        end = time.time() + t
        while time.time() < end:
            r = f()
            if r:
                return r
            time.sleep(0.02)
        return None

    def snip(*a, cwd=None, e=None):
        # stdout and stderr go to files: the daemon, started by the first call, inherits them
        with open(dlog, "ab") as lf:
            return subprocess.run([client, *a], env=e or env, stdin=subprocess.DEVNULL, stdout=lf, stderr=lf,
                                  timeout=15, cwd=cwd)

    layers = lambda: niri("layers")
    up = lambda: '"niri-snip"' in layers()
    pinned = lambda: '"niri-snip-pins"' in layers()
    windows = lambda: json.loads(niri("-j", "windows"))
    gone = lambda: bool(wait(lambda: not up(), 4))
    unpinned = lambda: bool(wait(lambda: not pinned(), 4))
    key = lambda *a: sh("wtype", *a)
    log = lambda: open(dlog, errors="replace").read()

    def grim(name):
        f = os.path.join(shots, name + ".png")
        sh("grim", f)
        return Image.open(f).convert("RGB")

    def diff(a, b):
        if a.size != b.size:
            return 999.0
        return round(sum(ImageStat.Stat(ImageChops.difference(a, b)).mean) / 3, 3)

    seen = [None]

    def clip(t=3.0):
        """The picture on the clipboard once it differs from the one read last time."""
        def get():
            c = sh("wl-paste", "-t", "image/png").stdout
            return c if c and c != seen[0] else None
        c = wait(get, t)
        seen[0] = c or seen[0]
        return Image.open(io.BytesIO(c)).convert("RGB") if c else None

    def set_clip(path):
        with open(path, "rb") as f:
            subprocess.run(["wl-copy", "-t", "image/png"], stdin=f, stdout=subprocess.DEVNULL,
                           stderr=subprocess.DEVNULL, timeout=10)
        seen[0] = None
        time.sleep(0.3)

    cases = []

    def case(f):
        cases.append(f)
        return f

    try:
        # ---- the stage: a fullscreen picture, and a count of the clicks that reach it
        out = list(json.loads(niri("-j", "outputs")).values())[0]["logical"]
        W, H = out["width"], out["height"]
        make_background(os.path.join(tmp, "bg.png"), round(W * SCALE), round(H * SCALE))
        mouse = lambda c: sh(vpointer, str(W), str(H), input=c.encode())
        with open(os.path.join(tmp, "input.conf"), "w") as f:
            f.write(f'MBTN_LEFT run sh -c "echo click >> {counter}"\n')
        mpv = subprocess.Popen(["mpv", "--no-config", "--fs", "--no-osc", "--no-terminal", "--force-window=yes",
                                "--image-display-duration=inf", "--loop-file=inf", "--no-input-default-bindings",
                                "--cursor-autohide=no", "--gpu-sw=yes", f"--input-conf={os.path.join(tmp, 'input.conf')}",
                                "--title=e2e-background", os.path.join(tmp, "bg.png")],
                               stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        if not wait(lambda: windows(), 20):
            raise RuntimeError("the background window did not open")
        time.sleep(1.5)
        ref = grim("ref")
        time.sleep(0.5)
        check("stage: the screen is stable", diff(ref, grim("ref2")) == 0)
        s = ref.width / W
        X0, Y0, X1, Y1 = int(W * .15), int(H * .4), int(W * .6), int(H * .65)
        sel_px = (round(X0 * s), round(Y0 * s), round((X1 - X0) * s), round((Y1 - Y0) * s))
        cx, cy = (X0 + X1) // 2, (Y0 + Y1) // 2
        base_windows = len(windows())
        bg_clicks = lambda: len(open(counter).read().split())

        def best(img, ox, oy, scale=1.0):
            """Lowest difference of img against the screen near (ox, oy); +-1 pixel is allowed."""
            r = []
            for dx in (-1, 0, 1):
                for dy in (-1, 0, 1):
                    x, y = ox + dx, oy + dy
                    w, h = min(img.width, ref.width - x), min(img.height, ref.height - y)  # grim is a row short
                    if x < 0 or y < 0 or w < img.width - 2 or h < img.height - 2:
                        continue
                    r.append((diff(img.crop((0, 0, w, h)), ref.crop((x, y, x + w, y + h))), dx, dy))
            return min(r) if r else (999.0, 0, 0)

        def start(selecting=True):
            snip()
            if not wait(up, 8):
                raise RuntimeError("the overlay did not open")
            time.sleep(0.15)
            if selecting:
                mouse(f"m {X0} {Y0} s 60 d s 40 m {X0 + 30} {Y0 + 30} s 40 m {X1} {Y1} s 60 u s 150")

        btn = lambda i: f"m {X1 - 4 - 20 - 40 * (4 - i)} {Y1 + 8 + 22} s 120 d s 40 u s 80"
        right_click = lambda x, y: mouse(f"m {x} {y} s 60 R s 40 U s 100")

        def reset():
            snip("cancel")
            snip("unpin")
            wait(lambda: not up() and not pinned(), 3)
            time.sleep(0.1)

        # ---- command line
        r = subprocess.run([client, "--help"], capture_output=True, timeout=5)
        check("cli: --help prints usage, exit 0", r.returncode == 0 and b"usage" in r.stdout, r.returncode)
        for bad in (["frobnicate"], ["pin", "a", "b"], ["unpin", "x"]):
            r = subprocess.run([client, *bad], capture_output=True, timeout=5)
            check(f"cli: {' '.join(bad)} prints usage, exit 2", r.returncode == 2 and b"usage" in r.stderr, r.returncode)
        r = subprocess.run([client, "pin", os.path.join(tmp, "no such file")], capture_output=True, timeout=5)
        check("cli: pin of a missing file fails, exit 1", r.returncode == 1, r.returncode)
        sock = os.path.join(runtime, "niri-snipd-" + os.environ["WAYLAND_DISPLAY"])
        check("cli: no daemon yet", not os.path.exists(sock))

        # ---- the first call starts the daemon
        t0 = time.time()
        start(False)
        check("daemon: started by the client, overlay opens", True, f"{time.time() - t0:.2f} s including start")
        check("daemon: socket is $XDG_RUNTIME_DIR/niri-snipd-$WAYLAND_DISPLAY", os.path.exists(sock))
        check("overlay: no window is created", len(windows()) == base_windows, f"{len(windows())} windows")
        check("overlay: layer scope niri-snip", up())
        key("-k", "Escape")
        check("overlay: Esc closes it", gone())
        pid = None
        for e in glob.glob("/proc/[0-9]*/exe"):
            try:
                if os.path.realpath(e) == os.path.realpath(daemon):
                    pid = int(e.split("/")[2])
            except OSError:
                pass
        check("daemon: process found", pid is not None, pid)

        for _ in range(8):  # warm up and collect open times
            start(False)
            key("-k", "Escape")
            gone()
            time.sleep(0.1)
        say("INFO overlay visible after the key, ms: " + ", ".join(re.findall(r"snip: visible (\S+)", log())))

        # ---- copy button
        start()
        say("INFO selection " + str(sel_px))
        mouse(f"m {X1 - 184 + 40 * 3} {Y1 + 30} s 200")
        if os.environ.get("NIRI_SNIP_E2E_DEMO"):
            grim("demo-overlay").save(os.path.join(tmp, "demo-overlay.png"))
        grim("bar")
        mouse(btn(4))
        check("copy: the button closes the overlay", gone())
        got = clip()
        d, dx, dy = best(got, sel_px[0], sel_px[1]) if got else (999, 0, 0)
        check("copy: exactly the selected pixels", got is not None and abs(got.width - sel_px[2]) <= 1 and
              abs(got.height - sel_px[3]) <= 1 and d < TOL, f"size {got and got.size} expected ~{sel_px[2:]}, diff {d}")
        shifted = ref.crop((sel_px[0] + 7, sel_px[1] + 5, sel_px[0] + 7 + got.width, sel_px[1] + 5 + got.height))
        check("copy: a reference shifted by 7,5 pixels is rejected", diff(got, shifted) > 5, diff(got, shifted))
        clip_first = got

        # ---- pin button
        start()
        mouse(btn(3))
        check("pin: the button pins and closes the overlay", bool(wait(pinned)) and gone())
        time.sleep(0.3)
        a = grim("pin")
        x, y = sel_px[0], sel_px[1]
        border = [a.getpixel((x + 200, y + k)) for k in (-2, -1, 0)] + [a.getpixel((x + k, y + 200)) for k in (-2, -1, 0)]
        near = lambda p: abs(p[0] - 214) < 12 and abs(p[1] - 93) < 12 and abs(p[2] - 14) < 25
        check("pin: border drawn at the original place", any(near(p) for p in border), border)
        inner_box = (x + 10, y + 10, x + sel_px[2] - 10, y + sel_px[3] - 10)
        check("pin: picture sits exactly over the original pixels", diff(a.crop(inner_box), ref.crop(inner_box)) < TOL,
              diff(a.crop(inner_box), ref.crop(inner_box)))

        # ---- drag
        moved = (round(40 * s), round(60 * s))
        mouse(f"m {cx} {cy} s 60 d s 40 m {cx + 20} {cy + 10} s 40 m {cx + 40} {cy + 60} s 60 u s 200")
        a = grim("drag")
        res = min((diff(a.crop(tuple(v + (moved[0] + i if k % 2 == 0 else moved[1] + j) for k, v in enumerate(inner_box))),
                        ref.crop(inner_box)), i, j) for i in range(-3, 4) for j in range(-3, 4))
        check("drag: pin moved by 40,60 (compared pixels)", res[0] < TOL and abs(res[1]) <= 1 and abs(res[2]) <= 1, res)
        check("drag: not moved would be rejected", diff(a.crop(inner_box), ref.crop(inner_box)) > 3,
              diff(a.crop(inner_box), ref.crop(inner_box)))

        # ---- click-through
        n0 = bg_clicks()
        mouse(f"m {W - 60} {H // 2} s 80 d s 40 u s 150")
        mouse(f"m {X1 - 40} {int(H * .3)} s 80 d s 40 u s 150")
        check("click-through: clicks outside the pin reach the window below", bool(wait(lambda: bg_clicks() == n0 + 2, 3)),
              f"{bg_clicks() - n0} of 2")
        n1 = bg_clicks()
        mouse(f"m {cx + 40} {cy + 60} s 80 d s 40 u s 400")
        check("click-through: a click on the pin does not", bg_clicks() == n1 and pinned(), bg_clicks() - n1)

        # ---- close by double click, by right click
        mouse(f"m {cx + 40} {cy + 60} s 100 d s 40 u s 80 d s 40 u s 100")
        check("pin: double click closes it", unpinned())
        for i in range(3):
            snip("pin")
            ok = bool(wait(pinned))
            time.sleep(0.2)
            right_click(cx, cy)
            check(f"pin: right click closes it ({i + 1}/3)", ok and unpinned())

        # ---- pin of our own copy (clipboard from the copy case)
        snip("pin")
        check("pin key: own clipboard copy is pinned", bool(wait(pinned)))
        time.sleep(0.3)
        a = grim("ownpin")
        box = (x + 10, y + 10, x + clip_first.width - 10, y + clip_first.height - 10)
        check("pin key: ... at the place it was taken from", diff(a.crop(box), ref.crop(box)) < TOL, diff(a.crop(box), ref.crop(box)))

        # ---- zoom
        mouse(f"m {cx} {cy} s 80 w -1 s 60 w -1 s 60 w -1 s 250")
        a = grim("zoom")
        px_, py_ = round(cx * s), round(cy * s)
        hw, hh = 200, 100
        scores = {}
        for n in (0, 1, 2, 3, 4):
            z = 1.1 ** n
            u = ref.resize((round(ref.width * z), round(ref.height * z)), Image.LANCZOS)
            scores[n] = min(diff(a.crop((px_ - hw, py_ - hh, px_ + hw, py_ + hh)),
                                 u.crop((round(px_ * z) - hw + i, round(py_ * z) - hh + j, round(px_ * z) + hw + i, round(py_ * z) + hh + j)))
                            for i in range(-3, 4) for j in range(-3, 4))
        winner = min(scores, key=scores.get)
        check("zoom: three wheel steps give x1.1^3 around the pointer (best of 1.1^0..4)", winner == 3,
              {n: scores[n] for n in scores})
        right_click(cx, cy)
        reset()

        # ---- picture from another program, and from a file
        other = os.path.join(tmp, "other.png")
        pic = Image.new("RGB", (601, 337))
        pp = pic.load()
        for i in range(601):
            for j in range(337):
                pp[i, j] = ((i * 7) % 256, (j * 5) % 256, ((i // 8 + j // 8) % 2) * 255)
        pic.save(other)

        def centered(name, pic, shift=0):
            a = grim(name) if not shift else Image.open(os.path.join(shots, name + ".png")).convert("RGB")
            ex, ey = (ref.width - pic.width) // 2 + shift, (ref.height - pic.height) // 2 + shift
            r = []
            for dx in range(-2, 3):
                for dy in range(-2, 3):
                    r.append(diff(a.crop((ex + dx + 8, ey + dy + 8, ex + dx + pic.width - 8, ey + dy + pic.height - 8)),
                                  pic.crop((8, 8, pic.width - 8, pic.height - 8))))
            return min(r)

        set_clip(other)
        snip("pin")
        check("pin key: a picture from another program is pinned", bool(wait(pinned)))
        time.sleep(0.3)
        d = centered("other", pic)
        check("pin key: ... centred, pixels unchanged", d < TOL_PICTURE, d)
        check("pin key: ... and a picture shifted by 6 pixels would not match", centered("other", pic, 6) > 10)
        mouse(f"m {W // 2} {H // 2} s 60 R s 40 U s 80")
        check("pin: ... and closes with a right click", unpinned())

        spaced = os.path.join(tmp, "my pictures")
        os.makedirs(spaced)
        pic.save(os.path.join(spaced, "a b.png"))
        snip("pin", "my pictures/a b.png", cwd=tmp)
        check("pin FILE: relative path with spaces is pinned", bool(wait(pinned)))
        time.sleep(0.3)
        d = centered("file", pic)
        check("pin FILE: ... centred, pixels unchanged", d < TOL_PICTURE, d)
        snip("pin", other)
        time.sleep(0.4)
        snip("unpin")
        check("unpin: closes all pins", unpinned())
        reset()

        # ---- selection: resize by a corner, move, pin key while selecting
        start()
        mouse(f"m {X1} {Y1} s 60 d s 40 m {X1 + 20} {Y1 + 20} s 40 m {X1 + 40} {Y1 + 30} s 60 u s 100")
        key("-k", "Return")
        gone()
        got = clip()
        ex = (round((X1 - X0 + 40) * s), round((Y1 - Y0 + 30) * s))
        d = best(got, sel_px[0], sel_px[1])[0] if got else 999
        check("resize: dragging the corner by 40,30 grows the selection", got is not None and abs(got.width - ex[0]) <= 2 and
              abs(got.height - ex[1]) <= 2 and d < TOL, f"size {got and got.size} expected ~{ex}, diff {d}")
        start()
        mouse(f"m {cx} {cy} s 60 d s 40 m {cx + 20} {cy + 10} s 40 m {cx + 60} {cy + 40} s 60 u s 100")
        key("-k", "Return")
        gone()
        got = clip()
        mv = (round(60 * s), round(40 * s))
        res = best(got, sel_px[0] + mv[0], sel_px[1] + mv[1]) if got else (999,)
        check("move: dragging inside moves the selection by 60,40", got is not None and
              abs(got.width - sel_px[2]) <= 1 and abs(got.height - sel_px[3]) <= 1 and res[0] < TOL, f"diff {res}")
        start()
        snip("pin")
        check("pin key: while selecting, pins the selection", bool(wait(pinned)) and gone())
        time.sleep(0.3)
        a = grim("selpin")
        check("pin key: ... in place", diff(a.crop(inner_box), ref.crop(inner_box)) < TOL)
        reset()

        # ---- save, annotate
        start()
        mouse(btn(1))
        gone()
        f = wait(lambda: glob.glob(saved + "/*.png"))
        time.sleep(0.3)
        img = Image.open(f[0]).convert("RGB") if f else None
        check("save: the button writes the picture to NIRI_SNIP_DIR", img is not None and best(img, sel_px[0], sel_px[1])[0] < TOL,
              f and (os.path.basename(f[0]), img.size))
        start()
        mouse(btn(0))
        gone()
        ok = wait(lambda: os.path.exists(tmp + "/edited.path"), 5)
        time.sleep(0.2)
        img = Image.open(tmp + "/edited.png").convert("RGB") if ok else None
        check("annotate: runs NIRI_SNIP_EDITOR with the picture file",
              ok and open(tmp + "/edited.path").read().strip() == os.path.join(runtime, "niri-snip-edit.png") and
              best(img, sel_px[0], sel_px[1])[0] < TOL)
        reset()

        # ---- cancel in all forms
        start()
        mouse(btn(2))
        check("cancel: the button", gone())
        start()
        key("-k", "Escape")
        check("cancel: Esc", gone())
        start()
        snip("cancel")
        check("cancel: niri-snip cancel", gone())
        start()
        right_click(cx, cy)
        check("right click: clears the selection and keeps the overlay", up())
        right_click(cx, cy)
        check("right click: again closes the overlay", gone())

        # ---- select all, copy
        start(False)
        key("-M", "ctrl", "-k", "a", "-m", "ctrl")
        time.sleep(0.15)
        key("-M", "ctrl", "-k", "c", "-m", "ctrl")
        gone()
        got = clip()
        check("Ctrl+A, Ctrl+C: copies the whole screen", got is not None and abs(got.width - ref.width) <= 1 and
              abs(got.height - ref.height) <= 1 and best(got, 0, 0)[0] < TOL, got and got.size)

        # ---- the daemon
        say("INFO pin visible after the key, ms: " + ", ".join(re.findall(r"pin: visible (\S+)", log())))
        say("INFO copy done, ms: " + ", ".join(re.findall(r"copy: done in (\S+)", log())))
        r = subprocess.run([daemon], env=env, capture_output=True, timeout=15)
        check("daemon: a second one exits at once, the first stays", r.returncode == 0 and os.path.exists(f"/proc/{pid}"),
              r.returncode)
        mem = dict(re.findall(r"(VmRSS|RssAnon):\s+(\d+)", open(f"/proc/{pid}/status").read()))
        say("INFO memory (kB): " + str(mem))
        ticks = lambda: sum(map(int, open(f"/proc/{pid}/stat").read().split()[13:15]))
        t = ticks()
        time.sleep(3)
        check("daemon: idle CPU is about 0", ticks() - t <= 1, f"{ticks() - t} ticks in 3 s")
        check("daemon: no qt.qpa.services warning in its log", "qt.qpa.services" not in log())
        os.kill(pid, signal.SIGTERM)
        time.sleep(0.5)
        quiet_log = os.path.join(tmp, "quiet.log")
        quiet_env = {k: v for k, v in env.items() if k != "NIRI_SNIP_TIMING"}
        with open(quiet_log, "wb") as lf:
            subprocess.run([client], env=quiet_env, stdin=subprocess.DEVNULL, stdout=lf, stderr=lf, timeout=15)
        wait(up, 8)
        time.sleep(0.5)
        key("-k", "Escape")
        gone()
        check("timing: no timing lines without NIRI_SNIP_TIMING", "visible" not in open(quiet_log).read() and
              "copy: done" not in open(quiet_log).read(), open(quiet_log).read()[:100])

        # ---- dynamic theme via NIRI_SNIP_THEME (initial load + atomic live reload)
        for p in session_pids(runtime):
            if os.path.realpath(f"/proc/{p}/exe") == os.path.realpath(daemon):
                os.kill(p, signal.SIGTERM)
        time.sleep(0.5)
        theme_file = os.path.join(tmp, "theme.json")

        def write_theme(primary):
            data = {"mode": "dark", "colors": {"dark": {"primary": primary, "surface": "#101014",
                                                        "surface_container": "#18181e",
                                                        "surface_container_high": "#22222a",
                                                        "primary_container": "#333344",
                                                        "on_primary_container": "#ffffff",
                                                        "on_surface": "#f0f0f5",
                                                        "outline_variant": "#444455"}}}
            staging = theme_file + ".tmp"
            with open(staging, "w") as tf:
                json.dump(data, tf)
            os.replace(staging, theme_file)

        write_theme("#22c55e")
        themed_env = {**env, "NIRI_SNIP_THEME": theme_file}
        snip("pin", other, e=themed_env)
        check("theme: pin opens with NIRI_SNIP_THEME set", bool(wait(pinned)))
        time.sleep(0.4)
        a = grim("theme1")
        tx, ty = (ref.width - pic.width) // 2, (ref.height - pic.height) // 2
        tborder = [a.getpixel((tx + pic.width // 2, ty + k)) for k in (-2, -1, 0)]
        is_green = lambda p: abs(p[0] - 34) < 16 and abs(p[1] - 197) < 16 and abs(p[2] - 94) < 16
        is_default = lambda p: abs(p[0] - 214) < 12 and abs(p[1] - 93) < 12 and abs(p[2] - 14) < 25
        is_red = lambda p: abs(p[0] - 239) < 16 and abs(p[1] - 68) < 16 and abs(p[2] - 68) < 16
        check("theme: pin border uses #22c55e from NIRI_SNIP_THEME",
              any(is_green(p) for p in tborder) and not any(is_default(p) for p in tborder), tborder)
        write_theme("#ef4444")
        time.sleep(0.5)
        a2 = grim("theme2")
        tborder2 = [a2.getpixel((tx + pic.width // 2, ty + k)) for k in (-2, -1, 0)]
        check("theme: open pin repaints live to #ef4444 after atomic replace",
              any(is_red(p) for p in tborder2) and not any(is_green(p) for p in tborder2), tborder2)
        snip("unpin", e=themed_env)
        unpinned()

        demo = os.environ.get("NIRI_SNIP_E2E_DEMO")
        if demo and os.path.exists(os.path.join(tmp, "demo-overlay.png")):
            shutil.copy(os.path.join(tmp, "demo-overlay.png"), demo)
    except Exception:
        import traceback
        say("ERROR " + traceback.format_exc().replace("\n", "\n      "))
    say("DONE")
    results.close()
    for p in session_pids(os.environ["XDG_RUNTIME_DIR"]):
        if p != os.getpid():
            try:
                os.kill(p, signal.SIGTERM)
            except ProcessLookupError:
                pass
    subprocess.run(["niri", "msg", "action", "quit", "--skip-confirmation"], capture_output=True, timeout=10)


if __name__ == "__main__":
    if "--inner" in sys.argv:
        i = sys.argv.index("--inner")
        inner(sys.argv[i + 1], sys.argv[i + 2])
    else:
        sys.exit(outer())
