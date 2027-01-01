# USB OTG host driver notes (M1)

The stock firmware uses Microchip's USB host library. open-wombat implements
its own polled host driver directly on the PIC32MX270 USB OTG registers
(`src/pic32/usb_regs.h`, `src/pic32/usb_otg.c`) and a small host core
(`src/usb/usb_host.c`).

## Registers used

USB SFRs are at `0xBF885000`+ (see datasheet DS60001168L table 10-1):
`U1OTGCON`, `U1PWRC`, `U1IR/IE/EIR/EIE`, `U1STAT`, `U1CON`, `U1ADDR`,
`U1BDTP1-3`, `U1TOK`, `U1SOF`, `U1CNFG1`, `U1EP0`, `U1FRML/H`.

Host-mode facts relied on:

- In host mode the module always uses endpoint 0 and the four endpoint-0
  buffer descriptors, regardless of the token's remote endpoint number
  (`U1TOK` bits 7:4 PID, bits 3:0 EP). `U1STAT.ENDPT` reads 0.
- BDT entry layout (8 bytes): word 0 = byte count (bits 25:16), UOWN (bit 7),
  DATA0/1 (bit 6), KEEP (5), NINC (4), DTS (3), BSTALL (2); word 1 = buffer
  physical address.
- Host-mode BDT entry order at the table base:
  `[0] RX/IN even`, `[1] RX/IN odd`, `[2] TX/OUT/SETUP even`,
  `[3] TX/OUT/SETUP odd`.
- Completion result PID is written back in bits 5:2 of BD status:
  ACK=2 for TX, DATA0=3 / DATA1=11 for RX, NAK=10, STALL=14.
- `U1TOK`: PID = OUT 1, IN 9, SETUP 13 (in bits 7:4), EP in bits 3:0.
- `U1CON` (host view): SOFEN bit0, PPBRST bit1, HOSTEN bit3, USBRST bit4.

## Driver design (M1)

- Polled, blocking-per-token: no interrupts yet. Each token is started by
  writing `U1TOK`, then `U1IR.TRNIF` is polled with a loop limit.
- `PPBRST` is pulsed before every token so the even descriptor of the
  direction pair is always used. This keeps control and interrupt transfers
  simple at the cost of a couple of register writes per token.
- BDT lives at RAM physical `0x4000` (virtual `0xA0004000`, 512 bytes);
  the linker asserts that data/bss stay below it. Stack top is `0xA0007FF0`.
- Control transfers (`usb_otg_control`) do SETUP, data stage chunks bounded by
  the endpoint-0 max packet size (read from the device descriptor), toggling
  DATA1/DATA0, then the status stage ZLP.
- Interrupt IN tokens are polled; NAK means no report yet. A per-interface
  data toggle is tracked in `src/usb/usb_host.c`.
- Root port reset holds `U1CON.USBRST` for ~12 ms, releases it and waits
  ~20 ms. `U1OTGCON` enables D+/D- pull-downs and VBUS; `U1PWRC.USBPWR` powers
  the module; `U1EP0` uses the stock host value (handshake, TX/RX, control
  disable, hardware NAK retry off). `usb_otg_init()` starts SOF generation
  (`U1CON.SOFEN`) and enables the attach/detach interrupt flags in `U1IE` so a
  root device plugged in after boot still raises `ATTACHIF` while polling.
- `delay_us()` polls the ADB engine while waiting, so port resets and hub
  power delays do not leave the Mac without ADB responses.

## Host core (M1)

- Waits for `U1IR.ATTACHIF`, resets the root port, then enumerates device
  address 1: GET_DESCRIPTOR(device 8/18), SET_ADDRESS, GET_DESCRIPTOR(config),
  parse interfaces/endpoints, SET_CONFIGURATION(1), then HID SET_PROTOCOL
  (boot) and SET_IDLE for each selected interface.
- Selects interfaces with class 3 (HID), subclass 1 (boot), protocol 1
  (keyboard) or 2 (mouse). This skips the Launch's raw-HID/shared-HID/MIDI
  interfaces and selects interface 0 on the Launch.
- Boot keyboard reports: 8 bytes (modifier, reserved, 6 key usages); boot
  mouse reports: 3+ bytes (buttons, dx, dy, optional wheel).

## Hub support (M2)

