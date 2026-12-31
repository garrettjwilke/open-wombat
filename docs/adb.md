# ADB device engine notes

The Wombat acts as an ADB device when converting USB peripherals to ADB.
`src/adb/adb_device.c` implements the protocol at byte level; the transport
(bit-banging) lives behind `src/adb/adb_hal.h`.

## Bus and pin

- ADB data is bit-banged on **RA1** in the stock firmware (`LATACLR` /
  `TRISASET` bit 1 in `FUN_9d01da90`), with `delay_us()`-style timing:
  - bit cell 100 us: `0` = low 65 us / high 35 us, `1` = low 35 us / high 65 us
  - host attention ~800 us low, sync high ~65 us
  - stop bit low ~70 us, stop-to-start (`Tlt`) 140–260 us
- The real bit-bang HAL is still a stub in M1; the emulator replaces the
  `adb_hal_*` functions so the protocol engine can be tested first. The
  hardware implementation lands in M2. Interrupts must be disabled around
  critical bit timing when the USB host driver is active.

## Devices and addresses

- Keyboard at address 2, default handler ID 2 (Apple Extended Keyboard).
- Mouse at address 3, default handler ID 1 (standard mouse).
- Handler ID and address can be changed by the host with `Listen reg3`
  (bytes: high = `0x60 | address`, low = handler ID). `Talk reg3` returns the
  current values and always replies.

## Command byte

`AAAA CC RR`: address (4), command (2), register (2).

| CC | Command | Behaviour |
|---|---|---|
| 0 | SendReset (RR=0, global) | Reset addresses, handlers, queues, modifiers, LEDs, movement |
| 0 | Flush (RR=1) | Clear keyboard event queue / mouse movement |
| 2 | Listen | Host sends 2 data bytes after the command |
| 3 | Talk | Device replies with 2 data bytes (if it has data) |

## Keyboard registers

- **Reg 0:** two key events, MSB first. Each byte: bit 7 = release, bits 6..0 =
  ADB keycode. `0xFF` means no event. A Talk reg0 returns no reply when the
  event queue is empty.
- **Reg 2:** high byte = modifier/key status, active low:
  bit 0 Command, bit 1 Option, bit 2 Shift, bit 3 Control, bit 5 Caps Lock,
  reserved bits set to 1. Low byte = LEDs: bit 0 Num Lock, bit 1 Caps Lock,
  bit 2 Scroll Lock, **1 = LED off**, upper bits 1. `Listen reg2` updates the
  LED bits.
- **Reg 3:** status/handler ID as described above.

## Mouse register

- **Reg 0:** 2 bytes. Bit 15 = button released (1) / pressed (0);
  bits 14..8 = Y delta (7-bit two's complement, negative = up);
  bits 6..0 = X delta (7-bit two's complement, negative = left). Deltas
  accumulate between polls; values outside -64..63 are left for the next
  report.
- **Reg 3:** status/handler ID.

## USB HID mapping (`src/app/keymap.c`)

- USB HID keyboard usages map to Apple ADB keycodes (a = 0x00, s = 0x01, ...,
  arrows = 0x3B–0x3E, F-keys = 0x7A/0x78/0x63/0x76/0x60/0x61/0x62/0x64/0x65,
  right modifiers = 0x7B–0x7D).
- USB modifier bits are turned into both keyboard reg 2 state and ADB key
  press/release events (Ctrl 0x36, Cmd 0x37, Shift 0x38, Caps 0x39, Option
  0x3A, right Shift/Option/Ctrl 0x7B/0x7C/0x7D).
- Keyboard events are queued (up to 16) and drained two per Talk reg0.
- Boot mouse X/Y deltas and the left button accumulate in the ADB mouse
  state; right/middle buttons and the wheel are ignored in M1.
