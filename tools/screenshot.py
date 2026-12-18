#!/usr/bin/env python3
"""Render launcher screens on a PC, without a CardputerZero.

The launcher has a simulator mode: LAUNCHER_FB points it at a plain file instead of
/dev/fb0 and LAUNCHER_KBD at a FIFO instead of the keyboard. This script runs the host
build that way, feeds it key presses and saves the frame as PNG whenever a step ends
in ".png".

    make
    tools/screenshot.py grid.png
    tools/screenshot.py e all.png esc space c a search.png
    tools/screenshot.py --scale 1 --root ~/applaunch-copy tab menu.png

Steps, in order:
    a … z, 0 … 9         letter and digit keys
    up down left right   arrows (fn+F/X/Z/C on the device)
    ok, esc, tab, space, bksp, pgup, pgdn, help (fn+H), minus, dot, slash
    tab:3.5              hold a key for 3.5 seconds (any key name works)
    sleep:1              wait one second
    NAME.png             save the current frame

By default the launcher sees a generated set of demo apps (no icons, so tiles show
initials) and a fresh, empty config in a temporary HOME. --root uses a copy of a
device's /usr/share/APPLaunch instead, for screenshots with the real icons.

Commands the launcher would run (nmcli, sudo, dpkg-query, systemctl, timedatectl, curl) are
replaced by stubs, system files it reads (5 V outputs, the app updater's list and status)
come from a temporary tree, the
backlight is a temporary file, and apps in the demo set run /bin/true. Nothing on the
PC is changed outside the temporary directory.

Needs Python 3.8+ only (no Pillow). Linux only: it uses FIFOs and evdev event structs.
"""
import argparse
import os
import shutil
import signal
import struct
import subprocess
import sys
import tempfile
import time
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
W, H = 320, 170

# linux/input-event-codes.h
KEYS = {
    "esc": 1, "minus": 12, "equal": 13, "bksp": 14, "backspace": 14, "tab": 15, "ok": 28, "enter": 28,
    "space": 57, "dot": 52, "slash": 53, "up": 103, "pgup": 104, "left": 105, "right": 106,
    "down": 108, "pgdn": 109, "mute": 113, "voldown": 114, "volup": 115, "help": 138,
    "shift": 42, "print": 210, "bldown": 224, "blup": 225,
}
for i, row in enumerate(("qwertyuiop", "asdfghjkl", "zxcvbnm")):
    for j, ch in enumerate(row):
        KEYS[ch] = (16, 30, 44)[i] + j
for i, ch in enumerate("1234567890"):
    KEYS[ch] = 2 + i

# id, name, Categories=, Comment=
DEMO_APPS = [
    ("files", "Files", "Utility", "Browse the SD card"),
    ("music", "Music", "Audio", "Play MP3 and WAV"),
    ("camera_app", "Camera", "Graphics", "Take photos"),
    ("recorder", "Recorder", "Audio", "Record voice notes"),
    ("compass", "Compass", "Utility", "Magnetometer compass"),
    ("ir-remote", "IR remote", "", "Learn and send IR codes"),
    ("piano", "Piano", "", "Play on the keyboard"),
    ("keyboard-guide", "Keyboard guide", "Utility", "Every key explained"),
    ("notes", "Notes", "Office", "Plain text notes"),
    ("weather", "Weather", "Utility", "Forecast for your location"),
    ("clock", "Clock", "Utility", "Alarm, timer, stopwatch"),
    ("ssh-client", "SSH client", "Development", "Connect to a server"),
    ("spectrum", "Spectrum", "HamRadio", "2.4 GHz spectrum view"),
    ("mesh-chat", "Mesh chat", "HamRadio", "Text over a mesh network"),
    ("fm-radio", "FM radio", "Radio", "Listen to FM broadcast"),
    ("wifi-scanner", "Wi-Fi scanner", "Network", "Nearby networks and channels"),
    ("snake", "Snake", "Game", "The classic"),
    ("blocks", "Blocks", "Game", "Falling blocks puzzle"),
    ("sudoku", "Sudoku", "Game", "Number puzzle"),
    ("system-monitor", "System monitor", "System", "CPU, memory, temperature"),
]


