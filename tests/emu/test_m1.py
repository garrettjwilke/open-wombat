#!/usr/bin/env python3
"""M1 emulator tests for open-wombat.

Boots our actual firmware in Unicorn with a virtual USB boot keyboard or
mouse attached, lets the firmware enumerate it, then drives a virtual ADB
Mac and checks the keyboard events / mouse register replies.
"""

import sys

import harness as h


def require(cond, what):
    if not cond:
        raise AssertionError(what)
    print("ok  -", what)


def boot(device):
    emu = h.WombatEmu(device=device)
    ok = emu.run_until(lambda: device.configured == 1 and device.proto == 0,
                       max_chunks=80, instructions=100000)
    require(ok, "firmware enumerates %s and sets boot protocol" % device.name)
    require(emu.mac.cmds == [], "no unexpected ADB state")
    # LED A (RB7) is driven low when the host layer is ready.
    require((emu.gpio.get(0x1F886130, 0) & 0x80) == 0,
            "LED A on when USB host is ready")
    return emu


def exchange(emu, *cmds):
    """Queue ADB commands, run the firmware, return list of (cmd, reply)."""
    emu.mac.replies.clear()
    emu.mac.cmds.clear()
    for cmd in cmds:
        emu.mac.send(*cmd)
    emu.run_chunks(1, instructions=100000)
    return list(emu.mac.replies)


def test_keyboard():
    dev = h.make_keyboard_device()
    emu = boot(dev)
    mac = emu.mac

    # Default handler ID (2) and address 2 in register 3.
    r = exchange(emu, (0x2F,))
    require(r == [(0x2F, b"\x62\x02")], "keyboard Talk reg3 returns address 2, handler 2")

    # Host sets handler ID 3 (the test rig does this on real hardware too).
    r = exchange(emu, (0x2B, bytes([0x62, 3])), (0x2F,))
    require(r == [(0x2F, b"\x62\x03")], "Listen reg3 sets keyboard handler ID")

    # Host sets the LED register; Talk reg2 reflects it.
    r = exchange(emu, (0x2A, bytes([0xFF, 0xFD])), (0x2E,))
    require(len(r) == 1 and r[0][0] == 0x2E and r[0][1][1] == 0xFD,
            "keyboard reg2 reports modifiers and LEDs")

    # Press 'a' (USB usage 0x04 -> ADB keycode 0x00).
    dev.queue_report(1, h.kbd_report(0, [0x04]))
    emu.run_chunks(1, instructions=100000)
    r = exchange(emu, (0x2C,))
    require(r == [(0x2C, b"\x00\xff")], "USB key press reaches ADB Talk reg0")
    require(mac.take_events() == [0x00], "ADB event is keycode 0x00 press")

    # Polling again with no new events gets no reply.
    r = exchange(emu, (0x2C,))
    require(r == [], "no ADB reply when no key events are pending")

    # Release 'a' -> 0x80.
    dev.queue_report(1, h.kbd_report(0, []))
    emu.run_chunks(1, instructions=100000)
    r = exchange(emu, (0x2C,))
    require(r == [(0x2C, b"\x80\xff")], "USB key release reaches ADB")
    require(mac.take_events() == [0x80], "ADB event is keycode 0x00 release")

    # Shift modifier press becomes a modifier key event and reg2 state.
    dev.queue_report(1, h.kbd_report(0x02, []))
    emu.run_chunks(1, instructions=100000)
    r = exchange(emu, (0x2C,), (0x2E,))
    require(r[0] == (0x2C, b"\x38\xff"), "Shift press sends ADB keycode 0x38")
    require(r[1][0] == 0x2E and (r[1][1][0] & 0x04) == 0,
            "keyboard reg2 clears the Shift bit while held")
    mac.take_events()

    dev.queue_report(1, h.kbd_report(0x00, []))
    emu.run_chunks(1, instructions=100000)
    r = exchange(emu, (0x2C,), (0x2E,))
    require(r[0] == (0x2C, b"\xb8\xff"), "Shift release sends 0x80|0x38")
    require(r[1][0] == 0x2E and (r[1][1][0] & 0x04) != 0,
            "keyboard reg2 restores the Shift bit on release")
    mac.take_events()


def test_mouse():
    dev = h.make_mouse_device()
    emu = boot(dev)

    r = exchange(emu, (0x3F,))
    require(r == [(0x3F, b"\x63\x01")], "mouse Talk reg3 returns address 3, handler 1")

    # Move right 10, up 5 (USB y = -5), button released: byte0=0xFB byte1=0x0A.
    dev.queue_report(1, h.mouse_report(0, 10, -5))
    emu.run_chunks(1, instructions=100000)
    r = exchange(emu, (0x3C,), (0x3C,))
    require(r[0] == (0x3C, b"\xfb\x0a"), "mouse movement reaches ADB reg0")
    require(r[1] == (0x3C, b"\x80\x00"), "mouse deltas clear after one Talk")

    # Accumulate two reports before the host polls.
    dev.queue_report(1, h.mouse_report(0, 2, 3))
    dev.queue_report(1, h.mouse_report(0, 4, -1))
    emu.run_chunks(2, instructions=100000)
    r = exchange(emu, (0x3C,))
    require(r == [(0x3C, b"\x82\x06")], "mouse movement accumulates between polls")

    # Left button down (bit15=0) and up (bit15=1).
    dev.queue_report(1, h.mouse_report(1, 0, 0))
    emu.run_chunks(1, instructions=100000)
    r = exchange(emu, (0x3C,))
    require(r == [(0x3C, b"\x00\x00")], "mouse button press clears the button bit")

    dev.queue_report(1, h.mouse_report(0, 0, 0))
    emu.run_chunks(1, instructions=100000)
    r = exchange(emu, (0x3C,))
    require(r == [(0x3C, b"\x80\x00")], "mouse button release sets the button bit")


def test_launch_direct_keyboard():
    """Full Launch descriptor set (hub not modelled yet), interface selection."""
    dev = h.make_launch_device("midi")
    emu = boot(dev)
    require(dev.proto_ifaces == [0],
            "Launch MIDI composite: only keyboard interface 0 gets SET_PROTOCOL")
    require(dev.idle_ifaces == [0],
            "Launch MIDI composite: only keyboard interface 0 gets SET_IDLE")

    dev.queue_report(1, h.kbd_report(0, [0x19]))    # 'v'
    emu.run_chunks(1, instructions=100000)
    r = exchange(emu, (0x2C,))
    require(r == [(0x2C, b"\x09\xff")], "Launch 'v' becomes ADB keycode 0x09")

    dev.queue_report(1, h.kbd_report(0, []))
    emu.run_chunks(1, instructions=100000)
    r = exchange(emu, (0x2C,))
    require(r == [(0x2C, b"\x89\xff")], "Launch release becomes 0x89")


def main():
    test_keyboard()
    test_mouse()
    test_launch_direct_keyboard()
    print("M1 emulator tests passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
