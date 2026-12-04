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
    for flow in (flow_settings_sudo, flow_lock_mode, flow_battery, flow_broken_config, flow_bluetooth):
        try:
            flow(flows_bin)
        except RuntimeError as e:   # the launcher died: a sanitizer report is in its log
            check(flow.__name__, False, str(e))
    failed = results.count(False)
    print("%d checks, %d failed" % (len(results), failed))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
