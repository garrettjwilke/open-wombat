"""Unicorn-based emulator harness for the open-wombat firmware (M1).

Loads build/open-wombat.elf (symbols + firmware.hex), models the PIC32 GPIO
and USB OTG host registers/BDT, provides virtual USB boot keyboard/mouse
devices, and stubs the ADB HAL so a virtual ADB Mac can exchange commands and
replies with the firmware's ADB device engine.

Requires unicorn (the workspace .venv has it: ../.venv/bin/python).
"""

import os
import struct
import sys

from unicorn import (
    Uc, UcError, UC_ARCH_MIPS, UC_MODE_MIPS32, UC_MODE_LITTLE_ENDIAN,
    UC_HOOK_CODE, UC_HOOK_MEM_UNMAPPED,
)
from unicorn import mips_const as M

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import elf2hex  # noqa: E402

FLASH_PHYS = 0x1D000000
FLASH_SIZE = 0x40000
RAM_PHYS = 0x0
RAM_SIZE = 0x10000
MMIO_BASE = 0x1F800000
MMIO_SIZE = 0x100000
RET = 0x9D03F000

REG = {n: getattr(M, "UC_MIPS_REG_" + n.upper()) for n in
       "zero at v0 v1 a0 a1 a2 a3 t0 t1 t2 t3 t4 t5 t6 t7 s0 s1 s2 s3 s4 s5 s6 s7 t8 t9 k0 k1 gp sp fp ra pc".split()}

# USB register physical addresses (virtual 0xBF885xxx -> physical 0x1F885xxx)
USB = 0x1F885000
U1OTGIR = USB + 0x040
U1OTGIE = USB + 0x050
U1OTGSTAT = USB + 0x060
U1OTGCON = USB + 0x070
U1PWRC = USB + 0x080
U1IR = USB + 0x200
U1IE = USB + 0x210
U1EIR = USB + 0x220
U1EIE = USB + 0x230
U1STAT = USB + 0x240
U1CON = USB + 0x250
U1ADDR = USB + 0x260
U1BDTP1 = USB + 0x270
U1FRML = USB + 0x280
U1FRMH = USB + 0x290
U1TOK = USB + 0x2A0
U1SOF = USB + 0x2B0
U1BDTP2 = USB + 0x2C0
U1BDTP3 = USB + 0x2D0
U1CNFG1 = USB + 0x2E0
U1EP0 = USB + 0x300

CON_SOFEN = 1 << 0
CON_PPBRST = 1 << 1
CON_HOSTEN = 1 << 3
CON_USBRST = 1 << 4
CON_PKTDIS = 1 << 5

INT_DETACH = 1 << 0
INT_TRN = 1 << 3
INT_SOF = 1 << 2
INT_ATTACH = 1 << 6
INT_STALL = 1 << 7

PWRC_USBPWR = 1 << 0
PWRC_USBBUSY = 1 << 3

BD_BSTALL = 1 << 2
BD_DTS = 1 << 3
BD_DATA01 = 1 << 6
BD_UOWN = 1 << 7
BD_COUNT_SHIFT = 16

PID_DATA0 = 3
PID_DATA1 = 0xB
PID_ACK = 2
PID_NAK = 0xA
PID_STALL = 0xE


