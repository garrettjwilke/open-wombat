#!/usr/bin/env python3
"""Convert the open-wombat ELF into a bootloader-compatible Intel HEX file.

Only allocated PROGBITS sections that load into the application flash window
(physical 0x1D007000-0x1D03F7FF) are emitted; .bss and gaps between sections
are skipped. The ELF is linked in the cached kseg0 window (0x9Dxxxxxx); the
top three address bits are cleared to get the physical flash address used in
the HEX, matching the stock firmware.hex.

Usage:
    elf2hex.py build/open-wombat.elf -o build/firmware.hex
    elf2hex.py --check build/firmware.hex
"""

import argparse
import struct
import sys

APP_START = 0x1D007000
APP_END = 0x1D03F800       # exclusive
RESET_ENTRY = 0x9D007A00

SHT_PROGBITS = 1
SHF_ALLOC = 0x2
PT_LOAD = 1


class Error(Exception):
    pass


def read_elf(path):
    with open(path, "rb") as f:
        data = f.read()

    if data[:4] != b"\x7fELF" or data[4] != 1 or data[5] != 1:
        raise Error(f"{path}: not a 32-bit little-endian ELF")
    (e_type, e_machine, _version, e_entry, e_phoff, e_shoff, _flags,
     _ehsize, e_phentsize, e_phnum, e_shentsize, e_shnum,
     _shstrndx) = struct.unpack_from("<HHIIIIIHHHHHH", data, 16)

    if e_machine != 8:
        raise Error(f"{path}: expected MIPS ELF (e_machine={e_machine})")

    sections = []
    for i in range(e_shnum):
        off = e_shoff + i * e_shentsize
        if e_shentsize < 40:
            raise Error(f"{path}: unexpected section header size")
        (sh_name, sh_type, sh_flags, sh_addr, sh_offset, sh_size,
         _sh_link, _sh_info, _sh_addralign,
         _sh_entsize) = struct.unpack_from("<IIIIIIIIII", data, off)
        sections.append({
            "index": i, "type": sh_type, "flags": sh_flags,
            "addr": sh_addr, "offset": sh_offset, "size": sh_size,
        })

    segments = []
    for i in range(e_phnum):
        off = e_phoff + i * e_phentsize
        p_type, p_offset, p_vaddr, p_paddr, p_filesz, p_memsz, _flags, \
            _align = struct.unpack_from("<IIIIIIII", data, off)
        segments.append({
            "type": p_type, "offset": p_offset, "vaddr": p_vaddr,
            "paddr": p_paddr, "filesz": p_filesz, "memsz": p_memsz,
        })

    return data, e_entry, sections, segments


def collect_sections(elf_path):
    data, e_entry, sections, segments = read_elf(elf_path)

    if e_entry != RESET_ENTRY:
        raise Error(f"{elf_path}: entry point is 0x{e_entry:08X}, "
                    f"expected 0x{RESET_ENTRY:08X}")

    chunks = []
    for sh in sections:
        if sh["type"] != SHT_PROGBITS or not (sh["flags"] & SHF_ALLOC):
            continue
        if sh["size"] == 0:
            continue
        if sh["offset"] + sh["size"] > len(data):
            raise Error(f"{elf_path}: section {sh['index']} runs past end of file")

        seg = None
        for p in segments:
            if p["type"] != PT_LOAD:
                continue
            if p["vaddr"] <= sh["addr"] < p["vaddr"] + p["memsz"]:
                seg = p
                break
        if seg is None:
            raise Error(f"{elf_path}: no PT_LOAD segment covers section "
                        f"at 0x{sh['addr']:08X}")

        delta = sh["addr"] - seg["vaddr"]
        if delta + sh["size"] > seg["filesz"]:
            raise Error(f"{elf_path}: section at 0x{sh['addr']:08X} is not "
                        f"fully present in its load segment")
        lma = seg["paddr"] + delta
        phys = lma & 0x1FFFFFFF
        if phys < APP_START or phys + sh["size"] > APP_END:
            raise Error(f"{elf_path}: section at physical 0x{phys:08X} "
                        f"(size 0x{sh['size']:X}) is outside the application "
                        f"window 0x{APP_START:08X}-0x{APP_END - 1:08X}")
        chunks.append((phys, data[sh["offset"]:sh["offset"] + sh["size"]]))

    if not chunks:
        raise Error(f"{elf_path}: no loadable sections found")

    chunks.sort()
    for (a_addr, a_data), (b_addr, _b_data) in zip(chunks, chunks[1:]):
        if a_addr + len(a_data) > b_addr:
            raise Error(f"{elf_path}: sections overlap at 0x{b_addr:08X}")
    return chunks


