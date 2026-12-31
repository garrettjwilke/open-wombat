# open-wombat

Clean-room, MIT-licensed replacement firmware for the BMOW ADB-USB Wombat
(PIC32MX270F256B).

The goal is a maintainable source tree that builds a `firmware.hex` for the
stock Wombat bootloader, without hex patches. Current scope is USB-to-ADB:
a USB keyboard (System76 Launch through its built-in hub) and a USB mouse
acting as ADB devices on a classic Mac. See [PLAN.md](PLAN.md) for the full
roadmap and design notes.

## Status

M0: **verified on hardware.** The firmware initializes the board pins like
the stock startup code and alternates the A and B LEDs (D2 and D3) at a
consistent pace; D1 (ON) is unaffected. The build is 864 bytes and links for
the stock bootloader's application window (`0x1D007000`-`0x1D03F7FF`).
Rollback to stock firmware works. This is a boot/toolchain smoke test only:
USB, ADB, keyboard, and mouse are not implemented yet (M1/M2).

## Build

Requirements on macOS:

- Homebrew LLVM (`brew install llvm`) — the Xcode clang does not include the
  MIPS backend
- LLD (`brew install lld`) — keg-only, the Makefile finds it automatically
- Python 3

```sh
make            # build/open-wombat.elf and build/firmware.hex
make check      # re-validate the generated HEX file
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

Expected result after flashing: the Wombat starts and the two LEDs A and B
alternate. If it does not start, or the LEDs do not move, reflash a stock
firmware below.

## Rollback

Unzip a stock firmware zip (for example
`../working/usb-wombat-firmware-0.3.19.zip`) and flash its `firmware.hex` the
same way. The stock bootloader is never modified by these builds.

## Layout

- `src/startup.S` — exception vector, CP0 setup, `.data`/`.bss` init
- `src/pic32/` — register and GPIO definitions
- `src/app/` — application code
- `src/libc.c` — freestanding helpers
- `ld/wombat.ld` — application memory layout
- `tools/elf2hex.py` — ELF to bootloader-compatible Intel HEX
- `docs/hardware.md` — reverse-engineered board and memory notes
- `tests/` — host unit tests and emulator harness (from M1)
