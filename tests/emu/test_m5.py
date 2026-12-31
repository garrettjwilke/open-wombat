#!/usr/bin/env python3
"""M5 emulator tests: report-protocol keyboards (non-boot HID)."""

import struct
import sys

import harness as h


def require(cond, what):
    if not cond:
        raise AssertionError(what)
    print("ok  -", what)


def exchange(emu, *cmds):
    emu.mac.replies.clear()
    emu.mac.cmds.clear()
    for c in cmds:
        emu.mac.send(*c)
    emu.run_chunks(1, instructions=50000)
    return list(emu.mac.replies)


def drain_kbd_events(emu, max_rounds=10):
    events = []
    for _ in range(max_rounds):
        r = exchange(emu, (0x2C,))
        if not r:
            break
        events += emu.mac.take_events()
    return events


def kbd_report(mods=0, keys=()):
    r = [0x01, mods, 0x00] + [0] * 6
    for i, k in enumerate(keys[:6]):
        r[3 + i] = k
    return bytes(r)


def boot_report_keyboard():
    dev = h.make_report_keyboard_device()
    emu = h.WombatEmu(device=dev)
    ok = emu.run_until(lambda: dev.configured == 1 and dev.proto == 1,
                       max_chunks=80, instructions=100000)
    if not ok:
        raise AssertionError("report keyboard did not enumerate")
    return emu, dev


def main():
    emu, dev = boot_report_keyboard()
    require(dev.proto_ifaces == [0],
            "report keyboard: SET_PROTOCOL(report) on interface 0")
    drain_kbd_events(emu)

    dev.queue_report(1, kbd_report(0, [0x04]))       # 'a'
    emu.run_chunks(1, instructions=50000)
    require(drain_kbd_events(emu) == [0x00],
            "report keyboard: key press decoded")
    dev.queue_report(1, kbd_report(0, []))
    emu.run_chunks(1, instructions=50000)
    require(drain_kbd_events(emu) == [0x80],
            "report keyboard: key release decoded")

    dev.queue_report(1, kbd_report(0x02, [0x04]))    # Shift + a
    emu.run_chunks(1, instructions=50000)
    ev = drain_kbd_events(emu)
    require(0x00 in ev and 0x38 in ev,
            "report keyboard: key + Shift modifier events")
    r = exchange(emu, (0x2E,))
    require(len(r) == 1 and (r[0][1][0] & 0x04) == 0,
            "report keyboard: modifier register reflects Shift")
    dev.queue_report(1, kbd_report(0, []))
    emu.run_chunks(1, instructions=50000)
    ev = drain_kbd_events(emu)
    require(0x80 in ev and 0xB8 in ev,
            "report keyboard: key + Shift release events")

    # Multiple keys held at once, then one released.
    dev.queue_report(1, kbd_report(0, [0x04, 0x05]))
    emu.run_chunks(1, instructions=50000)
    ev = drain_kbd_events(emu)
    require(0x00 in ev and 0x0B in ev,
            "report keyboard: multiple simultaneous keys")
    dev.queue_report(1, kbd_report(0, [0x04]))
    emu.run_chunks(1, instructions=50000)
    require(drain_kbd_events(emu) == [0x8B],
            "report keyboard: releasing one key leaves the other held")
    dev.queue_report(1, kbd_report(0, []))
    emu.run_chunks(1, instructions=50000)
    require(drain_kbd_events(emu) == [0x80],
            "report keyboard: final release")

    # Hotkeys work from report-protocol keyboards too (W toggles scroll mode).
    raw = bytes(emu.uc.mem_read(0x1D03F800, 16))
    require(raw == b"\xff" * 16, "report keyboard: no settings saved yet")
    dev.queue_report(1, kbd_report(0x07, [0x1A]))    # Ctrl+Alt+Shift+W
    emu.run_chunks(1, instructions=50000)
    ev = drain_kbd_events(emu)
    require(0x0D not in ev and 0x8D not in ev,
            "report keyboard: hotkey key intercepted")
    raw = bytes(emu.uc.mem_read(0x1D03F800, 16))
    magic, version, size, mode, scale, scroll, hostcfg, crc = \
        struct.unpack("<IHHBBBBI", raw)
    require(magic == 0x4F574234 and version == 3 and size == 16,
            "report keyboard: settings blob saved")
    require(scroll == 1, "report keyboard: hotkey W saved true-wheel mode")
    dev.queue_report(1, kbd_report(0, []))
    emu.run_chunks(1, instructions=50000)
    drain_kbd_events(emu)

    print("M5 emulator tests passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
