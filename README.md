# open-wombat

A clean-room, open-source replacement firmware for the BMOW ADB-USB Wombat.
It lets you use USB keyboards and mice on a classic ADB Mac, with support for
USB hubs, hot-plugging, multiple devices, mouse buttons and scrolling. It is
written from scratch and released under the MIT license.

## Install

You need a FAT32 (MBR) USB flash drive and a Wombat.

1. Copy `firmware.hex` (from `build/firmware.hex` after building) to the root
   of the USB drive. Keep the name `firmware.hex`.
2. Unplug power from the Wombat and plug the USB drive into **CON1** (directly,
   not through a hub).
3. Power the Wombat either from the Mac over ADB (jumper on `USB`, cable to
   **CON3**) or from a USB charger (jumper on `USB+PWR`, cable to **CON2**).
4. Hold the Wombat power button while powering it on. Release it when the A
   and B LEDs blink rapidly.
5. Wait about 10 seconds, until A and B blink slowly together.
6. Remove power, pull out the USB drive, and put the jumper back.

Plug your keyboard and mouse into CON1 and connect the Wombat to your Mac.
LED A should stay on once USB is ready, and LED B should blink when you type
or move the mouse.

To go back to the stock firmware, flash its `firmware.hex` the same way. The
Wombat's bootloader is never modified.

## Settings

Hold **Ctrl-Alt-Shift** and press:

- **R** to change how right-click works
- **M** to change the mouse speed
- **W** to change how the scroll wheel works
- **P** to show the settings menu

The first three apply immediately and are remembered across power cycles.

For the settings menu, open a text editor such as SimpleText, then press
**Ctrl-Alt-Shift-P**. The Wombat types out its current settings. Press **1**,
**2**, or **3** to change a setting, **Return** to save, or **Escape** to
cancel. It types slowly, so give it a few seconds to finish.

The wheel can either scroll by sending arrow keys (the default, which works
everywhere) or act as a true wheel. The true-wheel mode uses a custom ADB
protocol and needs a matching driver on the Mac; without one, leave it in
arrow-key mode. A matching host such as crisp OS detects open-wombat over ADB
(handler 0x77) and exposes a native settings page, so no key combo or text
editor is needed there: the page can change right-click behavior, mouse
speed, wheel mode, and game-controller profiles directly, and the adapter
saves the changes to flash. Game-controller profiles map each controller
control (D-pad/left stick, face buttons, L1/R1/L2/R2, Select/Start, L3/R3,
and right-stick directions) to an ADB keyboard key; up to eight named custom
profiles are stored alongside the two built-in profiles (Arrows and WASD),
which can be remapped the same way.

## Build

The build runs on Linux and macOS. You need clang/LLVM with the MIPS backend,
LLD, and Python 3.

On macOS:

```sh
brew install llvm lld
```

On Debian or Ubuntu:

```sh
sudo apt install clang lld llvm python3
```

Then:

```sh
make            # builds build/firmware.hex
make test       # runs the unit and emulator tests
```

`make test` also needs Python with the `unicorn` package installed (the
Makefile will use `../.venv/bin/python` if it exists), and the HID corpus
submodule initialized with `git submodule update --init`. Other targets are
`make check`, `make unit-test`, `make emu-test`, `make corpus-test`,
`make dis`, and `make clean`.

The firmware is built with clang for `mipsel-unknown-elf` using the linker
script in `ld/` and a small ELF-to-HEX tool in `tools/`. No MPLAB X, XC32, or
vendor libraries are required. More technical notes are in `docs/`.