def record(addr, rtype, payload):
    body = bytes([len(payload), (addr >> 8) & 0xFF, addr & 0xFF, rtype]) + bytes(payload)
    checksum = (-sum(body)) & 0xFF
    return ":" + (body + bytes([checksum])).hex().upper() + "\r\n"


def build_hex(chunks):
    # Match the stock file's leading zero base record before the 0x1D00 base.
    out = [record(0, 4, b"\x00\x00")]
    upper = 0
    for phys, data in chunks:
        pos = 0
        while pos < len(data):
            addr = phys + pos
            if upper != (addr >> 16):
                upper = addr >> 16
                out.append(record(0, 4, bytes([(upper >> 8) & 0xFF, upper & 0xFF])))
            n = min(16, len(data) - pos, 0x10000 - (addr & 0xFFFF))
            out.append(record(addr, 0, data[pos:pos + n]))
            pos += n
    out.append(record(0, 1, b""))
    return "".join(out)


def parse_hex(text):
    """Validate an Intel HEX file; return {address: byte}."""
    mem = {}
    upper = 0
    seen_eof = False
    for lineno, raw in enumerate(text.splitlines(), 1):
        line = raw.strip()
        if not line:
            continue
        if not line.startswith(":"):
            raise Error(f"line {lineno}: missing ':'")
        try:
            rec = bytes.fromhex(line[1:])
        except ValueError:
            raise Error(f"line {lineno}: invalid hex digits")
        if len(rec) < 5 or rec[0] + 5 != len(rec):
            raise Error(f"line {lineno}: bad record length")
        if sum(rec) & 0xFF:
            raise Error(f"line {lineno}: bad checksum")
        n, addr = rec[0], (rec[1] << 8) | rec[2]
        rtype = rec[3]
        payload = rec[4:4 + n]
        if rtype == 0:
            for i, b in enumerate(payload):
                a = upper + addr + i
                if a in mem:
                    raise Error(f"line {lineno}: duplicate address 0x{a:08X}")
                mem[a] = b
        elif rtype == 1:
            if n != 0:
                raise Error(f"line {lineno}: malformed EOF record")
            seen_eof = True
        elif rtype == 4:
            if n != 2:
                raise Error(f"line {lineno}: malformed extended address record")
            upper = ((payload[0] << 8) | payload[1]) << 16
        else:
            raise Error(f"line {lineno}: unsupported record type {rtype}")
    if not seen_eof:
        raise Error("missing EOF record")
    return mem


def check_hex(path):
    with open(path) as f:
        mem = parse_hex(f.read())
    if not mem:
        raise Error(f"{path}: no data records")
    lo, hi = min(mem), max(mem)
    if lo < APP_START or hi >= APP_END:
        raise Error(f"{path}: data 0x{lo:08X}-0x{hi:08X} is outside the "
                    f"application window 0x{APP_START:08X}-0x{APP_END - 1:08X}")
    print(f"{path}: OK, {len(mem)} bytes, 0x{lo:08X}-0x{hi:08X}")
    return mem


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("input", help="ELF file, or HEX file with --check")
    ap.add_argument("-o", "--output", help="output HEX path")
    ap.add_argument("--check", action="store_true",
                    help="validate an existing HEX file instead of converting")
    args = ap.parse_args(argv)

    try:
        if args.check:
            check_hex(args.input)
            return 0
        if not args.output:
            ap.error("-o/--output is required unless --check is used")
        chunks = collect_sections(args.input)
        text = build_hex(chunks)
        parse_hex(text)              # self-check before writing
        with open(args.output, "w", newline="") as f:
            f.write(text)
        total = sum(len(d) for _, d in chunks)
        lo = min(a for a, _ in chunks)
        hi = max(a + len(d) for a, d in chunks)
        print(f"{args.output}: {len(chunks)} sections, {total} bytes, "
              f"0x{lo:08X}-0x{hi - 1:08X}")
        return 0
    except Error as e:
        print(f"elf2hex: error: {e}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