def load_elf_symbols(path):
    data = open(path, "rb").read()
    if data[:4] != b"\x7fELF" or data[4] != 1 or data[5] != 1:
        raise ValueError("not a 32-bit little-endian ELF")
    (e_type, e_machine, _ver, e_entry, e_phoff, e_shoff, _flags,
     _ehsize, e_phentsize, e_phnum, e_shentsize, e_shnum,
     e_shstrndx) = struct.unpack_from("<HHIIIIIHHHHHH", data, 16)
    sections = []
    for i in range(e_shnum):
        off = e_shoff + i * e_shentsize
        vals = struct.unpack_from("<IIIIIIIIII", data, off)
        sections.append(vals)
    shstr_off = sections[e_shstrndx][4]

    def cstr(off):
        end = data.index(b"\0", off)
        return data[off:end].decode("latin1")

    syms = {}
    for sh in sections:
        # (sh_name, sh_type, sh_flags, sh_addr, sh_offset, sh_size,
        #  sh_link, sh_info, sh_addralign, sh_entsize)
        if sh[1] != 2:  # SHT_SYMTAB
            continue
        str_off = sections[sh[6]][4]
        for j in range(sh[5] // 16):
            o = sh[4] + j * 16
            st_name, st_value, st_size, st_info, st_other, st_shndx = \
                struct.unpack_from("<IIIBBH", data, o)
            if st_name:
                syms[cstr(str_off + st_name)] = st_value
    return e_entry, syms


class USBDevice:
    """Minimal USB device model with control endpoint and HID reports."""

    def __init__(self, name, device_desc, config_desc, mps0=8):
        self.name = name
        self.device_desc = device_desc
        self.config_desc = config_desc
        self.mps0 = mps0
        self.report_descs = {}
        self.reset()

    def reset(self):
        self.addr = 0
        self.pending_addr = None
        self.configured = 0
        self.ctl_req = None
        self.ctl_resp = b""
        self.ctl_pos = 0
        self.ctl_data = False
        self.ctl_rx = b""
        self.ctl_out_done = False
        self.in_toggle = {}
        self.queue = {}
        self.proto = 0
        self.proto_ifaces = []
        self.idle = 0
        self.idle_ifaces = []
        self.leds = 0

    # ---- control endpoint ----
    def setup(self, rt, rq, val, idx, ln):
        self.ctl_rx = b""
        self.ctl_out_done = False
        if rt == 0x81 and rq == 6 and (val >> 8) == 0x22:
            rep = self.report_descs.get(idx)
            return rep if rep is not None else None
        if rt == 0x80 and rq == 6:
            t, n = val >> 8, val & 0xFF
            if t == 1:
                return self.device_desc
            if t == 2:
                return self.config_desc
            if t == 3:
                if n == 0:
                    return b"\x04\x03\x09\x04"
                return bytes([4 + 2 * n, 3]) + ("x" * n).encode("utf-16le")
            return None
        if rt == 0x00 and rq == 5:      # SET_ADDRESS
            self.pending_addr = val & 0x7F
            return b""
        if rt == 0x00 and rq == 9:      # SET_CONFIGURATION
            self.configured = val
            return b""
        if rt == 0x80 and rq == 8:      # GET_CONFIGURATION
            return bytes([self.configured])
        if rt == 0x21 and rq == 0x0B:   # HID SET_PROTOCOL
            self.proto = val & 0xFF
            self.proto_ifaces.append(idx)
            return b""
        if rt == 0x21 and rq == 0x0A:   # HID SET_IDLE
            self.idle = val >> 8
            self.idle_ifaces.append(idx)
            return b""
        if rt == 0x21 and rq == 0x09:   # HID SET_REPORT (OUT data follows)
            return b""
        if rt == 0xA1 and rq == 1:      # GET_REPORT
            return self.inp(1) or bytes(8)
        return None

    def out(self, rt, rq, val, idx, data):
        if rt == 0x21 and rq == 9 and data:
            self.leds = data[-1]

    # ---- interrupt IN endpoints ----
    def inp(self, ep):
        q = self.queue.get(ep)
        if not q:
            return None
        return q.pop(0)

    def queue_report(self, ep, report):
        self.queue.setdefault(ep, []).append(bytes(report))


class HubDevice(USBDevice):
    """Single-level USB 2.0 hub model with children on ports 1..nports."""

    def __init__(self, children, nports=4):
        dev = bytes.fromhex(
            "1201" "0002" "09" "00" "01" "40"
            "3333" "0672" "0000" "01" "02" "00" "01")
        cfg = bytes.fromhex(
            "0902" "1900" "01" "01" "00" "e0" "32"
            "0904" "0000" "01" "09" "00" "01" "00"
            "0705" "8103" "0100" "0c")
        self.children = dict(children)
        self.nports = nports
        self.ph = 0x32   # bPwrOn2PwrGood = 100 ms
        super().__init__("hub", dev, cfg, mps0=dev[7])

    def reset(self):
        super().reset()
        self.st = [0] * 8
        self.ch = [0] * 8
        for child in self.children.values():
            child.reset()

    def setup(self, rt, rq, val, idx, ln):
        # Hub class requests handled before generic setup.
        if rt == 0xA0 and rq == 6 and (val >> 8) == 0x29:
            return bytes([9, 0x29, self.nports, 0xE9, 0, self.ph, 0x64,
                          0x02, 0xFF])
        if rt == 0xA3 and rq == 0:               # GET_STATUS port idx
            if 1 <= idx <= 8:
                return struct.pack("<HH", self.st[idx], self.ch[idx])
            return b"\0\0\0\0"
        if rt == 0x23 and rq == 3:               # SET_FEATURE port idx
            if 1 <= idx <= 8:
                if val == 8:                     # PORT_POWER
                    self.st[idx] |= 0x100
                    if idx in self.children and not (self.st[idx] & 1):
                        self.st[idx] |= 1
                        self.ch[idx] |= 1
                elif val == 4:                   # PORT_RESET
                    if idx in self.children:
                        self.children[idx].reset()
                        self.st[idx] |= 2
                        self.ch[idx] |= 0x10
            return b""
        if rt == 0x23 and rq == 1:               # CLEAR_FEATURE port idx
            if 1 <= idx <= 8:
                if val >= 16:
                    self.ch[idx] &= ~(1 << (val - 16))
                elif val == 8:
                    self.st[idx] = 0
                elif val == 1:
                    self.st[idx] &= ~2
            return b""
        if rt in (0x20, 0x23) and rq in (1, 3):
            return b""
        return super().setup(rt, rq, val, idx, ln)

    def inp(self, ep):
        m = 0
        for p in range(1, self.nports + 1):
            if self.ch[p]:
                m |= 1 << (p - 1)
        if m == 0:
            return None
        return bytes([m & 0xFF, (m >> 8) & 0xFF])

    def plug(self, port, child):
        self.children[port] = child
        self.st[port] = (self.st[port] | 0x101) & ~0x02
        self.ch[port] |= 0x01

    def unplug(self, port):
        self.children.pop(port, None)
        self.st[port] &= ~0x03
        self.ch[port] |= 0x01

    def active_children(self):
        return [self.children[p] for p in range(1, self.nports + 1)
                if p in self.children and (self.st[p] & 2)]


def make_keyboard_device():
    # 18 bytes: bLength..bNumConfigurations (bMaxPacketSize0 = 8)
    dev = bytes.fromhex(
        "1201" "0002" "00" "00" "00" "08"
        "3412" "0160" "0001" "01" "02" "00" "01")
    cfg = bytes.fromhex(
        "0902" "2200" "01" "01" "00" "a0" "32"
        "0904" "0000" "01" "03" "01" "01" "00"
        "0921" "1101" "00" "01" "22" "3f00"
        "0705" "8103" "0800" "0a")
    return USBDevice("keyboard", dev, cfg)


def make_mouse_device():
    dev = bytes.fromhex(
        "1201" "0002" "00" "00" "00" "08"
        "3412" "0260" "0001" "01" "02" "00" "01")
    cfg = bytes.fromhex(
        "0902" "2200" "01" "01" "00" "a0" "32"
        "0904" "0000" "01" "03" "01" "02" "00"
        "0921" "1101" "00" "01" "22" "3f00"
        "0705" "8103" "0400" "0a")
    return USBDevice("mouse", dev, cfg)


def make_launch_device(variant="midi"):
    """System76 Launch descriptors (generated from QMK's usb_descriptor.c).

    The Launch normally sits behind its built-in USB7206 hub; this model is
    attached directly to test descriptor parsing/interface selection before
    hub support lands in M2.
    """
    import json
    path = os.path.join(ROOT, "tests", "emu", "data",
                        "launch_1_%s.json" % variant)
    d = json.load(open(path))
    dev = bytes.fromhex(d["device"])
    cfg = bytes.fromhex(d["config"])
    u = USBDevice("Launch", dev, cfg, mps0=dev[7])
    for i in range(3):
        k = "report%d" % i
        if k in d:
            u.report_descs[i] = bytes.fromhex(d[k])
    return u


# Report-protocol mouse descriptor: report ID 7, 5 buttons, X/Y/Wheel.
REPORT_MOUSE_DESC = bytes([
    0x05, 0x01, 0x09, 0x02, 0xA1, 0x01,
    0x85, 0x07,
    0x09, 0x01, 0xA1, 0x00,
    0x05, 0x09, 0x19, 0x01, 0x29, 0x05,
    0x15, 0x00, 0x25, 0x01,
    0x95, 0x05, 0x75, 0x01, 0x81, 0x02,
    0x95, 0x01, 0x75, 0x03, 0x81, 0x03,
    0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x09, 0x38,
    0x15, 0x81, 0x25, 0x7F,
    0x75, 0x08, 0x95, 0x03, 0x81, 0x06,
    0xC0, 0xC0,
])


def make_report_mouse_device():
    """Non-boot (report protocol) mouse: subclass 0, protocol 0."""
    dev = bytes.fromhex(
        "1201" "0002" "00" "00" "00" "08"
        "3412" "0360" "0001" "01" "02" "00" "01")
    rl = len(REPORT_MOUSE_DESC)
    cfg = bytearray()
    cfg += bytes([9, 2, 0, 0, 1, 1, 0, 0xA0, 0x32])
    cfg += bytes([9, 4, 0, 0, 1, 3, 0, 0, 0])
    cfg += bytes([9, 0x21, 0x11, 0x01, 0, 1, 0x22, rl & 0xFF, rl >> 8])
    cfg += bytes([7, 5, 0x81, 3, 8, 0, 0x0A])
    cfg[2] = len(cfg) & 0xFF
    cfg[3] = len(cfg) >> 8
    u = USBDevice("report-mouse", dev, bytes(cfg))
    u.report_descs[0] = REPORT_MOUSE_DESC
    return u


# Report-protocol keyboard descriptor: report ID 1, modifiers, 6-key array.
REPORT_KEYBOARD_DESC = bytes([
    0x05, 0x01, 0x09, 0x06, 0xA1, 0x01,
    0x85, 0x01,
    0x05, 0x07, 0x19, 0xE0, 0x29, 0xE7,
    0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02,
    0x95, 0x01, 0x75, 0x08, 0x81, 0x01,
    0x95, 0x05, 0x75, 0x01, 0x05, 0x08, 0x19, 0x01, 0x29, 0x05, 0x91, 0x02,
    0x95, 0x01, 0x75, 0x03, 0x91, 0x01,
    0x95, 0x06, 0x75, 0x08, 0x15, 0x00, 0x25, 0x65,
    0x05, 0x07, 0x19, 0x00, 0x29, 0x65, 0x81, 0x00,
    0xC0,
])


def make_report_keyboard_device():
    """Non-boot (report protocol) keyboard: subclass 0, protocol 0."""
    dev = bytes.fromhex(
        "1201" "0002" "00" "00" "00" "08"
        "3412" "0560" "0001" "01" "02" "00" "01")
    rl = len(REPORT_KEYBOARD_DESC)
    cfg = bytearray()
    cfg += bytes([9, 2, 0, 0, 1, 1, 0, 0xA0, 0x32])
    cfg += bytes([9, 4, 0, 0, 1, 3, 0, 0, 0])
    cfg += bytes([9, 0x21, 0x11, 0x01, 0, 1, 0x22, rl & 0xFF, rl >> 8])
    cfg += bytes([7, 5, 0x81, 3, 64, 0, 0x0A])
    cfg[2] = len(cfg) & 0xFF
    cfg[3] = len(cfg) >> 8
    u = USBDevice("report-keyboard", dev, bytes(cfg))
    u.report_descs[0] = REPORT_KEYBOARD_DESC
    return u


# Report-protocol gamepad matching the DualSense USB layout.
GAMEPAD_DESC = bytes([
    0x05, 0x01, 0x09, 0x05, 0xA1, 0x01,
    0x85, 0x01,
    0x09, 0x30, 0x09, 0x31, 0x09, 0x32, 0x09, 0x35,
    0x09, 0x33, 0x09, 0x34,
    0x15, 0x00, 0x26, 0xFF, 0x00,
    0x75, 0x08, 0x95, 0x06, 0x81, 0x02,
    0x05, 0x01, 0x09, 0x39, 0x15, 0x00, 0x25, 0x07,
    0x75, 0x04, 0x95, 0x01, 0x81, 0x42,
    0x75, 0x04, 0x95, 0x01, 0x81, 0x03,
    0x05, 0x09, 0x19, 0x01, 0x29, 0x0F,
    0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x0F, 0x81, 0x02,
    0x75, 0x01, 0x95, 0x01, 0x81, 0x03,
    0xC0,
])


def make_gamepad_device():
    """Non-boot (report protocol) USB gamepad."""
    dev = bytes.fromhex(
        "1201" "0002" "00" "00" "00" "08"
        "3412" "0660" "0001" "01" "02" "00" "01")
    rl = len(GAMEPAD_DESC)
    cfg = bytearray()
    cfg += bytes([9, 2, 0, 0, 1, 1, 0, 0xA0, 0x32])
    cfg += bytes([9, 4, 0, 0, 1, 3, 0, 0, 0])
    cfg += bytes([9, 0x21, 0x11, 0x01, 0, 1, 0x22, rl & 0xFF, rl >> 8])
    cfg += bytes([7, 5, 0x81, 3, 64, 0, 0x0A])
    cfg[2] = len(cfg) & 0xFF
    cfg[3] = len(cfg) >> 8
    u = USBDevice("gamepad", dev, bytes(cfg))
    u.report_descs[0] = GAMEPAD_DESC
    return u


def make_combo_boot_device():
    """Composite boot keyboard (if0, ep1) + boot mouse (if1, ep2)."""
    dev = bytes.fromhex(
        "1201" "0002" "00" "00" "00" "08"
        "3412" "0460" "0001" "01" "02" "00" "01")
    cfg = bytearray()
    cfg += bytes([9, 2, 0, 0, 2, 1, 0, 0xA0, 0x32])
    cfg += bytes([9, 4, 0, 0, 1, 3, 1, 1, 0])
    cfg += bytes([9, 0x21, 0x11, 0x01, 0, 1, 0x22, 0x3F, 0])
    cfg += bytes([7, 5, 0x81, 3, 8, 0, 0x0A])
    cfg += bytes([9, 4, 1, 0, 1, 3, 1, 2, 0])
    cfg += bytes([9, 0x21, 0x11, 0x01, 0, 1, 0x22, 0x3F, 0])
    cfg += bytes([7, 5, 0x82, 3, 4, 0, 0x0A])
    cfg[2] = len(cfg) & 0xFF
    cfg[3] = len(cfg) >> 8
    return USBDevice("combo", dev, bytes(cfg))


class VirtualMac:
    """Virtual ADB host: queues commands and records replies."""

    def __init__(self):
        self.cmds = []
        self.cur = None
        self.replies = []
        self.events = []

    def send(self, cmd, data=b""):
        self.cmds.append((cmd, data))

    def command(self):
        if not self.cmds:
            self.cur = None
            return None
        self.cur = self.cmds.pop(0)
        return self.cur[0]

    def data(self, n):
        if self.cur is None:
            return bytes(n)
        d = self.cur[1]
        return (d + bytes(n))[:n]

    def reply(self, data):
        if self.cur is None:
            return
        cmd = self.cur[0]
        self.replies.append((cmd, bytes(data)))
        if (cmd >> 4) == 2 and (cmd & 3) == 0:   # keyboard Talk reg 0
            for b in data:
                if b != 0xFF:
                    self.events.append(b)

    def take_events(self):
        e, self.events = self.events, []
        return e


class WombatEmu:
    def __init__(self, elf_path=None, hex_path=None, device=None, root=None):
        elf_path = elf_path or os.path.join(ROOT, "build", "open-wombat.elf")
        hex_path = hex_path or os.path.join(ROOT, "build", "firmware.hex")
        self.entry, self.syms = load_elf_symbols(elf_path)
        self.hexmem = elf2hex.parse_hex(open(hex_path).read())

        self.uc = Uc(UC_ARCH_MIPS, UC_MODE_MIPS32 | UC_MODE_LITTLE_ENDIAN)
        self.uc.mem_map(FLASH_PHYS, FLASH_SIZE)
        self.uc.mem_map(RAM_PHYS, RAM_SIZE)
        self.uc.mmio_map(MMIO_BASE, MMIO_SIZE, self._rd, None, self._wr, None)
        for addr, b in self.hexmem.items():
            self.uc.mem_write(addr & 0x1FFFFFFF, bytes([b]))
        # Erased flash state for the 2 KB settings area.
        self.uc.mem_write(0x1D03F800, b"\xff" * 0x800)
        # Minimal NVM/flash-controller model (word program + 1 KB page erase,
        # restricted to the settings area).
        self.nvm = {0x400: 0, 0x410: 0, 0x420: 0, 0x430: 0}
        self.nvm_key_stage = 0

        # Neutralize CP0 instructions and ehb in the emulated flash copy.
        for off in range(0, FLASH_SIZE, 4):
            a = FLASH_PHYS + off
            w = struct.unpack("<I", self.uc.mem_read(a, 4))[0]
            if (w >> 26) == 0x10 or w == 0x000000C0:
                self.uc.mem_write(a, b"\0\0\0\0")

        # MMIO state
        self.usb = {}
        self.ir = 0
        self.otgir = 0
        self.ostat = 0
        self.stat = 0
        self.prev_con = 0
        self.rx_pp = 0
        self.tx_pp = 0
        self.gpio = {}
        self.log = []
        self.root = root if root is not None else device
        self.mac = VirtualMac()
        self.pc = self.entry
        self.dead = None

        # Stub firmware functions
        self.stub("delay_us", self._noop)
        self.stub("time_us", self._time_us)
        self.stub("adb_hal_init", self._noop)
        self.stub("adb_hal_recv_command", self._adb_recv_cmd)
        self.stub("adb_hal_recv_data", self._adb_recv_data)
        self.stub("adb_hal_send_data", self._adb_send_data)

        self.usb[U1OTGCON] = 0
        self.usb[U1PWRC] = 0
        self.usb[U1OTGSTAT] = 0x09  # VBUSVD | SESVD
        self.t = 0

        self.uc.hook_add(UC_HOOK_MEM_UNMAPPED, self._unmapped)

    # ---- stubs ----
    def stub(self, name, fn):
        if name not in self.syms:
            return
        addr = self.syms[name]

        def cb(uc, a, size, user):
            v = fn()
            uc.reg_write(REG["v0"], v & 0xFFFFFFFF if v is not None else 0)
            uc.reg_write(REG["pc"], uc.reg_read(REG["ra"]))

        self.uc.hook_add(UC_HOOK_CODE, cb, begin=addr, end=addr)
        self.uc.ctl_flush_tb()

    def _noop(self):
        return 0

    def _time_us(self):
        self.t += 100
        return self.t

    def _rb(self, a, n):
        return bytes(self.uc.mem_read(a & 0x1FFFFFFF, n))

    def _wb(self, a, data):
        self.uc.mem_write(a & 0x1FFFFFFF, bytes(data))

    def _adb_recv_cmd(self):
        cmd = self.mac.command()
        if cmd is None:
            return 0
        ptr = self.uc.reg_read(REG["a0"])
        self._wb(ptr, bytes([cmd]))
        return 1

    def _adb_recv_data(self):
        ptr = self.uc.reg_read(REG["a0"])
        n = self.uc.reg_read(REG["a1"])
        data = self.mac.data(n)
        self._wb(ptr, data)
        return len(data)

    def _adb_send_data(self):
        ptr = self.uc.reg_read(REG["a0"])
        n = self.uc.reg_read(REG["a1"])
        data = self._rb(ptr, n)
        self.mac.reply(data)
        return 0

    # ---- MMIO ----
    def _nvm_write(self, off, v):
        if off == 0x00:                     # NVMCON
            self.nvm[0x400] = v & 0xFFFFFFFF
        elif off == 0x04:                   # NVMCONCLR
            self.nvm[0x400] &= ~v
        elif off == 0x08:                   # NVMCONSET
            nv = self.nvm[0x400] | v
            if (v & 0x8000) and (nv & 0x4000) and self.nvm_key_stage == 2:
                op = nv & 0xF
                addr = self.nvm[0x420] & 0x1FFFFFFF
                err = 0
                if op == 0x4:               # page erase (settings page only)
                    if 0x1D03F800 <= addr < 0x1D03FC00 and (addr & 0x3FF) == 0:
                        self.uc.mem_write(addr, b"\xff" * 1024)
                    else:
                        err = 1
                elif op == 0x1:             # word program (settings area only)
                    if 0x1D03F800 <= addr < 0x1D040000 and (addr & 3) == 0:
                        cur = struct.unpack("<I", self.uc.mem_read(addr, 4))[0]
                        self.uc.mem_write(addr, struct.pack("<I", cur & self.nvm[0x430]))
                    else:
                        err = 1
                nv &= ~0x8000
                if err:
                    nv |= 0x2000
                self.nvm[0x400] = nv
                self.nvm_key_stage = 0
            else:
                self.nvm[0x400] = nv & ~0x8000
        elif off == 0x10:                   # NVMKEY
            if v == 0xAA996655:
                self.nvm_key_stage = 1
            elif v == 0x556699AA and self.nvm_key_stage == 1:
                self.nvm_key_stage = 2
            else:
                self.nvm_key_stage = 0
        elif off == 0x20:                   # NVMADDR
            self.nvm[0x420] = v & 0xFFFFFFFF
        elif off == 0x30:                   # NVMDATA
            self.nvm[0x430] = v & 0xFFFFFFFF

    def _rd(self, uc, off, size, user):
        a = MMIO_BASE + off
        mask = (1 << (8 * size)) - 1
        if 0x1F80F400 <= a < 0x1F80F440:
            key = a - 0x1F80F000
            if key == 0x400:
                return self.nvm[0x400] & mask
            return self.nvm.get(key, 0) & mask
        if USB <= a < USB + 0x1000:
            if a == U1IR:
                return self.ir & ((1 << (8 * size)) - 1)
            if a == U1OTGIR:
                return self.otgir & ((1 << (8 * size)) - 1)
            if a == U1OTGSTAT:
                return self.ostat & ((1 << (8 * size)) - 1)
            if a == U1STAT:
                return self.stat & ((1 << (8 * size)) - 1)
            if a == U1PWRC:
                v = self.usb.get(a, 0) & ~PWRC_USBBUSY
                return v & ((1 << (8 * size)) - 1)
            if a == U1CON:
                v = self.usb.get(a, 0)
                return v & ((1 << (8 * size)) - 1)
            base = a & ~0xF
            return self.usb.get(base, 0) & ((1 << (8 * size)) - 1)
        if 0x1F886000 <= a < 0x1F886200:
            base = a & ~0xF
            default = 0xFFFF if (base & 0xFF) == 0x10 else 0
            return self.gpio.get(base, default) & ((1 << (8 * size)) - 1)
        return 0

    def _wr(self, uc, off, size, v, user):
        a = MMIO_BASE + off
        if 0x1F80F400 <= a < 0x1F80F440:
            self._nvm_write(a - 0x1F80F400, v & 0xFFFFFFFF)
            return
        if 0x1F886000 <= a < 0x1F886200:
            base = a & ~0xF
            alias = (a >> 2) & 3
            cur = self.gpio.get(base, 0xFFFF if (base & 0xFF) == 0x10 else 0)
            if alias == 0:
                cur = v
            elif alias == 1:
                cur &= ~v
            elif alias == 2:
                cur |= v
            else:
                cur ^= v
            self.gpio[base] = cur & 0xFFFFFFFF
            return
        if not (USB <= a < USB + 0x1000):
            return
        if a == U1IR:
            self.ir &= ~v
            return
        if a == U1OTGIR:
            self.otgir &= ~v
            return
        if a == U1TOK:
            self.usb[U1TOK] = v
            self._token(v)
            return
        if a == U1CON:
            old = self.prev_con
            self.usb[U1CON] = v
            self.prev_con = v
            if (v & CON_PPBRST):
                self.rx_pp = 0
                self.tx_pp = 0
            if (v & CON_USBRST) and not (old & CON_USBRST):
                if self.root:
                    self.root.reset()
            if (v & CON_HOSTEN) and not (old & CON_HOSTEN):
                self.ir |= INT_ATTACH
            return
        if a == U1PWRC:
            self.usb[U1PWRC] = v & ~PWRC_USBBUSY
            return
        base = a & ~0xF
        self.usb[base] = v & 0xFFFFFFFF

    def _unmapped(self, uc, access, address, size, value, user):
        self.dead = f"unmapped access {access} at {address:#x} pc={uc.reg_read(REG['pc']):#x}"
        return False

    # ---- USB tokens ----
    def _devices(self):
        if self.root is None:
            return []
        if isinstance(self.root, HubDevice):
            return [self.root] + self.root.active_children()
        return [self.root]

    def _find_device(self, addr):
        for d in self._devices():
            if d.addr == addr:
                return d
        return None

    def _bdt_base(self):
        p1 = self.usb.get(U1BDTP1, 0) & 0xFE
        p2 = self.usb.get(U1BDTP2, 0) & 0xFF
        p3 = self.usb.get(U1BDTP3, 0) & 0xFF
        return (p3 << 24) | (p2 << 16) | (p1 << 8)

    def _finish_token(self, index, status_word):
        bdt = self._bdt_base()
        bd = bdt + index * 8
        self._wb(bd, struct.pack("<I", status_word & 0xFFFFFFFF))
        self.stat = (index << 2) & 0xFF
        self.ir |= INT_TRN
        if ((status_word >> 2) & 0xF) == PID_STALL:
            self.ir |= INT_STALL
        if index & 2:
            self.tx_pp ^= 1
        else:
            self.rx_pp ^= 1

    def _token(self, tok):
        pid = (tok >> 4) & 0xF
        ep = tok & 0xF
        addr = self.usb.get(U1ADDR, 0) & 0x7F
        bdt = self._bdt_base()
        tx = pid != 0x9
        index = (2 if tx else 0) + (self.tx_pp if tx else self.rx_pp)
        bd = bdt + index * 8
        raw = self._rb(bd, 8)
        status_word, buf_addr = struct.unpack("<II", raw)
        count = (status_word >> BD_COUNT_SHIFT) & 0x3FF
        data1 = 1 if (status_word & BD_DATA01) else 0
        uown = bool(status_word & BD_UOWN)
        buf_addr &= 0x1FFFFFFF
        d = self._find_device(addr)
        no_device = (d is None)

        def finish(pid_result, new_count=None, stall=False):
            bc = count if new_count is None else new_count
            w = (bc << 16) | ((pid_result & 0xF) << 2)
            if stall:
                w |= (1 << 2)
            self._finish_token(index, w)

        if not uown:
            finish(0xF)
            return
        if no_device:
            finish(0xF, 0)
            return

        if pid == 0xD and ep == 0:          # SETUP
            setup = self._rb(buf_addr, 8)
            rt, rq, val, idx, ln = struct.unpack("<BBHHH", setup)
            resp = d.setup(rt, rq, val, idx, ln)
            d.ctl_req = (rt, rq, val, idx, ln)
            if resp is None:
                d.ctl_data = False
                finish(PID_STALL, 0, stall=True)
                return
            d.ctl_resp = resp[:ln] if ln else b""
            d.ctl_pos = 0
            d.ctl_data = ln > 0
            d.ctl_rx = b""
            finish(PID_ACK, 8)
            return

        if pid == 0x9:                       # IN
            if ep == 0:
                rt, rq, val, idx, ln = d.ctl_req
                if d.ctl_data and (rt & 0x80):
                    mps = d.mps0
                    remain = d.ctl_resp[d.ctl_pos:]
                    chunk = remain[:min(count, mps)]
                    self._wb(buf_addr, chunk)
                    d.ctl_pos += len(chunk)
                    if len(chunk) < mps or d.ctl_pos >= len(d.ctl_resp):
                        d.ctl_data = False
                    finish(PID_DATA1 if data1 else PID_DATA0, len(chunk))
                else:
                    # status stage ZLP
                    if d.pending_addr is not None:
                        d.addr, d.pending_addr = d.pending_addr, None
                    finish(PID_DATA1, 0)
                return
            # interrupt IN
            toggles = d.in_toggle.setdefault(ep, 0)
            if toggles != data1:
                finish(PID_NAK)
                return
            r = d.inp(ep)
            if r is None:
                finish(PID_NAK)
                return
            chunk = r[:count]
            self._wb(buf_addr, chunk)
            d.in_toggle[ep] = 1 - toggles
            finish(PID_DATA1 if toggles else PID_DATA0, len(chunk))
            return

        if pid == 0x1:                       # OUT
            if ep == 0:
                rt, rq, val, idx, ln = d.ctl_req
                if d.ctl_data and not (rt & 0x80):
                    data = self._rb(buf_addr, count)
                    d.ctl_rx += data
                    if len(d.ctl_rx) >= ln:
                        d.ctl_data = False
                        d.out(rt, rq, val, idx, d.ctl_rx)
                finish(PID_ACK, count)
                return
            data = self._rb(buf_addr, count)
            d.out_ep = getattr(d, "out_ep", None)
            finish(PID_ACK, count)
            return

        finish(PID_ACK, count)

    # ---- simulated root-port hotplug ----
    def detach_root(self):
        self.root = None
        self.ir |= INT_DETACH

    def attach_root(self, root):
        self.root = root
        self.ir |= INT_ATTACH

    # ---- execution ----
    def run(self, instructions=100000):
        if self.dead:
            raise RuntimeError(self.dead)
        try:
            self.uc.emu_start(self.pc, 0, count=instructions)
        except UcError as e:
            raise RuntimeError(f"{e} at pc={self.uc.reg_read(REG['pc']):#x}") from e
        self.pc = self.uc.reg_read(REG["pc"])

    def run_chunks(self, n, instructions=100000):
        for _ in range(n):
            self.run(instructions)

    def run_until(self, pred, max_chunks=200, instructions=100000):
        for _ in range(max_chunks):
            if pred():
                return True
            self.run(instructions)
        return pred()


# ---- USB boot report helpers ----
def kbd_report(mods=0, keys=()):
    r = [mods, 0] + [0] * 6
    for i, k in enumerate(keys[:6]):
        r[2 + i] = k
    return bytes(r)


def mouse_report(buttons, dx, dy, wheel=None):
    b = bytes([buttons & 0xFF, dx & 0xFF, dy & 0xFF])
    if wheel is None:
        return b
    return b + bytes([wheel & 0xFF])


def setup_keyboard():
    dev = make_keyboard_device()
    emu = WombatEmu(device=dev)
    emu.run_chunks(30)
    return emu, dev


def setup_mouse():
    dev = make_mouse_device()
    emu = WombatEmu(device=dev)
    emu.run_chunks(30)
    return emu, dev
