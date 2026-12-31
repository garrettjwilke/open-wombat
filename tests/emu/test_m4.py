#!/usr/bin/env python3
"""M4 emulator tests: preferences hotkeys, flash save/load, CRC/defaults,
scroll-wheel modes (arrow-key simulation and open-wombat wheel extension)."""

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


def drain_kbd_events(emu, max_rounds=12):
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


def boot_report_mouse():
    dev = h.make_report_mouse_device()
    emu = h.WombatEmu(device=dev)
    ok = emu.run_until(lambda: dev.configured == 1 and dev.proto == 1,
                       max_chunks=80, instructions=100000)
    if not ok:
        raise AssertionError("report mouse did not enumerate")
    return emu, dev


def press_hotkey(emu, dev, usage):
    # Ctrl+Alt+Shift held, command key pressed and released, then modifiers.
    for mods, keys in [(0x07, []), (0x07, [usage]), (0x07, []), (0x00, [])]:
        dev.queue_report(1, h.kbd_report(mods, keys))
        emu.run_chunks(1, instructions=50000)
    emu.run_chunks(1, instructions=50000)


def wheel_report(emu, dev, wheel):
    dev.queue_report(2, h.mouse_report(0, 0, 0, wheel))
    emu.run_chunks(1, instructions=50000)


def blob_bytes(mode, scale, scroll, version=3, crc=None, host=0):
    raw = struct.pack("<IHHBBBB", 0x4F574234, version, 16, mode, scale,
                      scroll, host)
    if crc is None:
        crc = zlib.crc32(raw) & 0xFFFFFFFF
    return raw + struct.pack("<I", crc)


def read_blob(emu):
    raw = bytes(emu.uc.mem_read(0x1D03F800, 16))
    magic, version, size, mode, scale, scroll, reserved, crc = \
        struct.unpack("<IHHBBBB I".replace(" ", ""), raw)
    return raw, magic, version, size, mode, scale, scroll, crc


def check_blob(emu, mode, scale, scroll=0, host=0):
    raw, magic, version, size, m, s, sc, crc = read_blob(emu)
    require(magic == 0x4F574234 and version == 3 and size == 16,
            "settings: header magic/version/size")
    require(crc == (zlib.crc32(raw[:12]) & 0xFFFFFFFF),
            "settings: CRC32 matches")
    require(m == mode and s == scale and sc == scroll,
            "settings: saved mode=%d scale=%d scroll=%d" %
            (mode, scale, scroll))
    hc = raw[11]
    require(hc == host, "settings: saved host_configured=%d" % host)


def test_invalid_settings_defaults():
    # Valid magic/version but corrupted CRC -> firmware must use defaults.
    bad = blob_bytes(1, 8, 1, crc=0xDEADBEEF)
    emu, dev = boot_combo(settings=bad)
    r = exchange(emu, (0x3F,))
    require(r == [(0x3F, b"\x63\x01")],
            "defaults: invalid CRC ignored, mouse handler 1 (standard)")
    dev.queue_report(2, h.mouse_report(0, 3, 0))
    emu.run_chunks(1, instructions=50000)
    r = exchange(emu, (0x3C,))
    require(r == [(0x3C, b"\x80\x03")],
            "defaults: mouse scale is 1x with invalid settings")
    # Invalid scroll mode with a valid CRC -> defaults (arrows).
    bad2 = blob_bytes(0, 1, 2)
    emu, dev = boot_combo(settings=bad2)
    drain_kbd_events(emu)
    wheel_report(emu, dev, 1)
    require(drain_kbd_events(emu) == [0x3E, 0xBE],
            "defaults: invalid scroll mode falls back to arrow keys")


