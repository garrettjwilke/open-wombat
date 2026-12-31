#!/usr/bin/env python3
"""M4 emulator tests: preferences hotkeys, flash save/load, CRC/defaults."""

import struct
import sys
import zlib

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


def drain_kbd_events(emu, max_rounds=8):
    events = []
    for _ in range(max_rounds):
        r = exchange(emu, (0x2C,))
        if not r:
            break
        events += emu.mac.take_events()
    return events


def boot_combo(settings=None):
    dev = h.make_combo_boot_device()
    emu = h.WombatEmu(device=dev)
    if settings is not None:
        emu.uc.mem_write(0x1D03F800, settings)
    ok = emu.run_until(lambda: dev.configured == 1 and
                       sorted(dev.proto_ifaces) == [0, 1],
                       max_chunks=80, instructions=100000)
    if not ok:
        raise AssertionError("combo device did not enumerate")
    return emu, dev


def press_hotkey(emu, dev, usage):
    # Ctrl+Alt+Shift held, command key pressed and released, then modifiers.
    for mods, keys in [(0x07, []), (0x07, [usage]), (0x07, []), (0x00, [])]:
        dev.queue_report(1, h.kbd_report(mods, keys))
        emu.run_chunks(1, instructions=50000)
    emu.run_chunks(1, instructions=50000)


def read_blob(emu):
    raw = bytes(emu.uc.mem_read(0x1D03F800, 16))
    magic, version, size, mode, scale, crc = struct.unpack("<IHHBB2xI", raw)
    return raw, magic, version, size, mode, scale, crc


def check_blob(emu, mode, scale):
    raw, magic, version, size, m, s, crc = read_blob(emu)
    require(magic == 0x4F574234 and version == 1 and size == 16,
            "settings: header magic/version/size")
    require(crc == (zlib.crc32(raw[:12]) & 0xFFFFFFFF),
            "settings: CRC32 matches")
    require(m == mode and s == scale,
            "settings: saved mode=%d scale=%d" % (mode, scale))


def test_invalid_settings_defaults():
    # Valid magic/version but corrupted CRC -> firmware must use defaults.
    bad = struct.pack("<IHHBB2xI", 0x4F574234, 1, 16, 1, 8, 0xDEADBEEF)
    emu, dev = boot_combo(settings=bad)
    r = exchange(emu, (0x3F,))
    require(r == [(0x3F, b"\x63\x01")],
            "defaults: invalid CRC ignored, mouse handler 1 (standard)")
    dev.queue_report(2, h.mouse_report(0, 3, 0))
    emu.run_chunks(1, instructions=50000)
    r = exchange(emu, (0x3C,))
    require(r == [(0x3C, b"\x80\x03")],
            "defaults: mouse scale is 1x with invalid settings")


def test_hotkeys_save_and_persist():
    emu, dev = boot_combo()
    events = drain_kbd_events(emu)
    require(events == [], "hotkey: no pending keyboard events at boot")

    # Ctrl+Alt+Shift+R toggles right-click mode to real button 2 and saves.
    press_hotkey(emu, dev, 0x15)
    ev = drain_kbd_events(emu)
    require(0x0F not in ev and 0x8F not in ev,
            "hotkey R: R key itself was intercepted (no ADB r press/release)")
    check_blob(emu, mode=1, scale=1)
    r = exchange(emu, (0x3F,))
    require(r == [(0x3F, b"\x63\x04")],
            "hotkey R: mouse now presents handler 4 (extended)")

    # Ctrl+Alt+Shift+M cycles mouse scale 1->2->4->8->1->2.
    for expected in (2, 4, 8, 1, 2):
        press_hotkey(emu, dev, 0x10)
        ev = drain_kbd_events(emu)
        require(0x2E not in ev and 0xAE not in ev,
                "hotkey M: M key itself was intercepted")
        check_blob(emu, mode=1, scale=expected)

    # Scale 2x, extended handler 4: dx=2,dy=1 -> dx=4,dy=2.
    dev.queue_report(2, h.mouse_report(0, 2, 1))
    emu.run_chunks(1, instructions=50000)
    r = exchange(emu, (0x3C,))
    require(r == [(0x3C, b"\x82\x84\x88")],
            "scale: mouse movement multiplied by 2 in real-right mode")

    # Power-cycle: copy settings page and boot a fresh instance.
    raw, *_ = read_blob(emu)
    emu2, dev2 = boot_combo(settings=raw)
    r = exchange(emu2, (0x3F,))
    require(r == [(0x3F, b"\x63\x04")],
            "persist: handler 4 restored from saved settings")
    dev2.queue_report(2, h.mouse_report(0, 1, 0))
    emu2.run_chunks(2, instructions=50000)
    r = exchange(emu2, (0x3C,))
    require(r == [(0x3C, b"\x80\x82\x88")],
            "persist: mouse scale 2 restored from saved settings")

    # Toggle right-click mode back to Ctrl+left and save.
    press_hotkey(emu2, dev2, 0x15)
    drain_kbd_events(emu2)
    check_blob(emu2, mode=0, scale=2)
    r = exchange(emu2, (0x3F,))
    require(r == [(0x3F, b"\x63\x01")],
            "hotkey R again: mouse back to standard handler 1")


def main():
    test_invalid_settings_defaults()
    test_hotkeys_save_and_persist()
    print("M4 emulator tests passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
