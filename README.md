# open-wombat

Clean-room, MIT-licensed replacement firmware for the BMOW ADB-USB Wombat
(PIC32MX270F256B). It runs in USB-to-ADB mode: connect USB keyboards and mice
to the Wombat and they appear as ADB devices on a classic Macintosh or other
ADB host.

## What it does

- USB keyboards and mice, including composite devices, devices behind a USB
  hub, multiple keyboards/mice, and hotplug/replug.
- USB right button modes:
  - **Ctrl + left click** (default): classic Mac contextual click.
  - **Real right button**: ADB Extended Mouse button 2 (handler ID 4).
- Mouse wheel modes:
  - **Arrow keys** (default): scrolling sends synthetic Up/Down arrow keys,
    which works on a classic Mac with no driver.
  - **True wheel**: wheel deltas are sent using an open-wombat ADB extension
    (handler ID 0x77, 4-byte mouse reports). This requires a Mac-side driver
    that selects handler 0x77; without a driver this mode does nothing.
- Mouse speed scaling: 1x, 2x, 4x, or 8x.
- Settings are saved in flash and survive power cycles. If no valid settings
  are present, defaults are used.
- Status LEDs: LED A (D2) is steady once USB is ready; LED B (D3) pulses on
  keyboard/mouse activity. While waiting for USB, A blinks slowly (no device)
  or fast with B on (enumerating).

### Hotkeys

Hold **Ctrl + Alt + Shift** (either side, Command not held) and press:

| Keys | Action |
|---|---|
| **R** | Toggle right button: Ctrl+left click ↔ real right button |
| **M** | Cycle mouse speed: 1x → 2x → 4x → 8x → 1x |
| **W** | Toggle scroll wheel: arrow keys ↔ true wheel |
| **P** | Open the typed preferences menu |

The command key itself is intercepted (not sent to the Mac). R/M/W changes are
saved immediately.

### Preferences menu

Open a text editor (SimpleText/TeachText or an empty document), then press
**Ctrl + Alt + Shift + P**. After you release the keys, the Wombat types the
current settings into the document:

```
open-wombat 0.6.0 preferences
1 right button is ctrl left click
2 mouse speed is 1x
3 scroll wheel is arrow keys
0 restore defaults
123 change, return save, esc cancel
```

The menu types slowly (about 10 seconds) because classic Mac OS drops keyboard
events if text is sent faster. Wait for it to finish before pressing a key.

While the menu is open, normal keyboard input is used for menu commands instead
of being sent to the Mac:

- **1** — toggle right button (Ctrl+left click ↔ real right button)
- **2** — cycle mouse speed (1x → 2x → 4x → 8x → 1x)
- **3** — toggle scroll wheel (arrow keys ↔ true wheel)
- **0** — preview defaults
- **Return** (or keypad Enter) — save to flash and exit
- **Escape** — restore the values from when the menu opened and exit

Changes take effect immediately as a preview; the menu reprints after each
change. Nothing is saved until **Return**.

Note: saving settings writes to the first page of the stock preferences area
on the Wombat. Rolling back to stock firmware may reset the stock settings.

## Install

You need a FAT32 (MBR) USB flash drive and a Wombat.

1. Copy `firmware.hex` (from `build/firmware.hex` after building, or from a
   release) to the root of the USB drive, keeping the name `firmware.hex`.
2. Disconnect all power from the Wombat and plug the USB drive into **CON1**
   (directly, without a hub).
3. Choose a power source:
   - ADB cable from a running Mac to **CON3**, with the jumper on `USB`, or
   - USB Mini-B cable from a charger to **CON2**, with the jumper on
     `USB+PWR`.
4. Hold the Wombat power button while connecting power. Release it when the
   A and B LEDs blink rapidly.
5. Wait about 10 seconds, until A and B blink slowly together.
6. Disconnect power, remove the USB drive, and restore the jumper.

Connect the keyboard/mouse to CON1 and the Mac to CON3. LED A should turn on
steady within a second or two, and LED B should pulse on activity.

### Rollback

The stock bootloader is never modified by this firmware. To return to stock,
download a stock Wombat firmware, put its `firmware.hex` on the USB drive, and
flash it the same way.

## Build

The build works on macOS with Homebrew tools:

- Homebrew LLVM: `brew install llvm` (Xcode's clang does not include the MIPS
  backend)
- LLD: `brew install lld` (the Makefile finds it automatically)
- Python 3

```sh
make            # build/open-wombat.elf and build/firmware.hex
make check      # validate the generated HEX file
make unit-test  # host-compiled ADB/HID tests
make emu-test   # emulator tests (needs Python with unicorn; uses ../.venv/bin/python if present)
make test       # check + unit-test + emu-test
make dis        # disassemble the ELF
make clean
```

The build uses clang targeting `mipsel-unknown-elf`, a custom linker script
(`ld/wombat.ld`), and a Python ELF-to-Intel-HEX converter
(`tools/elf2hex.py`). No MPLAB X, XC32, vendor USB library, or newlib is
needed.

Design notes for the protocol and hardware details are in `docs/`.
