# ADB device engine notes

The Wombat acts as an ADB device when converting USB peripherals to ADB.
`src/adb/adb_device.c` implements the protocol at byte level; the transport
(bit-banging) lives behind `src/adb/adb_hal.h`.

## Bus and pin

- ADB data is bit-banged on **RA1** (`src/pic32/adb_hal.c`): open-drain style
  drive using `LATACLR` + `TRISACLR` bit 1 to pull low, `TRISASET` bit 1 to
  release to the external pull-up.
- CP0 Count is treated as 20 ticks/us (SYSCLK 40 MHz, as the stock code
  assumes):
  - bit cell 100 us: `0` = low 65 us / high 35 us, `1` = low 35 us / high 65 us
  - host attention ~800 us low, sync high ~65 us
  - command stop bit low ~70 us; device replies after Tlt ≈ 180 us
  - device data packet: start bit `1`, bytes MSB first, stop bit ~70 us low
- SRQ: if `adb_device_srq_wanted(cmd)` says a device has register-0 data that
  the current command will not service, the HAL extends the host stop bit low
  to 300 us. This is what makes the Mac switch between keyboard and mouse.
- The firmware enables no interrupts, so ADB timing is not interrupted by the
  USB driver. `delay_us()` services `adb_device_poll()` during long USB waits
  so the ADB side stays responsive during port resets/hub setup. The emulator
  replaces `adb_hal_*` with byte-level stubs (timing is validated on hardware).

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

## Mouse registers