def test_legacy_v1_settings():
    # M4 version-1 blob: byte 10 was reserved; scroll mode defaults to arrows.
    old = blob_bytes(1, 2, 0, version=1)
    emu, dev = boot_combo(settings=old)
    r = exchange(emu, (0x3F,))
    require(r == [(0x3F, b"\x63\x04")],
            "legacy v1: right-click real mode restored (handler 4)")
    dev.queue_report(2, h.mouse_report(0, 2, 0))
    emu.run_chunks(1, instructions=50000)
    r = exchange(emu, (0x3C,))
    require(r == [(0x3C, b"\x80\x84\x88")],
            "legacy v1: mouse scale 2 restored")
    drain_kbd_events(emu)
    wheel_report(emu, dev, 1)
    require(drain_kbd_events(emu) == [0x3E, 0xBE],
            "legacy v1: scroll mode defaults to arrow keys")


def test_scroll_arrows_default():
    emu, dev = boot_combo()
    drain_kbd_events(emu)

    wheel_report(emu, dev, 1)
    require(drain_kbd_events(emu) == [0x3E, 0xBE],
            "scroll arrows: wheel +1 sends Up press+release")
    wheel_report(emu, dev, -2)
    require(drain_kbd_events(emu) == [0x3D, 0xBD, 0x3D, 0xBD],
            "scroll arrows: wheel -2 sends two Down taps")

    # Report-protocol mouse: wheel field from the HID descriptor reaches app.
    emu, dev = boot_report_mouse()
    drain_kbd_events(emu)
    dev.queue_report(1, bytes([0x07, 0x00, 0, 0, 1]))
    emu.run_chunks(1, instructions=50000)
    require(drain_kbd_events(emu) == [0x3E, 0xBE],
            "scroll arrows: report-protocol mouse wheel decoded")


def test_scroll_wheel_hotkey_and_persist():
    emu, dev = boot_combo()
    drain_kbd_events(emu)

    # Ctrl+Alt+Shift+W toggles arrows -> true wheel and saves.
    press_hotkey(emu, dev, 0x1A)
    ev = drain_kbd_events(emu)
    require(0x0D not in ev and 0x8D not in ev,
            "hotkey W: W key itself was intercepted")
    check_blob(emu, mode=0, scale=1, scroll=1)

    # Without the wheel driver handler, wheel input produces nothing.
    wheel_report(emu, dev, 3)
    require(drain_kbd_events(emu) == [],
            "true wheel: no arrow events in wheel mode")
    r = exchange(emu, (0x3C,))
    require(r == [(0x3C, b"\x80\x00")],
            "true wheel: standard handler still returns 2-byte report")

    # A driver switches the mouse to handler 0x77 and reads 4-byte reports.
    exchange(emu, (0x3B, bytes([0x63, 0x77])))
    r = exchange(emu, (0x3F,))
    require(r == [(0x3F, b"\x63\x77")],
            "true wheel: host selected handler 0x77")
    r = exchange(emu, (0x3D,))
    require(len(r) == 1 and len(r[0][1]) == 8 and
            r[0][1][:4] == b"OWBT" and r[0][1][6] == 1 and r[0][1][7] == 4,
            "true wheel: handler 0x77 reg1 returns 8-byte info")
    wheel_report(emu, dev, 3)
    require(drain_kbd_events(emu) == [],
            "true wheel: wheel still sends no arrow keys")
    r = exchange(emu, (0x3C,))
    require(r == [(0x3C, b"\x80\x80\x88\x03")],
            "true wheel: 4-byte report ends with wheel delta +3")
    wheel_report(emu, dev, -2)
    r = exchange(emu, (0x3C,))
    require(r == [(0x3C, b"\x80\x80\x88\xfe")],
            "true wheel: negative delta is signed byte -2")

    # Power-cycle: saved scroll mode survives and defaults back to handler 1.
    raw, *_ = read_blob(emu)
    emu2, dev2 = boot_combo(settings=raw)
    drain_kbd_events(emu2)
    wheel_report(emu2, dev2, 1)
    require(drain_kbd_events(emu2) == [],
            "persist: wheel mode restored (no arrow keys after reboot)")
    r = exchange(emu2, (0x3F,))
    require(r == [(0x3F, b"\x63\x01")],
            "persist: handler reset to default 1 on reboot")
    exchange(emu2, (0x3B, bytes([0x63, 0x77])))
    wheel_report(emu2, dev2, 2)
    r = exchange(emu2, (0x3C,))
    require(r == [(0x3C, b"\x80\x80\x88\x02")],
            "persist: true-wheel handler still delivers saved mode")

    # Toggle back to arrows and save.
    press_hotkey(emu2, dev2, 0x1A)
    drain_kbd_events(emu2)
    check_blob(emu2, mode=0, scale=1, scroll=0)
    wheel_report(emu2, dev2, 1)
    require(drain_kbd_events(emu2) == [0x3E, 0xBE],
            "hotkey W again: arrow-key scrolling restored")


