# open-wombat

Clean-room, MIT-licensed replacement firmware for the BMOW ADB-USB Wombat
(PIC32MX270F256B).

The goal is a maintainable source tree that builds a `firmware.hex` for the
stock Wombat bootloader, without hex patches. Current scope is USB-to-ADB:
a USB keyboard (System76 Launch through its built-in hub) and a USB mouse
acting as ADB devices on a classic Mac. See [PLAN.md](PLAN.md) for the full
roadmap and design notes.

## Status

**M0 verified on hardware** (commit `9369d1d`): the stock bootloader accepts
our build, the app starts, runs `.data` init/GPIO code, and alternates LEDs A
and B. Rollback to stock firmware works.

**M1/M2 are working in the emulator**: the firmware enumerates direct HID
devices and devices behind a one-level USB hub (Launch MIDI/stock composite
descriptors + mouse), polls HID reports, handles hub hotplug/replug, and
exchanges ADB commands with a virtual ADB Mac through its ADB device engine.
`make test` runs the host ADB/SRQ unit test plus the M1 and M2 emulator suites.

**M2 verified on hardware (build `c3858d0`, 2026-12-30):** with the Launch
plugged into CON1 and a Razer DeathAdder Elite mouse plugged into the Launch's
built-in hub, both the Launch keyboard and the mouse work on an ADB Mac. LED A
is steady on, LED B pulses on activity, and the real RA1 ADB transport and hub
code work. `c3858d0` is tagged `m2-hardware-verified`.

**USB hotplug verified on hardware (build `3dcbab1`, tagged
`m2-hotplug-verified`):** unplugging/replugging the Launch's USB cable from the
Wombat recovers automatically (A fast-blinks while retrying, then returns to
steady), and unplugging/replugging the mouse on the Launch's built-in hub also
recovers. Removing a device emits ADB release events for held keys/buttons.

**M3 implemented and emulator-tested (not yet flashed):**
- HID report-protocol mouse support: non-boot HID interfaces are fetched and
  parsed via `src/usb/hid_report.c` (X/Y/Wheel/buttons, report IDs, bitfields);
  boot keyboard/mouse still use boot protocol.
- Multiple keyboards and multiple mice together: per-HID-device held state
  with combined ADB key/button state and hold counts, plus release on detach.
- Composite keyboard+mouse devices.
- Mouse scaling hook (`app_set_mouse_scale`, default 1x).
- `make test` runs host HID-parser/ADB unit tests and M1/M2/M3 emulator suites.

M3 was sanity-checked on hardware once (keyboard, mouse, and hotplug with the
Launch + DeathAdder Elite). The right-click-mode addition is newer and pending
a hardware flash: default mode makes the USB right button emit ADB Ctrl +
left click (classic Mac contextual click); `APP_RIGHT_CLICK_REAL` instead uses
ADB Extended Mouse handler ID 4 with a real button 2. `src/app/settings.h`
sets the default (Ctrl+left click) until M4 preferences exist.

**M4 implemented and emulator-tested** (the first M4 build with saved
preferences and R/M hotkeys was flashed by the user and worked; this wheel
follow-up build is pending hardware flash):
- Saved preferences in the stock preferences page (`0x1D03F800`, 1 KB page
  erase + word program) with magic `OWB4`, version 2, size and CRC32; invalid
  or erased data falls back to defaults. `settings_save()` verifies readback.
  Version 1 blobs from the first M4 build still load (scroll mode defaults to
  arrows).
- Mouse wheel support with two scroll modes:
  - **Arrow keys** (default): USB wheel ticks become synthetic ADB Up/Down
    arrow taps (atomic press+release pairs, queue-safe refill). Works on a
    classic Mac with no driver.
  - **True wheel** (open-wombat handler 0x77): wheel deltas are carried in a
    clean-room 4-byte Register-0 extension (3 extended-mouse bytes + signed
    wheel byte). A Mac-side driver selects handler 0x77 via `Listen reg3`
    (`0x63, 0x77`) and reads 4-byte reports; `Talk reg1` returns an 8-byte
    `OWBT` info block. Without such a driver this mode sends no arrow keys
    (no scrolling), by design. Handler 4 (extended mouse) now also returns
    the 8-byte `Talk reg1` info required by Apple's ADB Manager.
- Hotkeys (hold **Ctrl+Alt+Shift** and press):
  - **R** — toggle right-click mode: Ctrl+left click (default) ↔ real ADB
    extended-mouse button 2 (handler ID 4).
  - **M** — cycle mouse scale: 1x → 2x → 4x → 8x → 1x.
  - **W** — toggle scroll mode: arrow-key simulation (default) ↔ true wheel
    (handler 0x77 extension).
  - **P** — open the typed preferences menu (see below).
  The command key is intercepted (not sent to the Mac); the chord modifiers
  are still visible as held modifiers. R/M/W changes are saved to flash
  immediately and survive power cycles.
