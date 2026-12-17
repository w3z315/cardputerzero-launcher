#!/usr/bin/env python3
"""Scripted checks in the simulator: layout and hint checks, then flows with assertions.

    tools/check.py [--bin build/cardputerzero-launcher] [--asan build/asan/cardputerzero-launcher]

The flows run against --asan when given (an AddressSanitizer/UBSan build, see `make check`), so a
memory error in any of them fails the run. Each flow starts a fresh launcher with tools/screenshot.py's
simulator (demo apps, temporary HOME, stubbed commands, fake BlueZ when python3-dbus/gi exist) and
checks the state file, the launcher's log and the stubs' call log. Prints one line per check;
exit code 1 if any failed.
"""
import argparse
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import screenshot as sim_mod   # noqa: E402

K = sim_mod.KEYS
results = []


def check(name, ok, detail=""):
    results.append(ok)
    print("%s  %s%s" % ("PASS" if ok else "FAIL", name, "" if ok or not detail else "   (%s)" % detail))


class Run:
    """One launcher in the simulator."""

    def __init__(self, binary, battery=76, config=None, env=None):
        self.tmp = tempfile.mkdtemp(prefix="launcher-check-")
        root, home = os.path.join(self.tmp, "root"), os.path.join(self.tmp, "home")
        sim_mod.make_demo_root(root)
        os.makedirs(os.path.join(home, ".config", "cardputerzero-launcher"))
        if config is not None:
            with open(os.path.join(home, ".config", "cardputerzero-launcher", "config.json"), "w") as f:
                f.write(config)
        self.home = home
        self.sim = sim_mod.Sim()
        self.sim.start(binary, root, home, battery, self.tmp, env_extra=env)

    def keys(self, *names, pause=0.0):
        for n in names:
            if n.startswith("sleep:"):
                time.sleep(float(n[6:]))
                continue
            if n.startswith("shift+"):
                k = n[6:]
                self.sim.event(K["shift"], 1)
                time.sleep(0.02)
                self.sim.key(K[k], 0.0)
                self.sim.event(K["shift"], 0)
                time.sleep(0.05)
                continue
            name, _, hold = n.partition(":")
            self.sim.key(K[name], float(hold) if hold else 0.0)
            if pause:
                time.sleep(pause)
        self.sim.wait_stable(1.0)

    def state(self):
        return self.sim.state()

    def text(self, name):
        return self.sim.text(name)

    def wait_for(self, cond, limit=5.0):
        end = time.time() + limit
        while time.time() < end:
            if cond():
                return True
            time.sleep(0.1)
        return cond()

    def close(self):
        self.sim.close()
        shutil.rmtree(self.tmp, ignore_errors=True)


def static_checks(binary):
    tmp = tempfile.mkdtemp(prefix="launcher-check-")
    try:
        root = os.path.join(tmp, "root")
        sim_mod.make_demo_root(root)
        env = {k: v for k, v in os.environ.items() if not k.startswith("LAUNCHER_")}
        env.update(HOME=os.path.join(tmp, "home"), LAUNCHER_ROOT=root, LAUNCHER_BT_BUS="session",
                   DBUS_SESSION_BUS_ADDRESS="unix:path=" + os.path.join(tmp, "no-bus"), XDG_RUNTIME_DIR=tmp)
        os.makedirs(env["HOME"])
        for flag, good in (("--layout-check", " 0 deviations"), ("--hint-check", "0 problems")):
            out = subprocess.run([binary, flag], env=env, capture_output=True, text=True).stdout.strip().splitlines()
            last = out[-1] if out else ""
            check(flag, good in last, last)
        # Check the final label and icon geometry in every supported layout.
        cfg = os.path.join(env["HOME"], ".config", "cardputerzero-launcher")
        os.makedirs(cfg, exist_ok=True)
        failures = []
        for cols in range(2, 7):
            for rows in range(1, 4):
                with open(os.path.join(cfg, "config.json"), "w") as f:
                    json.dump({"grid_cols": cols, "grid_rows": rows}, f)
                run = subprocess.run([binary, "--layout-check"], env=env, capture_output=True, text=True)
                if run.returncode or " 0 deviations" not in run.stdout:
                    failures.append(f"{cols}x{rows}")
        check("all 15 grid layouts fit", not failures, failures)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def flow_settings_sudo(binary):
    r = Run(binary)
    try:
        r.keys("p", *["x"] * 6, "ok")   # Settings → System
        check("Settings → System opens", r.state().get("page") == "System", r.state())
        r.keys("x", "x", "x", "ok", "sleep:0.5", "right", "sleep:0.5", "ok", "sleep:0.5")   # Network time → Yes
        st = r.state()
        check("network time asks for the sudo password", st.get("dialog") == "1", st)
        r.keys("s", "e", "c", "r", "e", "t", "ok", "sleep:0.8")
        calls = r.text("calls.log")
        check("sudo ran timedatectl set-ntp false", "set-ntp false" in calls and "-S" in calls, calls[-200:])
        check("the password never reaches an argument list", "secret" not in calls)
        check("wrong password: the dialog asks again", r.state().get("dialog") == "1", r.state())
        r.keys("esc")
        check("ESC closes the dialog", r.state().get("dialog") == "0", r.state())
    finally:
        r.close()