def test_hotkeys_save_and_persist():
    emu, dev = boot_combo()
    events = drain_kbd_events(emu)
    require(events == [], "hotkey: no pending keyboard events at boot")

    # Ctrl+Alt+Shift+R toggles right-click mode to real button 2 and saves.
    press_hotkey(emu, dev, 0x15)
    ev = drain_kbd_events(emu)
    require(0x0F not in ev and 0x8F not in ev,
            "hotkey R: R key itself was intercepted (no ADB r press/release)")
    check_blob(emu, mode=1, scale=1, scroll=0)
    r = exchange(emu, (0x3F,))
    require(r == [(0x3F, b"\x63\x04")],
            "hotkey R: mouse now presents handler 4 (extended)")
    r = exchange(emu, (0x3D,))
    require(len(r) == 1 and len(r[0][1]) == 8 and
            r[0][1][:4] == b"OWBT",
            "extended mouse: Talk reg1 returns 8-byte info")

    # Ctrl+Alt+Shift+M cycles mouse scale 1->2->4->8->1->2.
    for expected in (2, 4, 8, 1, 2):
        press_hotkey(emu, dev, 0x10)
        ev = drain_kbd_events(emu)
        require(0x2E not in ev and 0xAE not in ev,
                "hotkey M: M key itself was intercepted")
        check_blob(emu, mode=1, scale=expected, scroll=0)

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
    check_blob(emu2, mode=0, scale=2, scroll=0)
    r = exchange(emu2, (0x3F,))
    require(r == [(0x3F, b"\x63\x01")],
            "hotkey R again: mouse back to standard handler 1")


ADB_ASCII = {}
_LETTERS = [0x00, 0x0B, 0x08, 0x02, 0x0E, 0x03, 0x05, 0x04, 0x22,
            0x26, 0x28, 0x25, 0x2E, 0x2D, 0x1F, 0x23, 0x0C, 0x0F,
            0x01, 0x11, 0x20, 0x09, 0x0D, 0x07, 0x10, 0x06]
for _i, _c in enumerate(_LETTERS):
    ADB_ASCII[_c] = chr(ord('a') + _i)
_DIGITS = [0x1D, 0x12, 0x13, 0x14, 0x15, 0x17, 0x16, 0x1A, 0x1C, 0x19]
for _i, _c in enumerate(_DIGITS):
    ADB_ASCII[_c] = chr(ord('0') + _i)
ADB_ASCII.update({0x31: ' ', 0x24: '\n', 0x2F: '.', 0x2B: ',',
                  0x1B: '-', 0x29: ';', 0x18: '='})
_HOTKEY_MODS = {0x36, 0x38, 0x3A, 0xB6, 0xB8, 0xBA}


def collect_events(emu, max_rounds=800):
    events = []
    idle = 0
    for _ in range(max_rounds):
        r = exchange(emu, (0x2C,))
        if r:
            events += emu.mac.take_events()
            idle = 0
        else:
            idle += 1
            if idle >= 5:
                break
    return events