- Root device may be a hub (Launch's built-in hub): GET_DESCRIPTOR(hub) gives
  `bNbrPorts` and `bPwrOn2PwrGood`; all ports get SET_FEATURE(PORT_POWER), then
  one `delay_us` power-on wait.
- Each connected port is cleared of change bits, reset with
  SET_FEATURE(PORT_RESET), polled via GET_STATUS until enabled, then the
  downstream device is enumerated at the next free address (2..7). One level
  of hub is supported; a downstream hub interface is ignored.
- Hub interrupt IN endpoint is polled in `usb_host_task()`; its port-change
  bitmap triggers port scanning. Disconnects free HID interfaces and USB
  addresses; reconnects/replugs reset and enumerate again.
- HID interfaces are tracked with their device address; polling sets U1ADDR
  per interface. Up to 6 HID interfaces total (Launch + mouse fits easily).
- Low-speed devices behind a hub are detected from the port status low-speed
  bit (0x0200); their control/interrupt tokens set U1ADDR.LSPDEN and
  U1EP0.LSPD like the stock host code. Direct-connect low-speed root devices
  are not explicitly detected yet. The hardware-verified mouse
  (Razer DeathAdder Elite) is full-speed, so the low-speed path is
  emulator-tested but not hardware-verified.
- A 500 ms periodic port rescan polls hub ports: unplugged devices are freed,
  newly connected ports (`port_addr == 0`) are reset and enumerated, and
  already-connected enumerated ports are left untouched. This catches ports
  that the Launch hub enables after its own startup. Do not rewrite U1ADDR
  inside every token; doing so broke keyboard traffic on hardware. U1ADDR is
  set by the callers before each transfer instead.
- Root-port detach: `U1IR.DETACHIF` is polled while ready. On detach all HID
  interfaces, hubs and USB addresses are cleared and the host enters its
  port-reset/enumerate retry loop (`usb_host_stage() == 1`) until the device
  comes back, so unplugging and replugging the Launch's USB cable recovers
  without resetting the Wombat.
- Disconnect release: when an HID interface goes away (root detach or hub
  port removal), `app_usb_disconnected()` queues ADB release events for any
  held keys/modifiers and releases the mouse button so the Mac does not keep
  stuck input.

## Report-protocol HID (M3)

- Boot HID interfaces (class 3, subclass 1, protocol 1 keyboard / 2 mouse) are
  switched to boot protocol and decoded with fixed boot layouts.
- Other HID interfaces (class 3, subclass 0 or protocol 0) become report-mode
  candidates. The HID descriptor's `wDescriptorLength` (type 0x21) is used to
  fetch the report descriptor (GET_DESCRIPTOR 0x2200) after SET_CONFIGURATION.
  `hid_parse_report_descriptor()` classifies application collections
  (keyboard/mouse/gamepad) and extracts compact field maps, handling report
  IDs, push/pop global state, usage lists/ranges, arrays, and bit offsets.
  Report-protocol mice decode X/Y/Wheel and button ranges; report-protocol
  keyboards decode modifier fields plus key arrays and NKRO bitmaps into a
  128-key bitmap used by the app (`app_on_keyboard_bitmap()`); gamepads
  decode normalized axes, hat and buttons (`hid_decode_gamepad_report`)
  and map to ADB keyboard/mouse with four built-in profiles (ARROWS, WASD,
  KEYPAD, FLIGHT; Select + D-pad shortcut selects a profile). The corpus test
  parses all descriptors in `tests/usb-hid-device-report-corpus`.
- Up to 8 HID interfaces are tracked (keyboard or mouse slots). Each slot has
  its own held-key state and data toggle; callbacks pass the slot index so the
  app can combine multiple keyboards/mice.
- HID report polling uses `set_target()` per interface (address + low-speed
  flag); control requests fetch report descriptors with the same low-speed /
  address rules.

## Emulator harness

`tests/emu/harness.py` runs the real ELF on Unicorn with:

- a model of the USB registers and host-mode BDT semantics above,
- virtual boot keyboard/mouse and the Launch's QMK-generated descriptors
  (direct-attached; no hub yet),
- a virtual ADB Mac that queues commands to the firmware's `adb_hal_*` stubs
  and records Talk replies/events.

Run with `make emu-test` (uses `../.venv/bin/python`, which has Unicorn).
