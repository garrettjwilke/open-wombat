# open-wombat — implementation plan

A clean-room, MIT-licensed replacement firmware for the BMOW ADB-USB Wombat.

**Scope for v1:** USB-to-ADB only — a USB keyboard (System76 Launch, through its
built-in hub) and a USB mouse behave like ADB devices on a classic Mac.

**Repository rule:** everything we create — source, build scripts, tests, docs,
tools — lives inside `open-wombat/`. The parent directory (`tools/`, `work/`,
`working/`, `not-working/`, `qmk_firmware/`, stock zips) is read-only reference
material and an external test oracle. Nothing in it is modified.

---

## 1. Target hardware (confirmed)

| Item | Detail |
|---|---|
| MCU (U1) | **PIC32MX270F256B**, 28-pin — MIPS32 M4K, MIPS32r2, little-endian, no FPU, 50 MHz max, USB 2.0 full-speed OTG |
| Flash | 256 KB program flash; 3 KB boot flash at `0xBFC00000`; config words at `0xBFC00BF0` |
| RAM | 64 KB at `0xA0000000`–`0xA000FFFF` |
| Board | `ADB-USB wombat`; crystal X1; D1 ON, D2 A, D3 B LEDs; SW1 button; CON1 USB-A host; CON2 USB mini; CON3 USB; J1/J5 `INPUT: USB / USB+PWR / ADB` jumper; ICSP header; headers J2/J3/J6; U2 (8-pin, unknown) |

### Flash and vector layout

| Region | Address | Notes |
|---|---|---|
| Bootloader | `0x1D000000`–`0x1D006FFF` | Stock, never written by us |
| App image | `0x1D007000`–`0x1D03F7FF` | 231,424 bytes available |
| Saved settings | `0x1D03F800`–`0x1D03FFFF` | 2 KB; stock preferences live here |
| General exception vector | `0x9D007180` | EBase = `0x9D007000` |
| Interrupt vectors | `0x9D007200`+ | 0x20 spacing; only used ones are populated |
| App entry / startup | `0x9D007A00` | Stock reset code lives here |
| Stock 3.27 code end | `0x1D02A69C` | ~86 KB free |
| Stock stack / GP | `0xA0003FF0` / `0xA0007FF0` | We may use all 64 KB of RAM |

The bootloader's jump target and any image validation are assumed to be
"entry at `0x9D007A00`"; M0 verifies this on hardware.

### Clock

Stock startup only *reads* `OSCCON` (`0xBF80F000`); the bootloader/config sets
up the PLL. Our `crt0` will inherit that clock rather than program the PLL.
If we later need our own PLL setup, read the X1 marking (not legible in the
board photo) and match the stock config. Timing constants get calibrated
against USB SOF (1 ms) or the known instruction rate.

### Pin map (to finish in M0)

Extract from stock init code and confirm by probing:
- D2/D3 LED pins (and D1 ON if controllable)
- SW1 button input
- ADB data pin (bit-banged; stock reads/writes ports A and B)
- USB VBUS / ID / power-enable pins
- What U2 is and whether it must be driven

---

## 2. Decisions

- **License:** MIT for all original code.
- **Clean room:** no decompiled code, no Microchip USB stack, no vendor binary
  in the repo. `work/3.27.c`, `work/diff.txt`, and the stock HEX are references
  for observed behavior and emulator comparison only.
- **Toolchain:** Homebrew clang (LLVM 23, already installed) targeting
  `mipsel-unknown-elf`, plus `ld.lld` (`brew install lld`) and
  `llvm-objcopy`. No MPLAB X or XC32 build dependency.
- **Runtime:** freestanding C, own startup, own headers, own `memcpy`/`memset`,
  compiler-rt builtins if clang emits any. No newlib.
- **Flashing:** stock bootloader — `firmware.hex` at the root of a FAT32/MBR USB
  drive on CON1 with the power-key button held at power-up. Rollback is always
  stock 3.19 (`working/usb-wombat-firmware-0.3.19.zip`) or any stock release.
  ICSP is the fallback if the bootloader path is unusable.