def decode_menu(events):
    chars = []
    last = None
    for e in events:
        if e & 0x80:
            if last != (e & 0x7F):
                raise AssertionError("unpaired release %#x (last %r)" %
                                     (e, last))
            last = None
        else:
            if last is not None:
                raise AssertionError("unpaired press %#x (last %r)" %
                                     (e, last))
            last = e
            if e not in ADB_ASCII:
                raise AssertionError("unexpected ADB keycode %#x" % e)
            chars.append(ADB_ASCII[e])
    if last is not None:
        raise AssertionError("stuck key %#x" % last)
    return "".join(chars)


def open_menu(emu, dev):
    press_hotkey(emu, dev, 0x13)      # Ctrl+Alt+Shift+P
    raw = collect_events(emu)
    ev = [e for e in raw if e not in _HOTKEY_MODS]
    return decode_menu(ev)


def menu_key(emu, dev, usage):
    dev.queue_report(1, h.kbd_report(0, [usage]))
    emu.run_chunks(1, instructions=50000)
    dev.queue_report(1, h.kbd_report(0, []))
    emu.run_chunks(1, instructions=50000)


def expected_menu(mode, scale, scroll):
    rb = "real right button" if mode == 1 else "ctrl left click"
    sw = "true wheel" if scroll == 1 else "arrow keys"
    return ("open-wombat 0.6.0 preferences\n"
            "1 right button is %s\n"
            "2 mouse speed is %dx\n"
            "3 scroll wheel is %s\n"
            "0 restore defaults\n"
            "123 change, return save, esc cancel\n" % (rb, scale, sw))


def test_host_config_protocol():
    emu, dev = boot_combo()
    drain_kbd_events(emu)
    exchange(emu, (0x3B, bytes([0x63, 0x77])))
    r = exchange(emu, (0x3E,))
    require(r == [(0x3E, b"\x10\x01")],
            "host config: Talk reg2 reports protocol 1 defaults")
    # Write real-right, true-wheel, host-configured, 2x via Listen reg2.
    exchange(emu, (0x3A, bytes([0x17, 0x02])))
    r = exchange(emu, (0x3E,))
    require(r == [(0x3E, b"\x17\x02")],
            "host config: Talk reg2 reads back shadow immediately")
    for _ in range(20):
        emu.run_chunks(1, instructions=50000)
    check_blob(emu, mode=1, scale=2, scroll=1, host=1)
    wheel_report(emu, dev, 1)
    r = exchange(emu, (0x3C,))
    require(r == [(0x3C, b"\x80\x80\x88\x01")],
            "host config: true-wheel setting applied live")
    raw, *_ = read_blob(emu)
    emu2, dev2 = boot_combo(settings=raw)
    drain_kbd_events(emu2)
    r = exchange(emu2, (0x3F,))
    require(r == [(0x3F, b"\x63\x04")],
            "host config: saved right-click mode restored on reset")
    exchange(emu2, (0x3B, bytes([0x63, 0x77])))
    r = exchange(emu2, (0x3E,))
    require(r == [(0x3E, b"\x17\x02")],
            "host config: saved config restored after reboot")
    wheel_report(emu2, dev2, 2)
    r = exchange(emu2, (0x3C,))
    require(r == [(0x3C, b"\x80\x80\x88\x02")],
            "host config: saved true-wheel mode works after reboot")