def make_demo_root(root):
    apps = os.path.join(root, "applications")
    os.makedirs(apps, exist_ok=True)
    os.makedirs(os.path.join(root, "share", "images"), exist_ok=True)
    for i, (app_id, name, cats, comment) in enumerate(DEMO_APPS):
        path = os.path.join(apps, app_id + ".desktop")
        with open(path, "w") as f:
            f.write("[Desktop Entry]\nType=Application\nName=%s\nComment=%s\nExec=/bin/true\n" % (name, comment))
            if cats:
                f.write("Categories=%s;\n" % cats)
            if app_id == "system-monitor":   # a terminal app, shown dimmed with ">_"
                f.write("Terminal=true\n")
        t = 1700000000 + i * 3600   # fixed install order, so "recent" sorting is reproducible
        os.utime(path, (t, t))


def write_png(path, frame, scale):
    rows = []
    for y in range(H):
        line = bytearray()
        for x in range(W):
            (v,) = struct.unpack_from("<H", frame, (y * W + x) * 2)
            r, g, b = v >> 11, (v >> 5) & 63, v & 31
            px = bytes(((r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2)))
            line += px * scale
        rows.extend([b"\0" + bytes(line)] * scale)

    def chunk(tag, data):
        c = tag + data
        return struct.pack(">I", len(data)) + c + struct.pack(">I", zlib.crc32(c) & 0xFFFFFFFF)

    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", W * scale, H * scale, 8, 2, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(b"".join(rows), 9)) + chunk(b"IEND", b"")
    d = os.path.dirname(path)
    if d:
        os.makedirs(d, exist_ok=True)
    with open(path, "wb") as f:
        f.write(png)