- **Saved settings:** our own schema with magic/version/CRC in the settings
  page; if it doesn't validate, use defaults and leave stock data alone until
  the user saves something.
- **Software USB library:** none; we write the PIC32MX USB OTG host driver and
  the ADB device engine ourselves from the datasheet.

### Build flags

```
--target=mipsel-unknown-elf -march=mips32r2 -mabi=32 -msoft-float
-mno-abicalls -fno-pic -G0 -ffreestanding -nostdlib -Os
```

Linker script (`ld/wombat.ld`):
- VMA `0x9D007000`, LMA `0x1D007000`, hard end `0x9D03F800`.
- `.vectors` pinned at `0x9D007180` (general exception) and `0x9D007200`+
  (interrupts) — emitted only for vectors we use.
- `.reset` pinned at `0x9D007A00`.
- `.text`, `.rodata`, `.data`, `.bss` after that; stack top chosen inside
  `0xA0000000`–`0xA000FFFF`.

HEX output: Intel HEX with type 04/00/01 records in the same style as the stock
file (16-byte data records, physical addresses `0x1D00xxxx`, no start-address
record, no config words, no bootloader). A build-time check rejects any record
outside `0x1D007000`–`0x1D03F7FF`.

---

## 3. Repository layout

```
open-wombat/
  PLAN.md
  README.md                 build, flash, and rollback instructions
  LICENSE                   MIT
  Makefile
  .gitignore                build/, *.elf, *.map, *.hex
  ld/wombat.ld
  src/
    startup.S               vectors, cache/CP0 setup, .data/.bss init, main
    libc.c                  memcpy, memset, strlen, ...
    pic32/regs.h            SFR definitions we use (from datasheets)
    pic32/gpio.c/.h
    pic32/clock.c/.h        read OSCCON, timing/delay calibration
    pic32/timer.c/.h
    pic32/intc.c/.h
    pic32/flash.c/.h        settings page erase/write
    pic32/usb_otg.c/.h      host controller driver (channels, FIFO, IRQ)
    usb/usb_host.c/.h       enumeration, device table, transfers
    usb/hub.c/.h            hub class, port power/reset, split handling
    usb/hid.c/.h            HID class, boot + report protocol
    usb/report.c/.h         HID report descriptor parser
    adb/adb_device.c/.h     bit-banged ADB device engine
    app/main.c
    app/usb_to_adb.c/.h     device state machines, report routing
    app/keymap.c/.h         USB HID → ADB keycode translation
    app/mouse.c/.h          mouse movement/scaling
    app/settings.c/.h
  tests/
    unit/                   host-compiled tests: report parser, keymap, ADB framing
    emu/                    harness that boots our ELF/HEX on the existing Unicorn model
  docs/
    hardware.md             pin map, clock, connector/jumper notes
    usb-otg.md              driver design notes
    adb.md                  ADB timing and command handling
```

Emulator reuse: the existing `../tools/sysemu.py`, `../tools/fw.py`, and
`../descriptors/` stay outside the repo as an external oracle. Anything we
adapt for our own tests goes in `tests/emu/` with a note of its origin.

---

## 4. Architecture

- **Startup:** `startup.S` sets `gp`/`sp`, loads `EBase`, sets up caches/CP0,
  copies `.data`, clears `.bss`, calls `main`. Reset stub at `0x9D007A00`;
  vector stubs jump into C handlers.
- **Interrupts:** USB OTG interrupt is the main asynchronous source; it moves
  bytes between hardware channels and software queues and wakes the main loop.
  A timer provides timekeeping and timeouts. ADB bit-banging is done with
  interrupts disabled around each bit/byte critical section, as the stock
  firmware does, because the USB ISR is too slow for 100 µs ADB timing.
- **USB OTG host driver:** owns the channel/FIFO registers, control transfers
  (SETUP/IN/OUT), interrupt IN channels, port reset/enable, and VBUS. A
  transfer state machine per channel avoids blocking the main loop.
- **USB host core:** hub enumeration, port reset, device descriptors, address
  assignment, configuration; hub class port status/change handling; rejects
  or skips non-keyboard/mouse interfaces. Explicit support for composite
  keyboard devices (like the Launch: hub → boot keyboard on interface 0 plus
  other interfaces).