- **Typed preferences menu** (Ctrl+Alt+Shift+P, like stock Wombat): open a
  text editor (SimpleText/TeachText, or an empty document) first, then press
  the chord. Once the chord modifiers are released the Wombat types out:
  ```
  open-wombat 0.6.0 preferences
  1 right button is ctrl left click
  2 mouse speed is 1x
  3 scroll wheel is arrow keys
  0 restore defaults
  123 change, return save, esc cancel
  ```
  While the menu is active, normal keyboard input is intercepted (not sent to
  the Mac). Press **1** to toggle right button (Ctrl+left ↔ real right
  button), **2** to cycle mouse speed (1/2/4/8x), **3** to toggle scroll wheel
  (arrow keys ↔ true wheel). Each change previews live and reprints the menu.
  **Return** saves to flash and exits; **Escape** restores the values from
  when the menu opened and exits; **0** previews defaults. Text is typed
  lowercase with unshifted ADB keys, one character at a time (~50 ms apart,
  waiting for each press+release to be delivered before the next); classic
  Mac OS drops events if text is sent at full ADB speed. Wait for the full
  menu to finish typing before pressing a menu key.
- Defaults: Ctrl+left right click, mouse scale 1x, arrow-key scroll.
- Note: saving settings erases the first page of the stock preferences
  region. Rolling back to stock firmware may reset stock preferences.

The hardware-verified M2 binary remains available with
`git checkout m2-hotplug-verified` (or `m2-hardware-verified` for the earlier
non-hotplug build). M3 right-click ordering is hardware-verified at
`3b83b7e`; the first M4 build (`f8e40c0`, saved preferences + R/M hotkeys)
was reported working on hardware, with the wheel follow-up pending flash.

## Build

Requirements on macOS:

- Homebrew LLVM (`brew install llvm`) — the Xcode clang does not include the
  MIPS backend
- LLD (`brew install lld`) — keg-only, the Makefile finds it automatically
- Python 3

```sh
make            # build/open-wombat.elf and build/firmware.hex
make check      # re-validate the generated HEX file
make unit-test  # host-compiled ADB/SRQ checks
make emu-test   # emulator tests (needs unicorn, e.g. ../.venv/bin/python)
make test       # check + unit-test + emu-test
make dis        # disassemble the ELF
make clean
```

The build uses clang targeting `mipsel-unknown-elf` with a custom linker
script (`ld/wombat.ld`) and a small Python ELF-to-Intel-HEX converter
(`tools/elf2hex.py`). No MPLAB X, XC32, vendor USB library, or newlib is
needed.

## Flash

1. Copy `build/firmware.hex` to the root of a FAT32 (MBR) USB flash drive,
   keeping the name `firmware.hex`.
2. Disconnect all power from the Wombat and plug the drive into CON1 without
   a hub.
3. Pick a power source: ADB cable from a running Mac to CON3 with the jumper
   on `USB`, or a USB Mini-B cable from a charger to CON2 with the jumper on
   `USB+PWR`.
4. Hold the Wombat power key button while connecting power. Release it when
   the A and B LEDs blink rapidly.
5. Wait about 10 seconds, until A and B blink slowly together.
6. Disconnect power, remove the drive, and restore the jumper.

Expected result for the M2 build after flashing: LED A turns on steady once
the USB host layer is ready (within a second or two), LED B pulses on
keyboard/mouse activity, and typing/moving the mouse should reach the Mac over
ADB. If LED A never turns on, the USB host side failed; if A is on but typing
does nothing, the ADB side is not getting through. In either case reflash a
stock firmware below and report what the LEDs did.

## Rollback

Unzip a stock firmware zip (for example
`../working/usb-wombat-firmware-0.3.19.zip`) and flash its `firmware.hex` the
same way. The stock bootloader is never modified by these builds.

## Layout

- `src/startup.S` — exception vector, CP0 setup, `.data`/`.bss` init
- `src/pic32/` — registers, GPIO, time, USB OTG host driver, ADB HAL stub
- `src/usb/` — USB host core: enumeration and HID boot polling
- `src/adb/` — ADB device protocol engine
- `src/app/` — main loop, USB→ADB keymap/report glue
- `src/libc.c` — freestanding helpers
- `ld/wombat.ld` — application memory layout (lower 32 KB RAM, BDT reserved)
- `tools/elf2hex.py` — ELF to bootloader-compatible Intel HEX
- `docs/hardware.md`, `docs/adb.md`, `docs/usb-otg.md` — design notes
- `tests/emu/` — Unicorn emulator harness and M1 tests
