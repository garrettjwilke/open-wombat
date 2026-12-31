#!/usr/bin/env python3
"""M3 emulator tests: report-protocol mice, combo devices, multiple devices."""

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


def drain_kbd_events(emu, max_rounds=5):
    events = []
    for _ in range(max_rounds):
        r = exchange(emu, (0x2C,))
        if not r:
            break
        events += emu.mac.take_events()
    return events


def boot_dev(emu, predicate, max_chunks=100):
    return emu.run_until(predicate, max_chunks=max_chunks, instructions=100000)


def test_report_protocol_mouse():
    dev = h.make_report_mouse_device()
    emu = h.WombatEmu(device=dev)
    ok = boot_dev(emu, lambda: dev.configured == 1 and dev.proto == 1)
    require(ok, "report mouse: firmware fetched descriptor and set report protocol")
    require(dev.proto_ifaces == [0], "report mouse: SET_PROTOCOL(1) on interface 0")

    # Report ID 7: buttons=0x01 (left), dx=10, dy=-5, wheel=0.
    dev.queue_report(1, bytes([0x07, 0x01, 10, 0xFB, 0]))
    emu.run_chunks(1, instructions=100000)
    r = exchange(emu, (0x3C,))
    require(r == [(0x3C, b"\x7b\x0a")],
            "report mouse: left button + movement decoded and sent over ADB")

    dev.queue_report(1, bytes([0x07, 0x00, 5, 3, 0]))
    emu.run_chunks(1, instructions=100000)
    r = exchange(emu, (0x3C,))
    require(r == [(0x3C, b"\x83\x05")],
            "report mouse: release and second movement decoded")

    # Wrong report ID must be ignored.
    dev.queue_report(1, bytes([0x08, 0x01, 50, 50, 0]))
    emu.run_chunks(1, instructions=100000)
    r = exchange(emu, (0x3C,))
    require(r == [(0x3C, b"\x80\x00")], "report mouse: wrong report ID ignored")


def test_combo_boot_device():
    dev = h.make_combo_boot_device()
    emu = h.WombatEmu(device=dev)
    ok = boot_dev(emu, lambda: dev.configured == 1 and
                  sorted(dev.proto_ifaces) == [0, 1])
    require(ok, "combo: both boot interfaces configured")

    dev.queue_report(1, h.kbd_report(0, [0x04]))     # 'a' on ep1
    dev.queue_report(2, h.mouse_report(0, 5, 3))     # mouse on ep2
    emu.run_chunks(1, instructions=100000)
    r = exchange(emu, (0x2C,), (0x3C,))
    kbd = [x for x in r if x[0] == 0x2C]
    mou = [x for x in r if x[0] == 0x3C]
    require(kbd == [(0x2C, b"\x00\xff")], "combo: keyboard works on ep1")
    require(mou == [(0x3C, b"\x83\x05")], "combo: mouse works on ep2")

    dev.queue_report(1, h.kbd_report(0, []))
    dev.queue_report(2, h.mouse_report(0, 0, 0))
    emu.run_chunks(1, instructions=100000)
    r = exchange(emu, (0x2C,), (0x3C,))
    require((0x2C, b"\x80\xff") in r, "combo: keyboard release works")
    require((0x3C, b"\x80\x00") in r, "combo: mouse idle report works")


def test_multiple_keyboards():
    k1 = h.make_launch_device("stock")
    k2 = h.make_launch_device("stock")
    hub = h.HubDevice({1: k1, 2: k2}, nports=4)
    emu = h.WombatEmu(root=hub)
    ok = boot_dev(emu, lambda: k1.configured == 1 and k2.configured == 1 and
                  k1.proto == 0 and k2.proto == 0)
    require(ok, "multi-kbd: two Launch keyboards enumerated")
    require(k1.addr != k2.addr, "multi-kbd: distinct USB addresses")

    k1.queue_report(1, h.kbd_report(0, [0x04]))      # k1 holds 'a'
    emu.run_chunks(1, instructions=100000)
    require(drain_kbd_events(emu) == [0x00], "multi-kbd: k1 press 'a'")

    k2.queue_report(1, h.kbd_report(0, [0x05]))      # k2 presses 'b'
    emu.run_chunks(1, instructions=100000)
    require(drain_kbd_events(emu) == [0x0B], "multi-kbd: k2 press 'b' only")

    k2.queue_report(1, h.kbd_report(0, []))
    emu.run_chunks(1, instructions=100000)
    require(drain_kbd_events(emu) == [0x8B], "multi-kbd: k2 release 'b' only")

    k1.queue_report(1, h.kbd_report(0, []))
    emu.run_chunks(1, instructions=100000)
    require(drain_kbd_events(emu) == [0x80], "multi-kbd: k1 release 'a'")

    # Same key held on both keyboards: only one press and one release.
    k1.queue_report(1, h.kbd_report(0, [0x1E]))      # '1'
    emu.run_chunks(1, instructions=100000)
    require(drain_kbd_events(emu) == [0x12], "multi-kbd: same key press from k1")
    k2.queue_report(1, h.kbd_report(0, [0x1E]))
    emu.run_chunks(1, instructions=100000)
    require(drain_kbd_events(emu) == [], "multi-kbd: duplicate hold sends no event")
    k1.queue_report(1, h.kbd_report(0, []))
    emu.run_chunks(1, instructions=100000)
    require(drain_kbd_events(emu) == [], "multi-kbd: k1 release keeps key held")
    k2.queue_report(1, h.kbd_report(0, []))
    emu.run_chunks(1, instructions=100000)
    require(drain_kbd_events(emu) == [0x92], "multi-kbd: k2 release ends hold")


