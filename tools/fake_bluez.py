#!/usr/bin/env python3
"""Stand-in for BlueZ on a private session bus, for tools/screenshot.py.

Adapter hci0 "CardputerZero", two paired devices (headphones connected, keyboard not).
StartDiscovery adds a phone (pairs with RequestConfirmation 123456), a speaker (RequestPinCode,
PIN 0000) and a device without a name. Calls are logged to the file named in FAKE_BLUEZ_LOG.
Needs python3-dbus and python3-gi.
"""
import os
import dbus
import dbus.service
import dbus.mainloop.glib
from gi.repository import GLib

LOG = os.environ.get("FAKE_BLUEZ_LOG", os.devnull)
AD = "/org/bluez/hci0"
DEV1 = "org.bluez.Device1"
ADP1 = "org.bluez.Adapter1"
PROPS = "org.freedesktop.DBus.Properties"


def log(*a):
    with open(LOG, "a") as f:
        f.write(" ".join(str(x) for x in a) + "\n")


class Device(dbus.service.Object):
    def __init__(self, bus, owner, addr, name, paired=False, connected=False, rssi=None, method=None):
        self.path = AD + "/dev_" + addr.replace(":", "_")
        super().__init__(bus, self.path)
        self.owner, self.method = owner, method
        self.p = {"Address": addr, "Alias": name or addr.replace(":", "-"), "Paired": dbus.Boolean(paired),
                  "Connected": dbus.Boolean(connected), "Trusted": dbus.Boolean(paired),
                  "Adapter": dbus.ObjectPath(AD)}
        if name:
            self.p["Name"] = name
        if rssi is not None:
            self.p["RSSI"] = dbus.Int16(rssi)

    def props(self):
        return dbus.Dictionary(self.p, signature="sv")

    @dbus.service.method(PROPS, in_signature="ssv")
    def Set(self, ifc, k, v):
        log("set", self.p["Alias"], k, v)
        self.p[k] = v

    @dbus.service.method(PROPS, in_signature="ss", out_signature="v")
    def Get(self, ifc, k):
        return self.p[k]

    @dbus.service.method(DEV1)
    def Connect(self):
        log("connect", self.p["Alias"])
        self.p["Connected"] = dbus.Boolean(True)

    @dbus.service.method(DEV1)
    def Disconnect(self):
        log("disconnect", self.p["Alias"])
        self.p["Connected"] = dbus.Boolean(False)

    @dbus.service.method(DEV1, async_callbacks=("ok", "err"))
    def Pair(self, ok, err):
        log("pair", self.p["Alias"])
        ag = self.owner.agent
        if not ag:
            err(dbus.DBusException("no agent", name="org.bluez.Error.AuthenticationFailed"))
            return
        obj = self.owner.bus.get_object(ag[0], ag[1])
        agent = dbus.Interface(obj, "org.bluez.Agent1")

        def done(*res):
            if self.method == "pin" and (not res or str(res[0]) != "0000"):
                log("pair-wrong-pin", self.p["Alias"], res)
                err(dbus.DBusException("wrong pin", name="org.bluez.Error.AuthenticationFailed"))
                return
            log("paired", self.p["Alias"], *res)
            self.p["Paired"] = dbus.Boolean(True)
            ok()

        def fail(e):
            log("pair-rejected", self.p["Alias"], e.get_dbus_name())
            err(dbus.DBusException("rejected", name="org.bluez.Error.AuthenticationRejected"))

        if self.method == "confirm":
            agent.RequestConfirmation(dbus.ObjectPath(self.path), dbus.UInt32(123456), reply_handler=done,
                                      error_handler=fail, timeout=120)
        else:
            agent.RequestPinCode(dbus.ObjectPath(self.path), reply_handler=done, error_handler=fail, timeout=120)


class Adapter(dbus.service.Object):
    def __init__(self, bus):
        super().__init__(bus, AD)
        self.bus = bus
        self.agent = None
        self.found = False
        self.p = {"Address": "00:11:22:33:44:55", "Alias": "CardputerZero", "Powered": dbus.Boolean(True),
                  "Discoverable": dbus.Boolean(False), "Discovering": dbus.Boolean(False)}
        self.devs = [Device(bus, self, "AA:BB:CC:00:00:01", "Headphones", True, True),
                     Device(bus, self, "AA:BB:CC:00:00:02", "Keyboard", True, False)]

    @dbus.service.method(PROPS, in_signature="ssv")
    def Set(self, ifc, k, v):
        log("adapter-set", k, v)
        self.p[k] = v
        if k == "Powered" and not v:
            self.p["Discoverable"] = dbus.Boolean(False)
            for d in self.devs:
                d.p["Connected"] = dbus.Boolean(False)

    @dbus.service.method(PROPS, in_signature="ss", out_signature="v")
    def Get(self, ifc, k):
        return self.p[k]

    @dbus.service.method(ADP1)
    def StartDiscovery(self):
        log("start-discovery")
        self.p["Discovering"] = dbus.Boolean(True)
        if not self.found:
            self.found = True
            self.devs += [Device(self.bus, self, "AA:BB:CC:00:00:03", "Phone", rssi=-48, method="confirm"),
                          Device(self.bus, self, "AA:BB:CC:00:00:04", "Speaker", rssi=-71, method="pin"),
                          Device(self.bus, self, "4A:11:22:33:44:55", None, rssi=-80, method="pin")]

    @dbus.service.method(ADP1)
    def StopDiscovery(self):
        log("stop-discovery")
        self.p["Discovering"] = dbus.Boolean(False)

    @dbus.service.method(ADP1, in_signature="o")
    def RemoveDevice(self, path):
        log("remove", path)
        for d in self.devs:
            if d.path == path:
                d.remove_from_connection()
                self.devs.remove(d)
                return
        raise dbus.DBusException("unknown", name="org.bluez.Error.DoesNotExist")


class Root(dbus.service.Object):
    def __init__(self, bus, adapter):
        super().__init__(bus, "/")
        self.a = adapter

    @dbus.service.method("org.freedesktop.DBus.ObjectManager", out_signature="a{oa{sa{sv}}}")
    def GetManagedObjects(self):
        out = {dbus.ObjectPath(AD): {ADP1: dbus.Dictionary(self.a.p, signature="sv")}}
        if self.a.p["Powered"]:
            for d in self.a.devs:
                out[dbus.ObjectPath(d.path)] = {DEV1: d.props()}
        return out


class AgentManager(dbus.service.Object):
    def __init__(self, bus, adapter):
        super().__init__(bus, "/org/bluez")
        self.a = adapter

    @dbus.service.method("org.bluez.AgentManager1", in_signature="os", sender_keyword="sender")
    def RegisterAgent(self, path, cap, sender=None):
        log("register-agent", path, cap)
        self.a.agent = (sender, path)

    @dbus.service.method("org.bluez.AgentManager1", in_signature="o")
    def RequestDefaultAgent(self, path):
        log("default-agent", path)


def main():
    dbus.mainloop.glib.DBusGMainLoop(set_as_default=True)
    bus = dbus.SessionBus()
    name = dbus.service.BusName("org.bluez", bus)
    a = Adapter(bus)
    Root(bus, a)
    AgentManager(bus, a)
    log("ready")
    GLib.MainLoop().run()
    del name


if __name__ == "__main__":
    main()