def test_prefs_menu():
    emu, dev = boot_combo()
    drain_kbd_events(emu)

    text = open_menu(emu, dev)
    require(text == expected_menu(0, 1, 0),
            "prefs menu: Ctrl+Alt+Shift+P types current settings")
    require(collect_events(emu) == [],
            "prefs menu: idle after printing")

    # '1' previews real right-click and reprints the menu; not saved yet.
    menu_key(emu, dev, 0x1E)
    text = decode_menu(collect_events(emu))
    require(text == expected_menu(1, 1, 0),
            "prefs menu: 1 switches right button to real right button")
    r = exchange(emu, (0x3F,))
    require(r == [(0x3F, b"\x63\x04")],
            "prefs menu: preview applies extended handler 4 live")
    raw = bytes(emu.uc.mem_read(0x1D03F800, 16))
    require(raw == b"\xff" * 16,
            "prefs menu: preview does not save settings yet")

    # '2' cycles mouse speed; '3' switches to true wheel.
    menu_key(emu, dev, 0x1F)
    text = decode_menu(collect_events(emu))
    require(text == expected_menu(1, 2, 0),
            "prefs menu: 2 cycles mouse speed to 2x")
    menu_key(emu, dev, 0x20)
    text = decode_menu(collect_events(emu))
    require(text == expected_menu(1, 2, 1),
            "prefs menu: 3 switches scroll wheel to true wheel")

    # Escape restores the values from when the menu opened and exits.
    menu_key(emu, dev, 0x29)
    require(collect_events(emu) == [],
            "prefs menu: Escape types nothing and exits")
    r = exchange(emu, (0x3F,))
    require(r == [(0x3F, b"\x63\x01")],
            "prefs menu: Escape restores handler 1")
    raw = bytes(emu.uc.mem_read(0x1D03F800, 16))
    require(raw == b"\xff" * 16,
            "prefs menu: Escape does not save anything")
    # Keyboard works normally after exiting the menu.
    dev.queue_report(1, h.kbd_report(0, [0x04]))     # 'a'
    emu.run_chunks(1, instructions=50000)
    require(drain_kbd_events(emu) == [0x00],
            "prefs menu: Escape returns keyboard to normal typing")
    dev.queue_report(1, h.kbd_report(0, []))
    emu.run_chunks(1, instructions=50000)
    drain_kbd_events(emu)

    # Change all three settings and save with Return.
    text = open_menu(emu, dev)
    require(text == expected_menu(0, 1, 0), "prefs menu: reopened defaults")
    menu_key(emu, dev, 0x1E)   # real right button
    decode_menu(collect_events(emu))
    menu_key(emu, dev, 0x1F)   # 2x
    decode_menu(collect_events(emu))
    menu_key(emu, dev, 0x20)   # true wheel
    decode_menu(collect_events(emu))
    menu_key(emu, dev, 0x28)   # Return save
    require(collect_events(emu) == [],
            "prefs menu: Return types nothing and exits")
    check_blob(emu, mode=1, scale=2, scroll=1)

    # Power-cycle: menu and behavior reflect the saved settings.
    raw, *_ = read_blob(emu)
    emu2, dev2 = boot_combo(settings=raw)
    drain_kbd_events(emu2)
    text = open_menu(emu2, dev2)
    require(text == expected_menu(1, 2, 1),
            "prefs menu: reopened after reboot shows saved settings")
    menu_key(emu2, dev2, 0x1E)   # toggle back to ctrl left
    decode_menu(collect_events(emu2))
    menu_key(emu2, dev2, 0x1F)   # 2x -> 4x
    decode_menu(collect_events(emu2))
    menu_key(emu2, dev2, 0x20)   # true wheel -> arrows
    text = decode_menu(collect_events(emu2))
    require(text == expected_menu(0, 4, 0),
            "prefs menu: changes reprint the updated menu")
    menu_key(emu2, dev2, 0x27)   # 0 restore defaults
    text = decode_menu(collect_events(emu2))
    require(text == expected_menu(0, 1, 0),
            "prefs menu: 0 restores defaults in the preview")
    menu_key(emu2, dev2, 0x28)   # Return save defaults
    collect_events(emu2)
    check_blob(emu2, mode=0, scale=1, scroll=0)


def main():
    test_invalid_settings_defaults()
    test_legacy_v1_settings()
    test_scroll_arrows_default()
    test_scroll_wheel_hotkey_and_persist()
    test_hotkeys_save_and_persist()
    test_host_config_protocol()
    test_prefs_menu()
    print("M4 emulator tests passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
