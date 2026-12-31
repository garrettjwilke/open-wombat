#!/usr/bin/env python3
"""Parse every HID report descriptor in the USB HID device report corpus.

Usage: test_hid_corpus.py build/hid_probe
Checks that the firmware parser handles all descriptors safely and classifies
their application collections correctly (keyboard/mouse/gamepad/other).
"""

import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
CORPUS = os.path.join(REPO, "tests", "usb-hid-device-report-corpus")

KBD = 0x01
MOUSE = 0x02
GAMEPAD = 0x04


def extract_descriptors(text):
    lines = text.splitlines()
    out = []
    i = 0
    while i < len(lines):
        m = re.match(r'^=+ Interface (\d+) report descriptor \((\d+) bytes\) =+$',
                     lines[i].strip())
        if not m:
            i += 1
            continue
        iface = int(m.group(1))
        n = int(m.group(2))
        i += 1
        while i < len(lines) and lines[i].strip() != "Hex:":
            i += 1
        i += 1
        data = bytearray()
        while i < len(lines):
            line = lines[i].strip()
            if not line:
                break
            try:
                data += bytes.fromhex(line)
            except ValueError:
                break
            i += 1
        out.append((iface, bytes(data[:n])))
    return out


def expected_kinds(desc):
    """Independent minimal scan of application collection usages."""
    kinds = 0
    page = 0
    usages = []
    umin = umax = None
    stack = []
    gstack = []
    pos = 0
    while pos < len(desc):
        prefix = desc[pos]
        pos += 1
        if prefix == 0xFE:
            if pos + 2 > len(desc):
                break
            dsize = desc[pos]
            pos += 2 + dsize
            continue
        bsize = prefix & 3
        if bsize == 3:
            bsize = 4
        btype = (prefix >> 2) & 3
        btag = prefix >> 4
        if pos + bsize > len(desc):
            break
        raw = int.from_bytes(desc[pos:pos + bsize], "little")
        pos += bsize
        if btype == 0:
            if btag == 10 and (raw & 0xFF) == 1:
                full = None
                if usages:
                    full = usages[0]
                elif umin is not None:
                    full = umin
                if full is not None:
                    upage = (full >> 16) & 0xFFFF
                    usage = full & 0xFFFF
                    if upage == 0x01:
                        if usage == 0x06:
                            kinds |= KBD
                        elif usage == 0x02:
                            kinds |= MOUSE
                        elif usage in (0x04, 0x05):
                            kinds |= GAMEPAD
            usages = []
            umin = umax = None
        elif btype == 1:
            if btag == 0:
                page = raw
            elif btag == 5:
                gstack.append(page)
            elif btag == 6:
                if gstack:
                    page = gstack.pop()
        elif btype == 2:
            if btag == 0:
                if raw > 0xFFFF:
                    usages.append(raw)
                else:
                    usages.append(((page & 0xFFFF) << 16) | raw)
            elif btag == 1:
                umin = raw if raw > 0xFFFF else (((page & 0xFFFF) << 16) | raw)
            elif btag == 2:
                umax = raw if raw > 0xFFFF else (((page & 0xFFFF) << 16) | raw)
    return kinds


def main():
    if len(sys.argv) < 2:
        print("usage: test_hid_corpus.py <path-to-hid_probe>", file=sys.stderr)
        return 2
    probe = sys.argv[1]
    if not os.path.isdir(CORPUS):
        print("corpus submodule missing: run git submodule update --init",
              file=sys.stderr)
        return 2

    records = []
    for root, dirs, files in os.walk(CORPUS):
        if ".git" in root.split(os.sep):
            continue
        for name in sorted(files):
            if not name.endswith(".txt"):
                continue
            path = os.path.join(root, name)
            rel = os.path.relpath(path, CORPUS)
            with open(path, encoding="utf-8", errors="replace") as f:
                text = f.read()
            for iface, desc in extract_descriptors(text):
                records.append((rel, iface, desc))

    if not records:
        print("no descriptors found in corpus", file=sys.stderr)
        return 2

    inp = "\n".join(" ".join("%02x" % b for b in desc)
                    for _, _, desc in records) + "\n"
    out = subprocess.run([probe], input=inp.encode(),
                         stdout=subprocess.PIPE, check=True).stdout.decode()
    lines = out.splitlines()
    assert len(lines) == len(records), (len(lines), len(records))

    stats = {}
    errors = []
    for (rel, iface, desc), line in zip(records, lines):
        vals = [int(x) for x in line.split()]
        ok, valid, kind, kinds, report_id, buttons, axis_mask = vals
        exp = expected_kinds(desc)
        if kinds != exp:
            errors.append("%s iface %d: kinds=%#x expected=%#x" %
                          (rel, iface, kinds, exp))
        if kind == 2 and valid and not (axis_mask & 0x03 == 0x03):
            errors.append("%s iface %d: mouse without X/Y marked valid" %
                          (rel, iface))
        if bool(ok) != bool(valid):
            errors.append("%s iface %d: ok/valid mismatch" % (rel, iface))
        stats[(rel.split(os.sep)[0], kinds)] = \
            stats.get((rel.split(os.sep)[0], kinds), 0) + 1
        if rel.startswith("other-devices" + os.sep) and \
                "Sony DualSense (USB)" in rel:
            if kind != 3 or not valid:
                errors.append("DualSense not classified as a valid gamepad")
            if not (axis_mask & 0x3F):
                errors.append("DualSense missing X/Y/Z/Rx/Ry/Rz axes")
            if not (axis_mask & (1 << 7)):
                errors.append("DualSense missing hat switch")
            if buttons < 15:
                errors.append("DualSense missing buttons (got %d)" % buttons)

    if errors:
        for e in errors[:40]:
            print("FAIL:", e, file=sys.stderr)
        print("%d corpus classification failures" % len(errors),
              file=sys.stderr)
        return 1
    print("HID corpus tests passed (%d descriptors, %d files)" %
          (len(records), len({r[0] for r in records})))
    return 0


if __name__ == "__main__":
    sys.exit(main())