def flow_lock_mode(binary):
    # dark_time 2 s, dim_time 2 s; switching the lock mode to "TAB only" must take effect at once
    r = Run(binary, config='{"version":1,"dark_time":2,"dim_time":2}')
    try:
        r.keys("p", "ok", "x", "x", "x", "right", "esc", "esc")
        time.sleep(6)
        st = r.state()
        check("lock mode change takes effect without a restart", st.get("locked") == "0" and st.get("screen") == "off", st)
    finally:
        r.close()


def flow_battery(binary):
    r = Run(binary, battery=3)
    try:
        ok = r.wait_for(lambda: "power off in 30 s" in r.text("launcher.log"))
        check("3 % on battery starts the power-off countdown", ok and r.state().get("crit") == "1", r.state())
        r.keys("x")
        check("a key cancels it", "cancelled by a key" in r.text("launcher.log") and r.state().get("crit") == "0", r.state())
    finally:
        r.close()


def flow_idle(binary):
    # Accelerate idle timers without changing the keyboard or the wall clock.
    r = Run(binary, battery=None, config='{"dark_time":5,"dim_time":2,"off_time":4}',
            env={"LAUNCHER_CLOCK_SCALE": "10"})
    try:
        dark = r.wait_for(lambda: r.state().get("screen") == "off" and r.state().get("locked") == "1")
        check("idle grid locks and goes dark", dark, r.state())
        if not dark:
            return

        def switches():
            with open(f"/proc/{r.sim.proc.pid}/status") as f:
                return next(int(line.split()[1]) for line in f if line.startswith("voluntary_ctxt_switches:"))

        start = switches()
        time.sleep(1.2)   # 12 launcher seconds, well below the 30 s battery interval
        count = switches() - start
        check("no one-second polling in the dark", count <= 3, count)

        supply = os.path.join(r.tmp, "sysroot", "sys", "class", "power_supply", "test")
        os.makedirs(supply)
        for key, value in (("capacity", "3"), ("status", "Discharging"), ("type", "Battery")):
            with open(os.path.join(supply, key), "w") as f:
                f.write(value)
        check("low battery wakes a dark screen", r.wait_for(lambda: r.state().get("crit") == "1")
              and r.state().get("screen") == "on", r.state())
        with open(os.path.join(supply, "status"), "w") as f:
            f.write("Charging")
        check("charger cancels the countdown while locked",
              r.wait_for(lambda: "charging or above the threshold" in r.text("launcher.log")), r.state())
        check("lock goes dark again", r.wait_for(lambda: r.state().get("screen") == "off"), r.state())
        r.sim.key(K["enter"])
        st = r.state()
        check("first key wakes the lock screen without unlocking", st.get("screen") == "on"
              and st.get("locked") == "1" and st.get("app") == "-", st)
    finally:
        r.close()


def flow_broken_config(binary):
    r = Run(binary, config='{"version": 1, "favorites": [')
    try:
        cdir = os.path.join(r.home, ".config", "cardputerzero-launcher")
        kept = [f for f in os.listdir(cdir) if ".bad-" in f]
        check("a broken config is kept as config.json.bad-*", len(kept) == 1, os.listdir(cdir))
        check("and the launcher starts with defaults", r.state().get("mode") == "grid", r.state())
    finally:
        r.close()