- **HID:** boot keyboard and boot mouse first. Report-protocol parser handles
  descriptor collections, report IDs, bit-packed fields, and input mapping for
  common mice/keyboards. Device classification stays in one place so extra
  device types can be added later.
- **ADB device engine:** models an ADB keyboard and mouse behind one ADB
  address; responds to Talk/Listen/Reset, advertises handlers, serves keyboard
  and mouse registers, handles LEDs, and drives ADB timing from GPIO.
- **Application:** routes USB key/mouse events into ADB register state; handles
  key translation (USB usage → ADB keycode, modifier and Caps Lock behavior),
  mouse deltas/scaling, activity LEDs, attach/detach, and a simple version/hotkey
  command set. Preferences and the full stock-style menu come in M4.

---

## 5. Milestones

### M0 — Toolchain and boot skeleton  **(DONE — verified on hardware)**

Result: the bootloader accepted our HEX, the app ran from `0x9D007A00`,
`.data` init and GPIO worked, and LEDs A/B alternated. Rollback to stock
firmware was confirmed. The stack was moved into the lower 32 KB and the BDT
reserved above it.

Deliverables:
- `open-wombat/` repo with `LICENSE`, `README.md`, `.gitignore`, `Makefile`,
  `ld/wombat.ld`, `src/startup.S`, minimal `regs.h`, `libc.c`, `tools/hex.py`
  or `llvm-objcopy` rule.
- `make` produces `build/open-wombat.elf`, `.map`, and `firmware.hex`, with a
  checker that every HEX record is inside the app region and no config or
  bootloader bytes are present.
- Pin/clock notes in `docs/hardware.md`.

Acceptance:
- HEX flashes through the stock bootloader on the real Wombat.
- D2/D3 LED blinks (or a recognizable debug pattern is emitted).
- Reflashing stock 3.19 works afterward.
- Build is reproducible from a clean checkout on this Mac.

Open items resolved in M0:
- Bootloader jump target and whether the HEX needs any particular records.
- LED/button/ADB/VBUS pin map (extract from stock init, verify on hardware).
- Crystal frequency if needed (inherited clock first).
- Role of U2 and whether it matters.

### M1 — Cores in the emulator  **(DONE — emulator tests pass; hardware pending M2)**

Result: polled USB OTG host driver, boot HID enumeration, ADB device engine
(keyboard address 2, mouse address 3), keymap, and emulator harness are in
`src/` and `tests/emu/`; `make emu-test` passes for keyboard, mouse, and the
Launch MIDI composite descriptor set attached directly. The real ADB bit-bang
HAL is still a stub (`src/pic32/adb_hal.c`) and hub support is M2.

Deliverables:
- ADB device engine (ADB reset/talk/listen, keyboard + mouse registers, LED).
- PIC32 USB OTG host driver: port reset, control transfers, interrupt IN.
- USB host core: at least one directly attached boot keyboard and boot mouse.
- Host unit tests for HID report parsing, key translation, ADB framing.
- Emulator harness boots our firmware at `0x9D007A00` (`tests/emu/`).

Acceptance:
- Our firmware enumerates the emulated keyboard/mouse and delivers keystrokes
  and mouse movement to the simulated ADB Mac.
- Emulator log matches stock behavior for the basic cases covered by tests.
- No hardware required for the test suite; `make test` passes.

### M2 — Launch keyboard on hardware  **(DONE — verified on hardware, build `c3858d0`)**

Result: real RA1 bit-bang ADB HAL (attention/bit decode, Talk reply timing,
Listen data, SRQ), one-level USB hub class support (power/reset/scan,
port-change interrupt endpoint, periodic rescan, hotplug/replug, address
allocation), hub emulator model, and `tests/emu/test_m2.py` (Launch MIDI +
mouse behind a hub, hotplug, replug). On hardware, the Launch keyboard through
its built-in hub and a Razer DeathAdder Elite on the Launch hub both work
keyboard + mouse on an ADB Mac; LED A steady, LED B activity. Key bring-up
fixes: stock RAM/stack/BDT placement, corrected LED mapping (RB7=A, RA0=B),
stock USB enable ordering, periodic hub rescan. Build `c3858d0` is tagged
`m2-hardware-verified`. HEAD adds an emulator-tested hub rescan hardening
(`97423d3`) not yet flashed.