- **Reg 0 (handler 1, classic):** 2 bytes. Bit 15 = button released (1) /
  pressed (0); bits 14..8 = Y delta (7-bit two's complement, negative = up);
  bits 6..0 = X delta (7-bit two's complement, negative = left). Deltas
  accumulate between polls; values outside -64..63 are left for the next
  report.
- **Reg 0 (handler 4, Apple Extended Mouse):** 3 bytes:
  byte 0 = left button + Y low 7 bits, byte 1 = right button + X low 7 bits,
  byte 2 = middle button (bit 7) | Y high 3 bits (6..4) | fourth button
  (bit 3) | X high 3 bits (2..0). Buttons are active low.
- **Reg 0 (handler 0x77, open-wombat wheel extension):** 4 bytes: the same
  3 extended bytes followed by byte 3 = signed 8-bit wheel delta
  (two's complement; positive = wheel up/away). Accumulated wheel is clamped
  to -127..127. This handler is private/unregistered; a host driver must
  select it with `Listen reg3` (for example bytes `0x63, 0x77`) and read
  4-byte reports. Wheel deltas are dropped while handler 1/4 is active so the
  mouse never strands SRQ; an ADB reset returns the mouse to the configured
  default handler (1 or 4), so a driver re-selects 0x77 after resets.
- **Reg 1 (handler 4 or 0x77):** 8-byte extended mouse info:
  `O W B T` signature, resolution 200 units/inch (little endian `C8 00`),
  device class 1 (mouse), button count 4. `Talk reg1` returns no data for
  handler 1. The 8-byte reply is what Apple's ADB Manager / AppleADBMouse
  checks before accepting a handler-4 extended mouse.
- **Reg 2 (handler 0x77 only, host configuration protocol v2/v3):** until a
  host sends the v3 hello, `Talk reg2` returns two bytes: byte 0 bits 7..4 =
  protocol version (2), bit 0 = right-click mode (0 = Ctrl+left, 1 = real
  right button), bit 1 = scroll mode (0 = arrow keys, 1 = true wheel), bit 2
  = host configured; byte 1 = mouse scale (1..16). While a v2 mailbox
  response is pending, `Talk reg2` returns the next two response bytes
  instead. `Listen [0x30, 0x00]` enables protocol v3. After that, `Talk reg2`
  always returns an 8-byte status block and is never replaced by mailbox
  bytes: `[0x57, 3, firmware, flags, scale, custom_count, active, generation]`.
  Flags: bit 0 right-click, bit 1 true wheel, bit 2 host configured, bit 3
  snapshot transfer pending, bit 4 profile write pending. `Listen reg2` is
  then 8 bytes: byte 0 high nibble 3, low nibble command, byte 1 argument.
  Commands: `0`/`1` abort, `2` start a RAM snapshot read, `3` begin profile
  write (arg = custom slot), `4` set active profile, `5` apply settings
  (`byte 2` flags, `byte 3` scale), `6` write the next 6 profile bytes in
  `byte 2..7`, `7` begin profile write (arg = profile id, including built-ins
  0..1), `8` begin a one-record read (arg = profile id). Snapshot or record
  chunks are read from `Talk reg1` while a transfer is pending:
  `[seq, 6 data bytes, crc8]`. The snapshot is an 8-byte status header plus
  ten 40-byte profile records loaded from RAM. Command 8 transfers one
  40-byte record (seven chunks). Hosts use command 8 for profile reads
  because a full 408-byte snapshot is unreliable on real Mac ADB hardware.
  Any new v3 command, `Listen [0x24, 0x00]`, handler change, or ADB reset
  aborts a stuck read or write so recovery does not need a power cycle.
  v2 `Listen reg2` still accepts:
  - high nibble `1`: legacy/basic config write (`byte 1` = scale), applies the
    settings live, sets host_configured, and schedules a flash save.
  - high nibble `2`: command (`byte 0` low nibble) + argument (`byte 1`):
    `0` = begin profile write (arg = custom slot, then the next 20 `Listen`
    packets carry the 40-byte record in two-byte chunks), `1` = begin profile
    read (arg = profile id; response is a 42-byte mailbox reply over 21 Talks:
    header `[0xA5, 40]` followed by the 40-byte record), `2` = set active
    profile (arg = id), `3` = summary (one Talk response:
    `[custom_count, active_id]`), `4` = clear/abort. The profile record's 4
    reserved bytes hold a little-endian FNV-1a checksum over the 16-byte name
    and 20 key bytes; records with a bad checksum are rejected on write and
    load. Hosts should leave a few milliseconds between consecutive polled
    ADB commands so the open-wombat main loop can re-arm its ADB receiver.
    Flash erase/program polls ADB between words so the Mac stays alive during
    a save.
  The host pauses/coordinates ADB transfers and profile flushes are deferred
  until the host has been idle for a short time. A smart host such as crisp OS
  selects handler 0x77, reads reg 2, and turns on true-wheel mode once when
  host_configured is 0; later explicit choices in the host GUI (including
  arrow-key mode) persist and are not overridden on the next boot.
- **Reg 3:** status/handler ID.

## USB HID mapping (`src/app/keymap.c`)

- USB HID keyboard usages map to Apple ADB keycodes (a = 0x00, s = 0x01, ...,
  arrows = 0x3B–0x3E, F-keys = 0x7A/0x78/0x63/0x76/0x60/0x61/0x62/0x64/0x65,
  right modifiers = 0x7B–0x7D).
- USB modifier bits are turned into both keyboard reg 2 state and ADB key
  press/release events (Ctrl 0x36, Cmd 0x37, Shift 0x38, Caps 0x39, Option
  0x3A, right Shift/Option/Ctrl 0x7B/0x7C/0x7D).
- Keyboard events are queued (up to 16) and drained two per Talk reg0.
- Multiple USB keyboards are combined with per-ADB-keycode reference counts:
  a key press/release event is emitted only on 0↔1 transitions of the total
  held count across devices; modifier state (reg2) is the OR of all keyboards.
  When a HID interface disappears, its held keys/modifiers are released and
  change-only events are queued so the Mac never sees stuck keys.
- Multiple mice combine movement (deltas add) and buttons are the OR across
  mice (bits 0..3 = left, right, middle, fourth). A mouse disconnect releases
  buttons no other mouse holds. Boot and report-protocol mice both feed the
  same path. Wheel comes from the HID report parser (`Usage 0x38`) and from a
  4th byte on boot-mouse reports when present.
- **Scroll-wheel modes** (`app_set_scroll_mode`, default `APP_SCROLL_ARROWS`):
  - `APP_SCROLL_ARROWS`: each USB wheel tick queues an ADB Up arrow
    (keycode 0x3E) for positive/up or Down arrow (0x3D) for negative/down as
    an atomic press+release pair in the keyboard event queue. If the queue is
    full, remaining ticks are held in `scroll_pending` and fed as the host
    drains events, so ticks are not lost and keys cannot stick. This is the
    stock-Wombat-style behavior and works on a classic Mac with no driver.
  - `APP_SCROLL_WHEEL`: wheel deltas are passed to `adb_mouse_add_wheel()`
    and delivered only through handler 0x77 byte 3 (the open-wombat wheel
    extension above). Without a Mac driver that selects handler 0x77, wheel
    input in this mode does nothing (it does not send arrow keys). This is
    the "true mouse wheel" mode.
- **Right-click modes** (`app_set_right_click_mode`):
  - `APP_RIGHT_CLICK_CTRL_LEFT` (default): USB right button synthesizes an
    ADB Control key press (keycode 0x36, keyboard reg2 Control bit) followed
    by an ADB left-button click; release sends mouse-up before Ctrl-up. This
    is the classic Mac contextual-click gesture. Ctrl is reference-counted
    with any physical Ctrl so held modifiers stay consistent.
    Ordering is enforced by `app_usb_poll()`: the left button is pressed only
    after the queued Ctrl keyboard event has been drained by the host (Talk
    reg0 served), and Ctrl is released only after the host has polled the
    mouse button-up (mouse Talk reg0 sequence advances). Without this
    handshake the Mac sometimes received the click before Ctrl and treated it
    as a plain left click.
  - `APP_RIGHT_CLICK_REAL`: USB right button is reported as ADB button 2 via
    the Apple Extended Mouse Protocol. The ADB mouse then presents default
    handler ID 4 and Talk reg0 returns 3 bytes:
    byte0 = left button + Y low 7 bits,
    byte1 = right button + X low 7 bits,
    byte2 = middle button (bit7) | Y high 3 bits (6..4) | fourth button
    (bit3) | X high 3 bits (2..0). Left/middle/fourth buttons pass through.
    This requires an OS/driver that understands extended mouse reports;
    otherwise use the default Ctrl+left mode.
  - `src/app/settings.h` holds the compile-time default
    (`SETTINGS_DEFAULT_RIGHT_CLICK_MODE`, Ctrl+left); M4 preferences storage
    will set it at runtime. Build with
    `-DSETTINGS_DEFAULT_RIGHT_CLICK_MODE=APP_RIGHT_CLICK_REAL` to test the
    real-right mode before the settings menu exists.
- `app_set_mouse_scale()` multiplies mouse deltas (default 1x, range 1..16);
  settings can change it at runtime.
- **Hotkeys (M4):** while **Ctrl, Alt and Shift** are held (either side, any
  keyboard) and Command is not held:
  - **R** toggles right-click mode (Ctrl+left ↔ real button 2).
  - **M** cycles mouse scale 1x → 2x → 4x → 8x → 1x.
  - **W** toggles scroll mode (arrow-key simulation ↔ handler 0x77 true wheel).
  - **P** opens the typed preferences menu.
  The command key press/release is consumed (no ADB key event for R/M/W/P);
  the modifier keys themselves still produce normal modifier events. R/M/W
  changes are saved immediately; P changes are saved only by the menu.
- **Typed preferences menu** (`src/app/prefs_menu.c`, Ctrl+Alt+Shift+P):
  - The menu waits until the chord modifiers have been released and the ADB
    keyboard event queue is empty, so the opening hotkey cannot turn the
    typed text into a modified shortcut.
  - While active, all non-modifier USB keyboard keys are consumed by the
    menu (no normal ADB key events); modifier release events still pass so the
    Mac never sees stuck modifiers. Wheel scrolling is ignored while active.
  - The menu text is built in RAM and sent through `adb_kbd_queue_tap()` one
    character at a time. Only unshifted characters are used (lowercase
    letters, digits, space, newline, and common punctuation), so no synthetic
    Shift/register-2 state is needed and every character is an atomic
    press+release pair. After queueing a character the typer waits until the
    host has drained that pair (`adb_kbd_events_pending() == 0`) and 50 ms
    (`MENU_CHAR_DELAY_US`) have elapsed before queueing the next one. Without
    this pacing, continuous full-speed ADB typing overflows the classic Mac
    OS keyboard event queue and garbles/drops characters after ~60 chars.
    Menu commands are accepted only once the full text has been delivered
    and the post-character delay has elapsed.
  - Menu contents:
    ```
    open-wombat 0.7.3 preferences
    1 right button is ctrl left click | real right button
    2 mouse speed is 1x | 2x | 4x | 8x
    3 scroll wheel is arrow keys | true wheel
    0 restore defaults
    123 change, return save, esc cancel
    ```
  - Keys accepted only once the whole menu has been typed and the queue is
    empty, and only with no USB modifiers held: **1** toggles right-click
    mode, **2** cycles mouse scale, **3** toggles scroll mode, **0** previews
    defaults. Every change is applied live (so the behavior can be tried
    immediately) and the full menu is reprinted. **Return** or keypad Enter
    saves current values to flash via `app_request_settings_save()` and exits;
    **Escape** reapplies the snapshot taken when the menu opened and exits.
    Keypad 1/2/3/0 also work.
- **Game controller profiles:** built-in profiles 0..1 (Arrows, WASD) use the
  same 20-slot key map as custom profiles and can be remapped or renamed.
  Up to eight custom profiles (ids 2..9) live
  in the second 1 KB settings page at physical `0x1D03FC00` as a 416-byte
  blob (magic `0x4F575032`, version 3, size 416, custom count, active id,
  2 built-in records, 8 custom records, CRC32). Version 2 336-byte blobs still
  load: custom profiles are kept and built-ins take the current defaults.
  Each 40-byte record is a 16-byte name (NUL
  terminated) + 20 ADB keycodes (0xFF = unmapped) + 4-byte FNV-1a checksum.
  Version 1 blobs (without the checksum) are rejected and reset to built-ins. The 20
  control slots are D-pad/left-stick up/down/left/right, face buttons
  west/south/east/north, L1/R1/L2/R2, Select/Start, L3/R3, and right-stick
  up/down/left/right. Mapped right-stick directions emit
  keys; if all four are unmapped the right stick keeps acting as a mouse.
  Default Arrows maps Square/Cross/Circle/Triangle to A/Z/X/S, L1/R1 to Q/W,
  Select to Escape, and Start to Return. Default WASD maps those face buttons
  to J/N/M/K, L1/R1 to U/I, Select to Escape, and Start to Return. Both keep
  R2 as Tab, L2 as unbound, and Select + D-pad built-in switching.
  Custom/profile changes, including Select+D-pad built-in switching, are
  saved to flash after a short host-idle delay.
- **Saved settings:** `src/app/settings.c` reads/writes a 16-byte blob at
  physical `0x1D03F800` (first 1 KB page of the stock preferences area):
  magic `0x4F574234`, version 3, size 16, `right_click_mode` (byte 8),
  `mouse_scale` (byte 9), `scroll_mode` (byte 10), `host_configured`
  (byte 11), CRC32 over the first 12 bytes (bytes 12..15). Erased/corrupt/
  invalid data loads compile-time defaults (`SETTINGS_DEFAULT_*` in
  `src/app/settings.h`: Ctrl+left, 1x, arrow-key scroll, host_configured 0).
  Version 1 and 2 blobs from earlier builds still load (v1 defaults scroll
  mode and host_configured; v2 defaults host_configured). Saving erases the
  1 KB page and programs the blob as four words through the PIC32 flash
  controller (`src/pic32/flash.c`), then verifies readback. Stock firmware
  preferences in that page are replaced; stock should treat the area as
  invalid and reset its own preferences.