def flow_bluetooth(binary):
    r = Run(binary)
    try:
        if "ready" not in r.text("bluez.log"):
            print("SKIP  Bluetooth flows (python3-dbus, python3-gi or dbus-daemon missing)")
            return
        r.keys("p", "x", "x", "ok", *["x"] * 10, "ok")   # Settings → Network → Bluetooth
        check("Bluetooth page opens", r.state().get("page") == "Bluetooth", r.state())
        r.keys(*["x"] * 5, "ok", "right", "sleep:0.5", "ok", "sleep:0.5")   # Search for devices → Yes
        check("search starts after Yes", "start-discovery" in r.text("bluez.log"))
        r.keys("x", "ok", "right", "sleep:0.5", "ok", "sleep:1")   # Phone → Pair → Yes
        check("pairing asks to confirm the code", r.state().get("dialog") == "1" and "pair Phone" in r.text("bluez.log"), r.state())
        r.keys("right", "sleep:0.5", "ok", "sleep:1.5")
        log = r.text("bluez.log")
        check("confirmed: paired, trusted, connected", "paired Phone" in log and "set Phone Trusted 1" in log and "connect Phone" in log, log[-300:])
        r.keys("esc", "sleep:0.5")
        check("leaving the search stops it", "stop-discovery" in r.text("bluez.log"))
    finally:
        r.close()


def flow_quick_controls(binary):
    r = Run(binary)
    try:
        r.keys("d")
        check("D opens Quick controls", r.state().get("mode") == "quick", r.state())
        r.keys("4", "sleep:0.5", "right", "sleep:0.5", "ok", "sleep:0.3")   # 5 V EXT → Yes
        v = open(os.path.join(r.tmp, "sysroot", "sys", "class", "leds", "ext_5v_out", "brightness")).read().strip()
        check("Quick controls toggles 5 V EXT", v == "1", v)
        r.keys("6", "sleep:0.3")   # Sound mute toggle
        check("Quick controls toggles mute", "wpctl set-mute" in r.text("calls.log"))
        r.keys("8", "sleep:0.2", "esc", "esc")
        check("ESC leaves Quick controls", r.state().get("mode") == "grid", r.state())
    finally:
        r.close()


def flow_device_keys_and_reload(binary):
    r = Run(binary)
    try:
        r.keys("blup")
        bl = open(os.path.join(r.tmp, "backlight")).read().strip()
        check("brightness key updates backlight in grid", bl == "70", bl)
        r.keys("tab:3.5")
        check("locked before volume test", r.state().get("locked") == "1", r.state())
        r.keys("volup")
        check("volume key works while locked without unlocking",
              r.state().get("locked") == "1" and "wpctl set-volume" in r.text("calls.log"), r.state())
        r.keys("tab", "ok")
        check("TAB then OK unlocks", r.state().get("locked") == "0", r.state())

        # Start a demo app that stays running for ~1.5 s; test device key during app + hot-reload after it exits
        slow = os.path.join(r.tmp, "root", "applications", "files.desktop")
        with open(slow, "w") as f:
            f.write("[Desktop Entry]\nType=Application\nName=Files\nComment=Slow\nCategories=Utility;\nExec=sleep 1.5\n")
        # Trigger reload by starting another quick app first, or start Files directly (already loaded, update exec via shell)
        # Re-open fresh launcher with slow app so its Exec=sleep 1.5 is loaded cleanly
    finally:
        r.close()

    r2 = Run(binary)
    try:
        # Replace files.desktop with a 1.5 s app before starting a fresh run
        r2.close()
        r2 = None
        tmp = tempfile.mkdtemp(prefix="launcher-appkey-")
        try:
            root, home = os.path.join(tmp, "root"), os.path.join(tmp, "home")
            sim_mod.make_demo_root(root)
            with open(os.path.join(root, "applications", "slow-test.desktop"), "w") as f:
                f.write("[Desktop Entry]\nType=Application\nName=SlowTest\nCategories=Utility;\nExec=sleep 1.6\n")
            os.makedirs(os.path.join(home, ".config", "cardputerzero-launcher"))
            sim = sim_mod.Sim()
            sim.start(binary, root, home, 76, tmp)
            try:
                # Search and start SlowTest
                for ch in ("space", "s", "l", "o", "w", "ok"):
                    sim.key(K[ch], 0.0)
                end = time.time() + 3
                while time.time() < end and sim.state().get("app") != "slow-test":
                    time.sleep(0.05)
                running = sim.state().get("app") == "slow-test"
                check("SlowTest app runs", running, sim.state())
                # While app runs: press brightness up AND drop a brand new .desktop file for hot-reload
                sim.key(K["blup"], 0.0)
                with open(os.path.join(root, "applications", "fresh-app.desktop"), "w") as f:
                    f.write("[Desktop Entry]\nType=Application\nName=FreshApp\nCategories=Utility;\nExec=/bin/true\n")
                end = time.time() + 4
                while time.time() < end and sim.state().get("app") != "-":
                    time.sleep(0.1)
                sim.wait_stable(1.0)
                bl = open(os.path.join(tmp, "backlight")).read().strip()
                check("brightness key works while an app runs", bl == "70", bl)
                # Verify hot-reload: search for FreshApp without restarting the launcher
                for ch in ("space", "f", "r", "e", "s", "h"):
                    sim.key(K[ch], 0.0)
                sim.wait_stable(1.0)
                sim.key(K["ok"], 0.0)
                sim.wait_stable(1.0)
                cfg_txt = open(os.path.join(home, ".config", "cardputerzero-launcher", "config.json")).read()
                check("app hot-reload picks up newly installed apps", '"fresh-app"' in cfg_txt, cfg_txt[-200:])
            finally:
                sim.close()
        finally:
            shutil.rmtree(tmp, ignore_errors=True)
    finally:
        if r2:
            r2.close()