Deliverables:
- Hub class support (Launch's built-in hub): port power, reset, enumerate
  downstream devices, handle connect/disconnect and port changes.
- Composite device handling: skip non-keyboard interfaces (e.g. MIDI, raw HID,
  shared media HID) and select the keyboard interface in boot protocol, matching
  what stock and QMK descriptors do.
- Key translation, modifier handling, Caps Lock LED, hotplug/replug recovery.

Acceptance:
- Launch types on a real ADB Mac through the Wombat in USB-to-ADB mode.
- Unplug/replug of the Launch recovers without power cycling the Wombat.
- Caps Lock state and LED stay consistent.
- No regressions in the emulator test suite.

### M3 — Mouse  **(implemented + emulator-tested; hardware flash pending)**

Result so far: HID report descriptor parser/decoder (`src/usb/hid_report.c`)
with host unit tests; non-boot HID interfaces probed for report-protocol mice;
combo keyboard+mouse devices; multiple keyboards and multiple mice with
per-device hold counts and combined ADB state; release-on-detach; mouse scaling
hook (default 1x); M2 hotplug recovery verified on hardware (`3dcbab1`, tag
`m2-hotplug-verified`). M3 emulator tests cover all of the above. Also added two right-click modes (default Ctrl+left click
synthesis; real ADB extended-mouse button 2 with handler ID 4) selectable via
`app_set_right_click_mode`, with the default in `src/app/settings.h`.
Remaining: hardware flash + stability testing of the right-click build, and
M4 preferences to choose the mode / mouse scale and map wheel/extra buttons.

Deliverables:
- Boot mouse + HID report parser; wheel button/middle click if present.
- Combined keyboard+mouse devices and multiple devices of the same type.
- Mouse scaling/acceleration controls (start with a sensible default and
  keyboard/menu-adjustable later).

Acceptance:
- Real mouse works alongside the Launch on an ADB Mac.
- Unit tests cover boot and report-protocol mouse descriptors.
- Emulator suite covers mouse movement, buttons, and combo devices.

### M4 — Preferences, hotkeys, and user extensions  **(implemented + emulator-tested; hardware flash pending)**

Result so far: `src/app/settings.c` stores a 16-byte blob (magic `OWB4`,
version, size, right-click mode, mouse scale, CRC32) in the first 1 KB page of
the stock preferences area (`0x1D03F800`), with page erase + word program via
`src/pic32/flash.c` (stock NVM unlock sequence), readback verification, and
defaults on invalid/erased data. Hotkeys Ctrl+Alt+Shift+R (toggle right-click
mode) and +M (cycle mouse scale 1/2/4/8x) are intercepted (no ADB key event),
set the new behavior immediately, and save to flash from the main loop.
Emulator NVM model + `tests/emu/test_m4.py` cover corrupt/erased defaults,
CRC, hotkey interception, save, scale/report behavior, and power-cycle
persistence. Hardware validation of the flash erase/write and hotkeys is next.

Preferences menu follow-up: Ctrl+Alt+Shift+P opens a stock-style typed menu
(`src/app/prefs_menu.c`) that prints all current settings through synthetic
ADB keyboard events once the hotkey modifiers are released. It shows right
button mode, mouse speed, and scroll wheel mode; keys 1/2/3 preview changes
(0 previews defaults), each change reprints the menu, Return saves to flash,
and Escape restores the pre-menu values and exits. Non-modifier keyboard
input is intercepted while the menu is active; the menu uses unshifted,
lowercase characters queued as atomic press+release pairs so it cannot stick
keys or need synthetic Shift state. Text is paced one character at a time:
wait for the press+release pair to be consumed and 50 ms between characters,
because classic Mac OS drops keyboard events when text is injected at full
ADB autopoll speed (observed on hardware as garbling after ~60 chars).
Emulator tests cover the printed text, live preview, CRC/save/no-save on
Escape, reprint after change, defaults, and power-cycle persistence.

Wheel follow-up: wheel input from report-protocol and 4-byte boot mice now
feeds two scroll modes. Default `APP_SCROLL_ARROWS` converts ticks into
atomic synthetic ADB Up/Down arrow pairs with queue-safe pending refill (no
lost ticks, no stuck keys). `APP_SCROLL_WHEEL` delivers true wheel deltas via
a documented clean-room ADB extension: private handler 0x77, 4-byte reg 0
(extended 3 bytes + signed wheel byte), 8-byte reg 1 info (`OWBT`, 200 dpi,
mouse class, 4 buttons); a Mac driver must select handler 0x77. Handler 4 now
implements the 8-byte `Talk reg1` extended-mouse info Apple's ADB Manager
checks. Ctrl+Alt+Shift+W toggles scroll mode; settings blob version 2 adds
`scroll_mode` at byte 10 and still accepts version 1 blobs. Host unit tests
and `tests/emu/test_m4.py` cover both modes, hotkey interception, persistence,
legacy v1 loading, and report-mouse wheel decoding.

Deliverables:
- Own settings page in the settings region (`0x1D03F800`), with
  magic/version/CRC, defaults on invalid data, and a save path that is safe to
  interrupt.
- Version/hotkey command interface (in the spirit of the current stock
  Ctrl+Alt+Shift commands) and the preferences menu items we actually need.
- Structure that makes adding new behaviors (custom key mappings, text strings,
  modes) a matter of adding C code rather than patches.

Acceptance:
- Settings survive power cycles; stock firmware ignores or overwrites them
  cleanly.
- Hotkeys and menu work on a real Mac.
- Every feature has emulator or unit coverage.

### Later (explicitly out of v1 scope)

- USB device mode + ADB host (ADB-to-USB).
- Game controllers (USB and ADB), XInput/DirectInput profiles.
- Full parity with every stock preferences-menu option.
- Hardware revision support beyond the PIC32MX270F256B board in hand.

---

## 6. Risks and mitigations

| Risk | Mitigation |
|---|---|
| Bootloader entry/validation differs from assumptions | M0 test build; rollback via stock HEX; ICSP fallback |
| Pin map/clock unknown without schematic | Extract from stock init + probe in M0; inherit bootloader clock |
| USB OTG host driver is the largest piece | Write from datasheet; validate incrementally in emulator; small, testable transfer state machine |
| Hub + composite devices (the Launch case) are the hard part | Emulator already models hub and Launch descriptors; test there before hardware |
| ADB timing and interrupt interference | Critical sections with interrupts off, as stock does; measure on hardware with scope/logic probe if needed |
| Bricking risk | Only app flash is written; bootloader untouched; stock reflash always available |
| License contamination | Clean-room rule; no vendor/decompiled code or binaries in the repo; document behavior instead |

---

## 7. Working rules

- All new files live under `open-wombat/`. Do not edit files in the parent
  directories.
- Commit only source, scripts, docs, and tests; keep build outputs out of git
  via `.gitignore`.
- Every milestone ends with a flashable HEX and a short note in the README or
  `docs/` on what was verified on hardware.
- The stock patched builds in `../out/` remain the daily-driver fallback until
  M2 passes on hardware.

---

## 8. M0 checklist (next action)

1. `git init` in `open-wombat/`, add `.gitignore`, MIT `LICENSE`, `README.md`.
2. Add `Makefile`, `ld/wombat.ld`, `src/startup.S`, `src/libc.c`, minimal
   `src/pic32/regs.h`, LED GPIO code, and a tiny `main` that blinks D2/D3.
3. Add the HEX writer + app-region record validator.
4. Build `firmware.hex`; verify the ELF/HEX layout with `llvm-objdump` and the
   existing `../tools/fw.py` loader.
5. Flash on the Wombat with the stock bootloader; confirm LED blink; reflash
   stock 3.19 to confirm rollback.
6. While hardware testing is pending, add the emulator harness and start the
   ADB device engine.
