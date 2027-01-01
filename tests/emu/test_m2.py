#!/usr/bin/env python3
"""M2 emulator tests: hub enumeration, Launch + mouse behind a hub, hotplug."""

import sys

import harness as h


def require(cond, what):
    if not cond:
        raise AssertionError(what)
    print("ok  -", what)


def exchange(emu, *cmds):
    emu.mac.replies.clear()
    emu.mac.cmds.clear()
    for cmd in cmds:
        emu.mac.send(*cmd)
    emu.run_chunks(1, instructions=100000)
    return list(emu.mac.replies)


def boot_hub(children, nports=4, max_chunks=100):
    hub = h.HubDevice(children, nports=nports)
    emu = h.WombatEmu(root=hub)
    ok = emu.run_until(
        lambda: all(c.configured == 1 and c.proto == 0
                    for c in children.values()),
        max_chunks=max_chunks, instructions=100000)
    return emu, hub, ok


def test_launch_and_mouse_via_hub():
    kbd = h.make_launch_device("midi")
    mouse = h.make_mouse_device()
    emu, hub, ok = boot_hub({1: kbd, 2: mouse})
    require(ok, "hub: Launch and mouse are enumerated and configured")
    require(kbd.addr == 2 and mouse.addr == 3,
            "hub: downstream devices get addresses 2 and 3")
    require(kbd.proto_ifaces == [0] and mouse.proto_ifaces == [0],
            "hub: boot protocol set on the right interfaces")
    require((emu.gpio.get(0x1F886130, 0) & 0x80) == 0,
            "hub: LED A on once host layer is ready")

    r = exchange(emu, (0x2F,))
    require(r == [(0x2F, b"\x62\x02")], "hub: keyboard ADB reg3 works")

    kbd.queue_report(1, h.kbd_report(0, [0x19]))     # 'v'
    emu.run_chunks(1, instructions=100000)
    r = exchange(emu, (0x2C,))
    require(r == [(0x2C, b"\x09\xff")], "hub: Launch key reaches ADB")
    kbd.queue_report(1, h.kbd_report(0, []))
    emu.run_chunks(1, instructions=100000)
    r = exchange(emu, (0x2C,))
    require(r == [(0x2C, b"\x89\xff")], "hub: Launch release reaches ADB")

    mouse.queue_report(1, h.mouse_report(0, -3, 7))
    emu.run_chunks(1, instructions=100000)
    r = exchange(emu, (0x3C,))
    require(r == [(0x3C, b"\x87\x7d")], "hub: mouse movement reaches ADB")
    require((r[0][1][1] & 0x7F) == 0x7D, "hub: negative X delta encoded")
    require((r[0][1][0] & 0x7F) == 0x07, "hub: positive Y delta encoded")


def test_hotplug_mouse():
    kbd = h.make_launch_device("midi")
    emu, hub, ok = boot_hub({1: kbd})
    require(ok, "hotplug: Launch enumerated via hub")

    mouse = h.make_mouse_device()
    hub.plug(3, mouse)
    ok = emu.run_until(lambda: mouse.configured == 1 and mouse.proto == 0,
                       max_chunks=60, instructions=100000)
    require(ok, "hotplug: mouse plugged into port 3 is enumerated")
    require(mouse.addr == 3, "hotplug: mouse gets next free address")

    mouse.queue_report(1, h.mouse_report(1, 5, 0))
    emu.run_chunks(1, instructions=100000)
    r = exchange(emu, (0x3C,))
    require(r == [(0x3C, b"\x00\x05")], "hotplug: new mouse reaches ADB")


def test_unplug_replug():
    kbd = h.make_launch_device("stock")
    mouse = h.make_mouse_device()
    emu, hub, ok = boot_hub({1: kbd, 2: mouse})
    require(ok, "replug: initial Launch and mouse enumerate")

    hub.unplug(2)
    emu.run_chunks(3, instructions=100000)
    mouse2 = h.make_mouse_device()
    hub.plug(2, mouse2)
    ok = emu.run_until(lambda: mouse2.configured == 1 and mouse2.proto == 0,
                       max_chunks=60, instructions=100000)
    require(ok, "replug: replacement mouse is enumerated")
    require(mouse2.addr == 3, "replug: freed address is reused")

    mouse2.queue_report(1, h.mouse_report(0, 1, 2))
    emu.run_chunks(1, instructions=100000)
    r = exchange(emu, (0x3C,))
    require(r == [(0x3C, b"\x82\x01")], "replug: replacement mouse works")

    kbd.queue_report(1, h.kbd_report(0, [0x04]))     # 'a'
    emu.run_chunks(1, instructions=100000)
    r = exchange(emu, (0x2C,))
    require(r == [(0x2C, b"\x00\xff")], "replug: Launch keyboard still works")


def test_root_detach_reattach():
    kbd = h.make_launch_device("midi")
    mouse = h.make_mouse_device()
    emu, hub, ok = boot_hub({1: kbd, 2: mouse})
    require(ok, "root replug: initial Launch and mouse enumerate")

    # Hold a key, then pull the USB cable to the Wombat.
    kbd.queue_report(1, h.kbd_report(0, [0x04]))     # 'a' held
    emu.run_chunks(1, instructions=100000)
    r = exchange(emu, (0x2C,))
    require(r == [(0x2C, b"\x00\xff")], "root replug: key press seen before unplug")

    emu.detach_root()
    emu.run_chunks(2, instructions=100000)
    r = exchange(emu, (0x2C,))
    require(r == [(0x2C, b"\x80\xff")],
            "root replug: unplug synthesizes a key release")

    # Plug a fresh Launch + mouse back in; firmware must re-enumerate itself.
    kbd2 = h.make_launch_device("midi")
    mouse2 = h.make_mouse_device()
    hub2 = h.HubDevice({1: kbd2, 2: mouse2}, nports=4)
    emu.attach_root(hub2)
    ok = emu.run_until(
        lambda: kbd2.configured == 1 and mouse2.configured == 1 and
        kbd2.proto == 0 and mouse2.proto == 0,
        max_chunks=120, instructions=100000)
    require(ok, "root replug: firmware re-enumerates Launch and mouse")

    mouse2.queue_report(1, h.mouse_report(0, 4, -2))
    emu.run_chunks(1, instructions=100000)
    r = exchange(emu, (0x3C,))
    require(r == [(0x3C, b"\xfe\x04")], "root replug: mouse works after replug")

    kbd2.queue_report(1, h.kbd_report(0, [0x19]))    # 'v'
    emu.run_chunks(1, instructions=100000)
    r = exchange(emu, (0x2C,))
    require(r == [(0x2C, b"\x09\xff")], "root replug: keyboard works after replug")


def test_boot_no_device_then_attach():
    emu = h.WombatEmu(root=None)
    emu.run_chunks(10, instructions=100000)
    kbd = h.make_keyboard_device()
    emu.attach_root(kbd)
    ok = emu.run_until(lambda: kbd.configured == 1 and kbd.proto == 0,
                       max_chunks=80, instructions=100000)
    require(ok, "cold plug: USB device attached after boot enumerates")
    kbd.queue_report(1, h.kbd_report(0, [0x04]))     # 'a'
    emu.run_chunks(1, instructions=100000)
    r = exchange(emu, (0x2C,))
    require(r == [(0x2C, b"\x00\xff")], "cold plug: keyboard works after later attach")


def main():
    test_boot_no_device_then_attach()
    test_launch_and_mouse_via_hub()
    test_hotplug_mouse()
    test_unplug_replug()
    test_root_detach_reattach()
    print("M2 emulator tests passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