def flow_sound_tz_shift(binary):
    # Test PipeWire sink switch, Time zone picker, and Shift+symbol text input
    tmp = tempfile.mkdtemp(prefix="launcher-nm-")
    nm_stub = os.path.join(tmp, "nmcli")
    nm_log = os.path.join(tmp, "nm.log")
    with open(nm_stub, "w") as f:
        f.write('#!/bin/sh\necho "$*" >> %s\nexit 0\n' % nm_log)
    os.chmod(nm_stub, 0o755)
    r = Run(binary, env={"LAUNCHER_NMCLI": nm_stub})
    try:
        # Settings → Sound → Output (row 2) → switch sink
        r.keys("p", "x", "ok", "x", "x", "right", "sleep:0.3")
        check("Sound Output switches PipeWire sink", "wpctl set-default 57" in r.text("calls.log"), r.text("calls.log")[-200:])
        # Settings → System → Time zone → Europe/Berlin → sudo
        r.keys("esc", *["x"] * 5, "ok", "x", "x", "ok")
        check("Settings → System → Time zone opens", r.state().get("page") == "Time_zone", r.state())
        r.keys("x", "ok", "sleep:0.5", "right", "sleep:0.5", "ok", "sleep:0.5")
        r.keys("p", "w", "ok", "sleep:0.5")
        check("Time zone runs timedatectl set-timezone", "set-timezone Europe/Berlin" in r.text("calls.log"), r.text("calls.log")[-250:])
        r.keys("esc", "esc", "esc")
        # Settings → Network → Hidden network: test Shift+1 (!), Shift+2 (@), equal (=), Shift+equal (+)
        r.keys("f", "f", "f", "f", "ok", *["x"] * 4, "ok")
        r.keys("a", "shift+1", "shift+2", "equal", "shift+equal", "ok", "ok", "sleep:0.5")
        nm_txt = open(nm_log).read() if os.path.exists(nm_log) else ""
        check("Shift and symbols work in text fields", "a!@=+" in nm_txt, nm_txt[-200:])
    finally:
        r.close()
        shutil.rmtree(tmp, ignore_errors=True)


def flow_grid_customization(binary):
    tmp_dump = tempfile.mkdtemp(prefix="launcher-grid-")
    dump = os.path.join(tmp_dump, "view.txt")
    r = Run(binary, env={"LAUNCHER_DUMP_VIEW": dump})
    try:
        # Settings → Look: Columns 5→4, Rows 2→3, Style glass→minimal, Labels always→selected, Digits always→fav
        r.keys("p", "x", "x", "x", "ok", "left", "x", "right", "x", "left", "x", "right", "x", "right")
        cfg_txt = open(os.path.join(r.home, ".config", "cardputerzero-launcher", "config.json")).read()
        check("grid customization saves cols/rows/style/labels/digits",
              '"grid_cols": 4' in cfg_txt and '"grid_rows": 3' in cfg_txt and '"tile_style": "minimal"' in cfg_txt
              and '"tile_labels": "selected"' in cfg_txt and '"tile_digits": "fav"' in cfg_txt, cfg_txt[-300:])
        # Live preview with OK and return with any key
        r.keys("ok", "esc", "esc", "esc", "e")
        view_line = open(dump).read().strip() if os.path.exists(dump) else ""
        # Format: "All az app1 app2 ... app12" → 2 header tokens + 12 apps on page 1
        check("4x3 grid renders 12 apps per page on All tab", len(view_line.split()) == 14, view_line)
    finally:
        r.close()
        shutil.rmtree(tmp_dump, ignore_errors=True)


