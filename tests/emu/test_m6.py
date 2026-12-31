#!/usr/bin/env python3
"""M6 emulator tests: USB gamepad decoding and ADB keyboard/mouse mapping."""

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


def drain_kbd_events(emu, max_rounds=12):
    events = []
    for _ in range(max_rounds):
        r = exchange(emu, (0x2C,))
        if not r:
            break
        events += emu.mac.take_events()
    return events


def gp_report(x=128, y=128, z=128, rz=128, rx=0, ry=0, hat=8,
              buttons=0):
    return bytes([0x01, x & 0xFF, y & 0xFF, z & 0xFF, rz & 0xFF,
                  rx & 0xFF, ry & 0xFF, hat & 0x0F,
                  buttons & 0xFF, (buttons >> 8) & 0xFF])


def send_gp(emu, dev, **kw):
    dev.queue_report(1, gp_report(**kw))
    emu.run_chunks(1, instructions=50000)


def boot_gamepad():
    dev = h.make_gamepad_device()
    emu = h.WombatEmu(device=dev)
    ok = emu.run_until(lambda: dev.configured == 1 and dev.proto == 1,
                       max_chunks=80, instructions=100000)
    if not ok:
        raise AssertionError("gamepad did not enumerate")
    return emu, dev


def main():
    emu, dev = boot_gamepad()
    require(dev.proto_ifaces == [0],
            "gamepad: SET_PROTOCOL(report) on interface 0")
    drain_kbd_events(emu)

    # D-pad up/down/left/right -> ARROWS profile by default.
    send_gp(emu, dev, hat=0)
    require(drain_kbd_events(emu) == [0x3E], "gamepad: D-pad up -> Up arrow")
    send_gp(emu, dev, hat=8)
    require(drain_kbd_events(emu) == [0xBE],
            "gamepad: D-pad release -> Up release")
    send_gp(emu, dev, hat=2)
    require(drain_kbd_events(emu) == [0x3C],
            "gamepad: D-pad right -> Right arrow")
    send_gp(emu, dev, hat=8)
    require(drain_kbd_events(emu) == [0xBC],
            "gamepad: Right arrow release")

    # Face buttons: Square=W, Cross=Space, Circle=Shift, Triangle=R.
    for bit, press, release, name in [
            (1, 0x31, 0xB1, "Cross -> Space"),
            (0, 0x0D, 0x8D, "Square -> W"),
            (3, 0x0F, 0x8F, "Triangle -> R"),
            (2, 0x38, 0xB8, "Circle -> Shift")]:
        send_gp(emu, dev, buttons=1 << bit)
        require(drain_kbd_events(emu) == [press],
                "gamepad: " + name)
        send_gp(emu, dev, buttons=0)
        require(drain_kbd_events(emu) == [release],
                "gamepad: " + name + " release")

    # Shift modifier register reflects a gamepad Shift press.
    send_gp(emu, dev, buttons=1 << 2)
    drain_kbd_events(emu)
    r = exchange(emu, (0x2E,))
    require(len(r) == 1 and (r[0][1][0] & 0x04) == 0,
            "gamepad: Circle sets Shift in keyboard reg2")
    send_gp(emu, dev, buttons=0)
    drain_kbd_events(emu)

    # Left stick acts like the D-pad.
    send_gp(emu, dev, y=0)
    require(drain_kbd_events(emu) == [0x3E],
            "gamepad: left stick up -> Up arrow")
    send_gp(emu, dev, y=128)
    require(drain_kbd_events(emu) == [0xBE],
            "gamepad: left stick center -> release")

    # Right stick drives relative mouse movement.
    send_gp(emu, dev, z=255)
    r = exchange(emu, (0x3C,))
    data = r[0][1]
    dx = data[1] & 0x7F
    if dx & 0x40:
        dx -= 0x80
    require(dx > 0 and (data[0] & 0x80),
            "gamepad: right stick right moves mouse +X")
    send_gp(emu, dev, rz=255)
    r = exchange(emu, (0x3C,))
    data = r[0][1]
    dy = data[0] & 0x7F
    if dy & 0x40:
        dy -= 0x80
    require(dy > 0, "gamepad: right stick down moves mouse +Y")
    send_gp(emu, dev, z=128, rz=128)
    r = exchange(emu, (0x3C,))
    require(r == [(0x3C, b"\x80\x00")],
            "gamepad: right stick centered stops moving")

    # L1 is the mouse button.
    send_gp(emu, dev, buttons=1 << 4)
    r = exchange(emu, (0x3C,))
    require((r[0][1][0] & 0x80) == 0,
            "gamepad: L1 presses mouse button")
    send_gp(emu, dev, buttons=0)
    r = exchange(emu, (0x3C,))
    require((r[0][1][0] & 0x80) != 0,
            "gamepad: L1 releases mouse button")

    # R1 = Command, Start = Esc, R2 = Tab.
    for bit, press, release, name in [
            (5, 0x37, 0xB7, "R1 -> Command"),
            (9, 0x35, 0xB5, "Start -> Esc"),
            (7, 0x30, 0xB0, "R2 -> Tab")]:
        send_gp(emu, dev, buttons=1 << bit)
        require(drain_kbd_events(emu) == [press],
                "gamepad: " + name)
        send_gp(emu, dev, buttons=0)
        require(drain_kbd_events(emu) == [release],
                "gamepad: " + name + " release")

    # Select + D-pad right selects WASD; D-pad up then sends W.
    send_gp(emu, dev, hat=2, buttons=1 << 8)
    require(drain_kbd_events(emu) == [],
            "gamepad: Select+D-pad right is a profile shortcut")
    send_gp(emu, dev, hat=8, buttons=0)
    require(drain_kbd_events(emu) == [],
            "gamepad: Select release emits no key")
    send_gp(emu, dev, hat=0)
    require(drain_kbd_events(emu) == [0x0D],
            "gamepad: WASD profile D-pad up -> W")
    send_gp(emu, dev, hat=8)
    require(drain_kbd_events(emu) == [0x8D],
            "gamepad: WASD profile release")

    print("M6 emulator tests passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