def test_multiple_mice():
    m1 = h.make_mouse_device()
    m2 = h.make_mouse_device()
    hub = h.HubDevice({1: m1, 2: m2}, nports=4)
    emu = h.WombatEmu(root=hub)
    ok = boot_dev(emu, lambda: m1.configured == 1 and m2.configured == 1 and
                  m1.proto == 0 and m2.proto == 0)
    require(ok, "multi-mouse: both mice enumerated")
    require(m1.addr != m2.addr, "multi-mouse: distinct USB addresses")

    m1.queue_report(1, h.mouse_report(0, 3, 4))
    m2.queue_report(1, h.mouse_report(0, 5, -1))
    emu.run_chunks(1, instructions=100000)
    r = exchange(emu, (0x3C,))
    require(r == [(0x3C, b"\x83\x08")],
            "multi-mouse: movement accumulates from both mice")

    m1.queue_report(1, h.mouse_report(1, 0, 0))
    emu.run_chunks(1, instructions=100000)
    r = exchange(emu, (0x3C,))
    require(r == [(0x3C, b"\x00\x00")], "multi-mouse: m1 left button press")

    m2.queue_report(1, h.mouse_report(1, 0, 0))
    emu.run_chunks(1, instructions=100000)
    r = exchange(emu, (0x3C,))
    require(r == [(0x3C, b"\x00\x00")], "multi-mouse: both buttons held")

    m1.queue_report(1, h.mouse_report(0, 0, 0))
    emu.run_chunks(1, instructions=100000)
    r = exchange(emu, (0x3C,))
    require(r == [(0x3C, b"\x00\x00")],
            "multi-mouse: releasing m1 keeps button held by m2")

    m2.queue_report(1, h.mouse_report(0, 0, 0))
    emu.run_chunks(1, instructions=100000)
    r = exchange(emu, (0x3C,))
    require(r == [(0x3C, b"\x80\x00")],
            "multi-mouse: releasing m2 releases ADB button")


def test_right_click_ctrl_left():
    dev = h.make_mouse_device()
    emu = h.WombatEmu(device=dev)
    ok = boot_dev(emu, lambda: dev.configured == 1 and dev.proto == 0)
    require(ok, "right-click: boot mouse enumerated")

    # USB right button: Ctrl event must be delivered before the mouse click.
    dev.queue_report(1, h.mouse_report(0x02, 0, 0))
    emu.run_chunks(1, instructions=100000)
    r = exchange(emu, (0x3C,))
    require(r == [(0x3C, b"\x80\x00")],
            "right-click: mouse stays released until Ctrl is delivered")
    r = exchange(emu, (0x2C,))
    require(r == [(0x2C, b"\x36\xff")],
            "right-click: synthetic ADB Ctrl press event queued")
    r = exchange(emu, (0x2E,))
    require(len(r) == 1 and (r[0][1][0] & 0x08) == 0,
            "right-click: keyboard reg2 reports Control held")
    emu.run_chunks(1, instructions=100000)
    r = exchange(emu, (0x3C,))
    require(r == [(0x3C, b"\x00\x00")],
            "right-click: ADB mouse left button pressed after Ctrl delivered")

    # Release: mouse up first, Ctrl stays held until mouse release is served.
    dev.queue_report(1, h.mouse_report(0x00, 0, 0))
    emu.run_chunks(1, instructions=100000)
    r = exchange(emu, (0x3C,))
    require(r == [(0x3C, b"\x80\x00")],
            "right-click: ADB mouse left button released first")
    r = exchange(emu, (0x2C,))
    require(r == [(0x2C, b"\xb6\xff")],
            "right-click: synthetic ADB Ctrl release event follows mouse-up")
    r = exchange(emu, (0x2E,))
    require(len(r) == 1 and (r[0][1][0] & 0x08) != 0,
            "right-click: keyboard reg2 Control released")

    # Normal left click must not emit Ctrl events.
    dev.queue_report(1, h.mouse_report(0x01, 0, 0))
    emu.run_chunks(1, instructions=100000)
    r = exchange(emu, (0x3C,))
    require(r == [(0x3C, b"\x00\x00")], "left click: mouse button down")
    r = exchange(emu, (0x2C,))
    require(r == [], "left click: no Ctrl event queued")
    dev.queue_report(1, h.mouse_report(0x00, 0, 0))
    emu.run_chunks(1, instructions=100000)
    r = exchange(emu, (0x3C,))
    require(r == [(0x3C, b"\x80\x00")], "left click: mouse button up")

def main():
    test_report_protocol_mouse()
    test_combo_boot_device()
    test_multiple_keyboards()
    test_multiple_mice()
    test_right_click_ctrl_left()
    print("M3 emulator tests passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