class Sim:
    proc = out = log = bus = bluez = None

    def start(self, binary, root, home, battery, tmp, clock=None, env_extra=None):
        self.fb = os.path.join(tmp, "fb.raw")
        self.kbd = os.path.join(tmp, "kbd.fifo")
        os.mkfifo(self.kbd)
        bl = os.path.join(tmp, "backlight")
        with open(bl, "w") as f:
            f.write("60\n")
        fakebin, sysroot = os.path.join(tmp, "bin"), os.path.join(tmp, "sysroot")
        os.makedirs(fakebin)
        stubs = {   # what the System page reads; every other call does nothing and succeeds
            "timedatectl": 'case "$1" in show) printf "Timezone=Etc/UTC\\nNTP=yes\\nNTPSynchronized=yes\\n" ;; esac',
            "systemctl": 'case "$1" in is-active) echo inactive ;; is-enabled) echo disabled ;; esac',
            # installed versions of the stock apps the updater knows; everything else "not installed"
            "dpkg-query": 'case "$3" in m5cardputerzero-files) printf 1.0.3 ;; m5cardputerzero-music) printf 1.0.2 ;; '
                          'm5cardputerzero-piano) printf 1.0.1 ;; applaunch) printf 0.6.111 ;; *) exit 1 ;; esac',
            # the GitHub release API: Files has a newer release; launcher also reports a newer tag
            "curl": 'for a; do u=$a; done; case "$u" in *cardputerzero-launcher*) printf \'{"tag_name": "v0.7.1"}\'; exit 0 ;; '
                    '*Files*) v=1.0.4; p=m5cardputerzero-files_ ;; '
                    '*Music*) v=1.0.2; p=m5cardputerzero-music_ ;; *) v=1.0.1; p=m5cardputerzero-piano_ ;; esac; '
                    'printf \'{"tag_name": "v%s", "assets": [{"name": "%s%s_m5stack1_arm64.deb"}]}\' $v $p $v',
            "wpctl": 'st="%s/wpctl"; mkdir -p "$st"; vol=$(cat "$st/vol" 2>/dev/null || echo 60); '
                     'mut=$(cat "$st/mut" 2>/dev/null || echo 0); snk=$(cat "$st/sink" 2>/dev/null || echo 42); '
                     'case "$1" in '
                     'get-volume) awk -v v="$vol" -v m="$mut" \'BEGIN{printf "Volume: %%.2f%%s\\n", v/100, m ? " [MUTED]" : ""}\' ;; '
                     'set-mute) if [ "$3" = 0 ]; then echo 0 > "$st/mut"; else echo $((1-mut)) > "$st/mut"; fi ;; '
                     'set-volume) d=$(printf "%%s" "$4" | tr -dc 0-9); case "$4" in *+) vol=$((vol+d)) ;; *-) vol=$((vol-d)) ;; *) vol=$d ;; esac; '
                     '[ "$vol" -gt 100 ] && vol=100; [ "$vol" -lt 0 ] && vol=0; echo "$vol" > "$st/vol" ;; '
                     'set-default) echo "$2" > "$st/sink" ;; '
                     'status) m1=" "; m2=" "; [ "$snk" = 42 ] && m1="*" || m2="*"; '
                     'printf "Audio\\n |- Sinks:\\n |  %%s 42. Built-in Speaker [vol: 0.60]\\n |  %%s 57. Bluetooth Headphones [vol: 0.80]\\n |- Sources:\\n" "$m1" "$m2" ;; '
                     'esac' % tmp,
            "sudo": '[ "$1" = -n ] && { echo "sudo: a password is required" >&2; exit 1; }; cat >/dev/null; echo "Sorry, try again." >&2; exit 1',
        }
        self.tmp = tmp
        calls = os.path.join(tmp, "calls.log")   # what the launcher ran (arguments only, never stdin)
        for name, body in stubs.items():
            with open(os.path.join(fakebin, name), "w") as f:
                f.write('#!/bin/sh\necho "%s $*" >> %s\n%s\nexit 0\n' % (name, calls, body))
            os.chmod(os.path.join(fakebin, name), 0o755)
        for led in ("ext_5v_out", "grove_5v_out"):
            os.makedirs(os.path.join(sysroot, "sys", "class", "leds", led))
            with open(os.path.join(sysroot, "sys", "class", "leds", led, "brightness"), "w") as f:
                f.write("0\n")
        open(os.path.join(sysroot, "adb_keys"), "w").close()   # empty, as on a fresh image
        os.makedirs(os.path.join(sysroot, "usr", "libexec"))
        with open(os.path.join(sysroot, "usr", "libexec", "applaunch-apps-updater"), "w") as f:
            f.write("APPS='m5cardputerzero-files|Files|m5cardputerzero-files_\n"
                    "m5cardputerzero-music|Music|m5cardputerzero-music_\n"
                    "m5cardputerzero-piano|Piano|m5cardputerzero-piano_'\n")
        os.makedirs(os.path.join(sysroot, "var", "lib", "applaunch-updater"))
        with open(os.path.join(sysroot, "var", "lib", "applaunch-updater", "apps-status"), "w") as f:
            f.write("succeeded:updated=|failed=\n")
        env = {k: v for k, v in os.environ.items() if not k.startswith("LAUNCHER_") and k != "XDG_CONFIG_HOME"}
        # Bluetooth: a fake BlueZ on a private bus when python3-dbus/gi are there; otherwise the
        # launcher finds no adapter. Never the PC's own BlueZ.
        env.update(LAUNCHER_BT_BUS="session", DBUS_SESSION_BUS_ADDRESS="unix:path=" + os.path.join(tmp, "no-bus"))
        try:
            import dbus, gi   # noqa: F401  (only to see whether the fake can run)
            if shutil.which("dbus-daemon"):
                self.bus = subprocess.Popen(["dbus-daemon", "--session", "--nofork", "--print-address=1"],
                                            stdout=subprocess.PIPE, text=True)
                addr = self.bus.stdout.readline().strip()
                benv = dict(os.environ, DBUS_SESSION_BUS_ADDRESS=addr, FAKE_BLUEZ_LOG=os.path.join(tmp, "bluez.log"))
                self.bluez = subprocess.Popen([sys.executable, os.path.join(HERE, "fake_bluez.py")], env=benv)
                logf, end = benv["FAKE_BLUEZ_LOG"], time.time() + 5
                while time.time() < end:
                    if os.path.exists(logf) and "ready" in open(logf).read():
                        break
                    time.sleep(0.05)
                env["DBUS_SESSION_BUS_ADDRESS"] = addr
        except ImportError:
            pass
        env.update(HOME=home, LAUNCHER_FB=self.fb, LAUNCHER_KBD=self.kbd, LAUNCHER_ROOT=root,
                   LAUNCHER_BACKLIGHT=bl, LAUNCHER_SIM_BATTERY=str(battery),
                   LAUNCHER_NMCLI="/bin/true", LAUNCHER_WPCTL=os.path.join(fakebin, "wpctl"),
                   LAUNCHER_SUDO=os.path.join(fakebin, "sudo"), LAUNCHER_DPKG_QUERY=os.path.join(fakebin, "dpkg-query"),
                   LAUNCHER_FAKEBIN=fakebin, LAUNCHER_SYSROOT=sysroot, XDG_RUNTIME_DIR=tmp)
        if battery is None:   # use the test's power_supply files under LAUNCHER_SYSROOT
            del env["LAUNCHER_SIM_BATTERY"]
        env.update(env_extra or {})
        self.log = open(os.path.join(tmp, "launcher.log"), "w")
        cmd = [binary]
        if clock:   # libfaketime: a fixed wall clock for reproducible PNGs; timers keep real time
            env["FAKETIME_DONT_FAKE_MONOTONIC"] = "1"
            cmd = ["faketime", clock, binary]
        # faketime forks the launcher. Keep both in a private group for cleanup.
        self.proc = subprocess.Popen(cmd, env=env, stdout=self.log, stderr=subprocess.STDOUT,
                                     start_new_session=True)
        self.out = None
        end = time.time() + 5
        while self.out is None:   # the FIFO accepts a writer once the launcher has opened it
            try:
                self.out = os.open(self.kbd, os.O_WRONLY | os.O_NONBLOCK)
            except OSError:
                if self.proc.poll() is not None or time.time() > end:
                    self.close()
                    raise RuntimeError("launcher did not start (exit code %s)" % self.proc.returncode)
                time.sleep(0.05)
        os.set_blocking(self.out, True)
        self.wait_stable(3.0)

    def state(self):
        """The launcher's state line as a dict (app, mode, page, locked, screen, dialog, crit)."""
        try:
            with open(os.path.join(self.tmp, "cardputerzero-launcher.status")) as f:
                return dict(kv.split("=", 1) for kv in f.read().split())
        except OSError:
            return {}

    def text(self, name):
        """Contents of a file in the simulator's directory: launcher.log, calls.log, bluez.log."""
        p = os.path.join(self.tmp, name)
        if name == "launcher.log" and self.log:
            self.log.flush()
        return open(p).read() if os.path.exists(p) else ""

    def frame(self):
        with open(self.fb, "rb") as f:
            return f.read(W * H * 2)

    def wait_stable(self, limit):
        """Wait until the frame has stopped changing (or limit seconds passed)."""
        end, last = time.time() + limit, None
        while time.time() < end:
            time.sleep(0.15)
            if self.proc.poll() is not None:
                raise RuntimeError("launcher exited with code %d" % self.proc.returncode)
            cur = self.frame()
            if cur == last and any(cur):
                return
            last = cur

    def settled_frame(self):
        """For reproducible PNGs: a blinking cursor alternates two frames every 530 ms.
        Watch for 1.2 s and always pick the same one of them."""
        seen = set()
        for _ in range(12):
            seen.add(self.frame())
            time.sleep(0.1)
        return max(seen)

    def event(self, code, value):
        t = time.time()
        sec, usec = int(t), int((t % 1) * 1e6)
        os.write(self.out, struct.pack("llHHi", sec, usec, 1, code, value) + struct.pack("llHHi", sec, usec, 0, 0, 0))

    def key(self, code, hold=0.0):
        self.event(code, 1)
        time.sleep(hold or 0.03)
        self.event(code, 0)
        time.sleep(0.12)

    def close(self):
        for p in (self.bluez, self.bus):
            if p and p.poll() is None:
                p.terminate()
                p.wait(3)
        if self.proc and self.proc.poll() is None:
            os.killpg(self.proc.pid, signal.SIGTERM)
            try:
                self.proc.wait(3)
            except subprocess.TimeoutExpired:
                os.killpg(self.proc.pid, signal.SIGKILL)
                self.proc.wait()
        if self.out is not None:
            os.close(self.out)
            self.out = None
        if self.log and not self.log.closed:
            self.log.close()