def flow_custom_tabs(binary):
    tmp_dump = tempfile.mkdtemp(prefix="launcher-tabs-")
    dump = os.path.join(tmp_dump, "view.txt")
    r = Run(binary, env={"LAUNCHER_DUMP_VIEW": dump})
    try:
        # Settings → Apps → Tabs & categories → + Add category "Dev"
        r.keys("p", "x", "x", "x", "x", "ok", "x", "ok", "ok", "shift+d", "e", "v", "ok")
        check("adding custom category opens Edit category", r.state().get("page") == "Edit_category", r.state())
        # Assign first app to Dev, return to grid, switch to Dev tab via Q
        r.keys("x", "x", "x", "ok", "ok", "esc", "esc", "esc", "esc", "esc", "q")
        cfg_txt = open(os.path.join(r.home, ".config", "cardputerzero-launcher", "config.json")).read()
        check("custom tab and app assignment saved to config.json",
              '"tabs":' in cfg_txt and '"Dev"' in cfg_txt and '"categories":' in cfg_txt, cfg_txt[-400:])
        view_line = open(dump).read().strip() if os.path.exists(dump) else ""
        check("custom tab appears in grid with assigned app", view_line.startswith("Dev ") and len(view_line.split()) >= 3, view_line)
    finally:
        r.close()
        shutil.rmtree(tmp_dump, ignore_errors=True)


def flow_grid_persistence(binary):
    with tempfile.TemporaryDirectory(prefix="launcher-pages-") as tmp:
        dump = os.path.join(tmp, "view.txt")
        env = {"LAUNCHER_DUMP_VIEW": dump}
        config = {"grid_cols": 3, "grid_rows": 1, "favorites": [], "fill_favorites": False}
        r = Run(binary, config=json.dumps(config), env=env)
        try:
            r.keys("pgdn", "ok", "s", "n", "a", "k", "e", "ok")
            view = open(dump).read().split()
            check("assigning slot 4 stays on the second 3x1 page", view[2:] == ["snake"], view)
        finally:
            r.close()

        r = Run(binary, env=env)
        try:
            # Rename Radio to RF, move it past Tools, then return to the grid.
            r.keys("p", "x", "x", "x", "x", "ok", "x", "ok", "x", "ok", "ok",
                   *["bksp"] * 5, "r", "f", "ok", "x", "x", "right", *["esc"] * 4, "e", "e", "e")
            before = open(dump).read().split()
            check("moved radio tab retains its apps", before[0] == "rf" and "fm-radio" in before, before)
            saved = open(os.path.join(r.home, ".config", "cardputerzero-launcher", "config.json")).read()
        finally:
            r.close()
        r = Run(binary, config=saved, env=env)
        try:
            r.keys("e", "e", "e")
            after = open(dump).read().split()
            check("renamed and moved tab survives restart", after == before, after)
            with open(os.path.join(r.tmp, "root", "applications", "new-radio.desktop"), "w") as f:
                f.write("[Desktop Entry]\nType=Application\nName=Receiver\nCategories=Radio;\nExec=/bin/true\n")
            r.keys("ok")
            check("new radio apps follow the renamed tab on reload",
                  r.wait_for(lambda: "new-radio" in open(dump).read().split()), open(dump).read())
        finally:
            r.close()


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--bin", default=os.path.join(HERE, "..", "build", "cardputerzero-launcher"))
    ap.add_argument("--asan", help="sanitizer build to run the flows with (default: --bin)")
    a = ap.parse_args()
    binary = os.path.abspath(a.bin)
    flows_bin = os.path.abspath(a.asan or a.bin)
    for b in {binary, flows_bin}:
        if not os.access(b, os.X_OK):
            ap.error("%s not found, run make first" % b)
    static_checks(binary)
    for flow in (flow_settings_sudo, flow_lock_mode, flow_battery, flow_idle, flow_broken_config, flow_bluetooth,
                 flow_quick_controls, flow_device_keys_and_reload, flow_sound_tz_shift,
                 flow_grid_customization, flow_custom_tabs, flow_grid_persistence):
        try:
            flow(flows_bin)
        except RuntimeError as e:   # the launcher died: a sanitizer report is in its log
            check(flow.__name__, False, str(e))
    failed = results.count(False)
    print("%d checks, %d failed" % (len(results), failed))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
