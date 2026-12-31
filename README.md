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

Post-verification commits add USB hotplug recovery (root detach/reattach via
`U1IR.DETACHIF`, hub port rescan for unplug/replug, and release events for
keys/buttons held when a device disappears). They are emulator-tested but not
yet flashed on hardware. Rebuild `c3858d0` with `git checkout c3858d0` if you
want the exact hardware-verified M2 binary.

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
