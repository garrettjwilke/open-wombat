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


def profile_record(name, keys):
    nb = name.encode("ascii")[:15]
    nb += bytes(16 - len(nb))
    kb = bytes(keys[:20]) + bytes(max(0, 20 - len(keys)))
    body = nb + kb
    h = 2166136261
    for b in body:
        h = ((h ^ b) * 16777619) & 0xFFFFFFFF
    return body + h.to_bytes(4, "little")


def gp_cmd(emu, cmd, arg=0):
    exchange(emu, (0x3A, bytes([0x20 | cmd, arg & 0xFF])))


def gp_lis(emu, data):
    exchange(emu, (0x3A, bytes(data)))


def gp_talk(emu):
    r = exchange(emu, (0x3E,))
    return r[0][1] if r else b""


def test_custom_profiles():
    emu, dev = boot_gamepad()
    drain_kbd_events(emu)
    exchange(emu, (0x3B, bytes([0x63, 0x77])))
    r = gp_talk(emu)
    require(len(r) == 2 and (r[0] >> 4) == 2,
            "profiles: Talk reg2 reports protocol v2")

    gp_cmd(emu, 3)  # summary
    r = gp_talk(emu)
    require(r == b"\x00\x00", "profiles: fresh device has no custom profiles, active 0")

    # Write a custom profile in 20 two-byte chunks.
    name = "TestPad"
    keys = [0x00, 0x0B, 0x08, 0x02,   # dpad -> A B C D
            0x0E, 0x03, 0x05, 0x04,   # face -> E F G H
            0x11, 0x20, 0x09, 0x0D,   # L1 R1 L2 R2 -> T U V W
            0x07, 0x10, 0x06, 0x12,   # select start L3 R3 -> X Y Z 1
            0xFF, 0xFF, 0xFF, 0xFF]   # right stick stays mouse
    rec = profile_record(name, keys)
    gp_cmd(emu, 0, 0)  # write begin slot 0
    for i in range(0, 40, 2):
        gp_lis(emu, rec[i:i + 2])
    gp_cmd(emu, 3)
    r = gp_talk(emu)
    require(r == b"\x01\x00", "profiles: new custom profile counted, still inactive")

    # Let the deferred flash save finish before reading back.
    for _ in range(200):
        emu.run_chunks(1, instructions=50000)
        if bytes(emu.uc.mem_read(0x1D03FD9C, 4)) != b"\xff\xff\xff\xff":
            break

    # Read it back.
    gp_cmd(emu, 1, 2)  # read profile id 2
    raw = b""
    for _ in range(21):
        raw += gp_talk(emu)
    require(raw[:2] == bytes([0xA5, 40]) and raw[2:] == rec,
            "profiles: readback matches saved record")

    # Activate it and verify summary + gamepad mapping.
    gp_cmd(emu, 2, 2)
    gp_cmd(emu, 3)
    r = gp_talk(emu)
    require(r == b"\x01\x02", "profiles: active profile set to custom id 2")
    send_gp(emu, dev, hat=0)
    require(drain_kbd_events(emu) == [0x00],
            "profiles: custom D-pad up maps to A")
    send_gp(emu, dev, hat=8)
    require(drain_kbd_events(emu) == [0x80],
            "profiles: custom D-pad release releases A")
    send_gp(emu, dev, buttons=(1 << 5))
    require(drain_kbd_events(emu) == [0x20],
            "profiles: custom R1 maps to U")
    send_gp(emu, dev, buttons=0)
    require(drain_kbd_events(emu) == [0xA0],
            "profiles: custom R1 release releases U")

    # Wait for deferred profile-page save (including active id), then reboot.
    for _ in range(240):
        emu.run_chunks(1, instructions=50000)
        if bytes(emu.uc.mem_read(0x1D03FC09, 1)) == b"\x02" and \
           bytes(emu.uc.mem_read(0x1D03FD9C, 4)) != b"\xff\xff\xff\xff":
            break
    page = bytes(emu.uc.mem_read(0x1D03FC00, 416))
    require(page[:4] != b"\xff\xff\xff\xff",
            "profiles: profile page saved to flash")

    dev2 = h.make_gamepad_device()
    emu2 = h.WombatEmu(device=dev2)
    emu2.uc.mem_write(0x1D03FC00, page)
    ok = emu2.run_until(lambda: dev2.configured == 1 and dev2.proto == 1,
                        max_chunks=80, instructions=100000)
    if not ok:
        raise AssertionError("gamepad did not enumerate after reboot")
    drain_kbd_events(emu2)
    exchange(emu2, (0x3B, bytes([0x63, 0x77])))
    gp_cmd(emu2, 3)
    r = gp_talk(emu2)
    require(r == b"\x01\x02",
            "profiles: active custom profile restored after power cycle")
    send_gp(emu2, dev2, hat=2)
    require(drain_kbd_events(emu2) == [0x02],
            "profiles: custom mapping works after power cycle")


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

    # Face buttons: Square=A, Cross=Z, Circle=X, Triangle=S.
    for bit, press, release, name in [
            (1, 0x06, 0x86, "Cross -> Z"),
            (0, 0x00, 0x80, "Square -> A"),
            (3, 0x01, 0x81, "Triangle -> S"),
            (2, 0x07, 0x87, "Circle -> X")]:
        send_gp(emu, dev, buttons=1 << bit)
        require(drain_kbd_events(emu) == [press],
                "gamepad: " + name)
        send_gp(emu, dev, buttons=0)
        require(drain_kbd_events(emu) == [release],
                "gamepad: " + name + " release")

    # Circle is a letter key on the default Arrows profile, not Shift.
    send_gp(emu, dev, buttons=1 << 2)
    drain_kbd_events(emu)
    r = exchange(emu, (0x2E,))
    require(len(r) == 1 and (r[0][1][0] & 0x04) != 0,
            "gamepad: Circle does not set Shift in keyboard reg2")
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

    # L1 = Q, R1 = W, Start = Return, R2 = Tab.
    for bit, press, release, name in [
            (4, 0x0C, 0x8C, "L1 -> Q"),
            (5, 0x0D, 0x8D, "R1 -> W"),
            (9, 0x24, 0xA4, "Start -> Return"),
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

    test_custom_profiles()
    test_builtin_remap()
    test_v3_record_read()
    test_v3_snapshot_and_abort()
    print("M6 emulator tests passed")
    return 0


def crc8(data):
    c = 0
    for b in data:
        c ^= b
        for _ in range(8):
            c = ((c << 1) ^ 0x07) & 0xFF if (c & 0x80) else ((c << 1) & 0xFF)
    return c


def v3_talk_status(emu):
    r = exchange(emu, (0x3E,))
    return r[0][1] if r else b""


def v3_listen(emu, payload):
    exchange(emu, (0x3A, bytes(payload)))


def test_builtin_remap():
    emu, dev = boot_gamepad()
    drain_kbd_events(emu)
    exchange(emu, (0x3B, bytes([0x63, 0x77])))
    v3_listen(emu, b"\x30\x00")

    keys = [0x3E, 0x3D, 0x3B, 0x3C,
            0x0B, 0x06, 0x07, 0x01,
            0x0C, 0x0D, 0xFF, 0x30, 0x35, 0x24, 0xFF, 0xFF,
            0xFF, 0xFF, 0xFF, 0xFF]
    rec = profile_record("Arrows", keys)
    v3_listen(emu, bytes([0x37, 0, 0, 0, 0, 0, 0, 0]))
    for i in range(0, 40, 6):
        chunk = rec[i:i + 6]
        payload = bytes([0x36, 0]) + chunk + bytes(6 - len(chunk))
        v3_listen(emu, payload)

    exchange(emu, (0x00,))
    exchange(emu, (0x3B, bytes([0x63, 0x77])))
    gp_cmd(emu, 1, 0)
    raw = b""
    for _ in range(21):
        raw += gp_talk(emu)
    require(raw[:2] == bytes([0xA5, 40]) and raw[2:] == rec,
            "builtins: remapped Arrows reads back")

    send_gp(emu, dev, buttons=1 << 0)
    require(drain_kbd_events(emu) == [0x0B],
            "builtins: remapped Square maps to B")
    send_gp(emu, dev, buttons=0)
    require(drain_kbd_events(emu) == [0x8B],
            "builtins: remapped Square release releases B")


def test_v3_record_read():
    emu, dev = boot_gamepad()
    drain_kbd_events(emu)
    exchange(emu, (0x3B, bytes([0x63, 0x77])))
    v3_listen(emu, b"\x30\x00")
    v3_listen(emu, bytes([0x38, 0, 0, 0, 0, 0, 0, 0]))
    rec = b""
    seq = 0
    while len(rec) < 40:
        r = exchange(emu, (0x3D,))
        require(r and len(r[0][1]) == 8, "v3: record chunk is 8 bytes")
        chunk = r[0][1]
        require(chunk[0] == seq and crc8(chunk[:7]) == chunk[7],
                "v3: record chunk sequence and crc match")
        rec += chunk[1:7]
        seq += 1
    rec = rec[:40]
    require(rec[:6] == b"Arrows", "v3: command 8 reads the Arrows record")
    require(rec[20] == 0x00 and rec[21] == 0x06,
            "v3: Arrows record keeps the new default face map")


def test_v3_snapshot_and_abort():
    emu, dev = boot_gamepad()
    drain_kbd_events(emu)
    exchange(emu, (0x3B, bytes([0x63, 0x77])))
    r = gp_talk(emu)
    require(len(r) == 2 and (r[0] >> 4) == 2,
            "v3: Talk reg2 still reports protocol v2 before hello")

    # Interrupted v2 write is aborted by clear, so later summary still works.
    gp_cmd(emu, 0, 0)
    gp_lis(emu, b"ZZ")
    gp_lis(emu, b"\x24\x00")
    gp_cmd(emu, 3)
    r = gp_talk(emu)
    require(r == b"\x00\x00",
            "v3: clear aborts a stuck profile write")

    v3_listen(emu, b"\x30\x00")
    st = v3_talk_status(emu)
    require(len(st) == 8 and st[0] == 0x57 and st[1] == 3 and st[2] == 0x0A,
            "v3: hello switches Talk reg2 to 8-byte status")

    v3_listen(emu, bytes([0x32, 0, 0, 0, 0, 0, 0, 0]))
    st = v3_talk_status(emu)
    require(len(st) == 8 and st[0] == 0x57 and (st[3] & 0x08),
            "v3: status stays live while a snapshot is pending")

    snap = b""
    seq = 0
    while len(snap) < 8 + 10 * 40:
        r = exchange(emu, (0x3D,))
        require(r and len(r[0][1]) == 8, "v3: snapshot chunk is 8 bytes")
        chunk = r[0][1]
        require(chunk[0] == seq and crc8(chunk[:7]) == chunk[7],
                "v3: snapshot chunk sequence and crc match")
        snap += chunk[1:7]
        seq += 1
    snap = snap[: 8 + 10 * 40]
    require(snap[0] == 0x57 and snap[8:14] == b"Arrows",
            "v3: snapshot contains settings header and Arrows profile")

    # ADB reset drops v3 and any stuck write; v2 summary works again.
    exchange(emu, (0x00,))
    exchange(emu, (0x3B, bytes([0x63, 0x77])))
    gp_cmd(emu, 0, 0)
    gp_lis(emu, b"QQ")
    exchange(emu, (0x00,))
    exchange(emu, (0x3B, bytes([0x63, 0x77])))
    gp_cmd(emu, 3)
    r = gp_talk(emu)
    require(r == b"\x00\x00",
            "v3: ADB reset recovers from a partial write")

    # Select+D-pad persists the built-in profile choice.
    send_gp(emu, dev, hat=2, buttons=1 << 8)
    drain_kbd_events(emu)
    send_gp(emu, dev, hat=8, buttons=0)
    for _ in range(240):
        emu.run_chunks(1, instructions=50000)
        if bytes(emu.uc.mem_read(0x1D03FC09, 1)) == b"\x01":
            break
    require(bytes(emu.uc.mem_read(0x1D03FC09, 1)) == b"\x01",
            "v3: Select+D-pad saves the active built-in profile")


if __name__ == "__main__":
    sys.exit(main())