def main():
    doc = __doc__.split("\n\n")
    ap = argparse.ArgumentParser(description=doc[0], formatter_class=argparse.RawDescriptionHelpFormatter,
                                 epilog="examples:\n" + doc[2] + "\n\n" + doc[3])
    ap.add_argument("steps", nargs="*", help="keys, KEY:SECONDS, sleep:SECONDS and NAME.png")
    ap.add_argument("--bin", default=os.path.join(REPO, "build", "cardputerzero-launcher"),
                    help="launcher binary (default: build/cardputerzero-launcher, built by make)")
    ap.add_argument("--root", help="app root instead of the demo apps, e.g. a copy of /usr/share/APPLaunch")
    ap.add_argument("--home", help="HOME to use (keeps config between runs); default: a fresh temporary one")
    ap.add_argument("--scale", type=int, default=3, help="pixel scale of the PNGs (default 3, as in screenshots/)")
    ap.add_argument("--battery", type=int, default=76, help="battery level shown (default 76)")
    ap.add_argument("--clock", metavar="'YYYY-MM-DD HH:MM:SS'",
                    help="start the launcher's wall clock at this time (needs faketime); "
                         "makes PNGs of an unchanged build byte-identical")
    ap.add_argument("--single-frame", action="store_true",
                    help="skip the extra 1.2 s cursor sampling with --clock to capture short-lived overlays")
    ap.add_argument("-v", "--verbose", action="store_true", help="print the launcher's own output")
    ap.add_argument("--write-demo-root", metavar="DIR", help="only write the demo app root to DIR and exit")
    a = ap.parse_args()

    if a.write_demo_root:
        make_demo_root(a.write_demo_root)
        return 0
    if not any(s.endswith(".png") for s in a.steps):
        ap.error("no NAME.png step: nothing would be saved")
    for s in a.steps:
        name = s.split(":")[0]
        if not s.endswith(".png") and name != "sleep" and name.lower() not in KEYS:
            ap.error("unknown key %r" % s)
    if not os.access(a.bin, os.X_OK):
        ap.error("%s not found, run make first" % a.bin)
    if a.clock and not shutil.which("faketime"):
        ap.error("--clock needs faketime (Debian/Ubuntu: apt install faketime)")

    tmp = tempfile.mkdtemp(prefix="launcher-sim-")
    sim, failed = None, False
    try:
        root = a.root
        if not root:
            root = os.path.join(tmp, "root")
            make_demo_root(root)
        home = a.home or os.path.join(tmp, "home")
        os.makedirs(home, exist_ok=True)
        sim = Sim()
        sim.start(os.path.abspath(a.bin), os.path.abspath(root), os.path.abspath(home), a.battery, tmp, a.clock)
        for s in a.steps:
            if s.endswith(".png"):
                sim.wait_stable(1.5)
                write_png(s, sim.settled_frame() if a.clock and not a.single_frame else sim.frame(), a.scale)
                print(s)
            elif s.startswith("sleep:"):
                time.sleep(float(s.split(":", 1)[1]))
            else:
                name, _, hold = s.partition(":")
                sim.key(KEYS[name.lower()], float(hold) if hold else 0.0)
    except (RuntimeError, OSError) as e:
        print("screenshot.py: %s" % e, file=sys.stderr)
        failed = True
    finally:
        if sim:
            sim.close()
        log = os.path.join(tmp, "launcher.log")
        if (failed or a.verbose) and os.path.exists(log):
            with open(log) as f:
                sys.stderr.write(f.read())
        shutil.rmtree(tmp, ignore_errors=True)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
