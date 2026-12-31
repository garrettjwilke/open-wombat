# Wombat hardware notes

Everything here comes from the board photo, the PIC32MX1XX/2XX 28/36/44-pin
family datasheet (DS60001168L), and the stock firmware image/decompilation
used as a behavioral reference. No vendor code is included in this project.

## MCU

- **PIC32MX270F256B** (U1, 28-pin): MIPS32 M4K, little-endian, no FPU,
  50 MHz max, 64 KB SRAM, 256 KB program flash, 3 KB boot flash, USB OTG.
- Crystal X1 with C4/C5. Marking not legible in the board photo. Stock app
  startup only reads `OSCCON` (0xBF80F000) and does not write it, so the
  bootloader/config sets the PLL. We inherit that clock.

## Memory map (physical addresses)

| Region | Range | Notes |
|---|---|---|
| Boot flash | `0xBFC00000`–`0xBFC00BEF` | reset/config; untouched |
| Config words | `0xBFC00BF0`–`0xBFC00BFF` | untouched |
| Bootloader | `0x1D000000`–`0x1D006FFF` | stock, never written by app |
| App flash | `0x1D007000`–`0x1D03F7FF` | 231,424 bytes |
| Settings | `0x1D03F800`–`0x1D03FFFF` | 2 KB, stock preferences |
| RAM | `0xA0000000`–`0xA000FFFF` | 64 KB |

Virtual cached kseg0 addresses are physical + `0x80000000`
(application at `0x9D007000`). Registers are accessed uncached at
`0xBF800000`+.

## Application layout

| Item | Cached virtual address |
|---|---|
| Application window start / entry trampoline (ours) | `0x9D007000` |
| EBase | `0x9D007000` |
| General exception vector (EBase+0x180) | `0x9D007180` |
| Interrupt vectors (EBase+0x200, 0x20 spacing) | `0x9D007200`+ |
| Application entry / startup | `0x9D007A00` |
| Stock 3.27 `main` | `0x9D0297C0` |
| Stock 3.27 stack / gp | `0xA0003FF0` / `0xA0007FF0` |
| Stock 3.27 last byte | `0x1D02A69C` |

The open-wombat linker script currently uses the lower 32 KB of SRAM only
(`0xA0000000`–`0xA0007FFF`), with stack top `0xA0007FF0`, matching the range
the stock app uses. The upper 32 KB of SRAM has not been validated yet.

CP0 setup replicated from stock startup: clear Count (CP0 9), Compare
(CP0 11) = -1, set Status.BEV (bit 22), EBase = 0x9D007000 (CP0 15 sel 1),
IntCtl.VS = 1 (CP0 12 sel 1, value 0x20), Cause.IV = 1 (CP0 13 bit 23),
Status = (Status & 0x00580000) | (Config.K0 bit0 << 17), then clear BEV.
Interrupts remain disabled.

## I/O port registers

I/O port base: port A `0xBF886000`, port B `0xBF886100`.
Relative offsets: ANSEL 0x00, TRIS 0x10, PORT 0x20, LAT 0x30, ODC 0x40,
CNPU 0x50, CNPD 0x60, CNCON 0x70, CNEN 0x80, CNSTAT 0x90. Every register has
CLR/SET/INV aliases at +0x4/+0x8/+0xC.

| Pin | Stock role | Source |
|---|---|---|
| RA0 | **LED B (D3)**, output, initialized high (active low) | Factory-test blink toggles `LATA` bit0; hardware tests: driving RA0 low lights B |
| RB7 | **LED A (D2)**, output, initialized high (active low) | Factory-test blink toggles `LATB` bit7; hardware tests: driving RB7 low lights A |
| RB9 | output, driven low at boot | `TRISBCLR` bit9 in startup; purpose TBD |
| RA4 | pulled-up input | `CNPUASET` bit4 in startup; likely button/power key |
| RB4 | pulled-up input, also driven low by some code | `CNPUBSET` bit4 in startup; read as bit 4 of PORTB in factory test |
| RB15 | `CNPDBCLR` bit15 in startup | pull-down disabled; purpose TBD |

Stock startup sequence (`FUN_9d020818`):
`ANSELACLR = ANSELBCLR = 0xFFFF`, clear CNPDB bit15, RA0/RB7 outputs high,
RB9 output low, pull-ups on RA4 and RB4.

D1 (ON) is not referenced by the stock startup code seen so far; likely a
power indicator.

Note: the factory-test function toggles both RA0 and RB7, so pin-to-LED
mapping was resolved empirically on hardware: RA0 = D3 (LED B), RB7 = D2
(LED A), both active low.

## Board connectors (from photo)

- CON1: USB-A host port (bottom), LEDs D1/D2/D3 nearby.
- CON2: small USB connector (top right), near U2 (8-pin, unknown).
- CON3: large USB connector (top center).
- J1/J5: `INPUT: USB / USB+PWR / ADB` jumper block.
- SW1: push button (top right).
- ICSP header on the left edge; headers J2/J3/J6.

## M0 hardware findings

- The bootloader accepts the open-wombat HEX and enters the app at
  `0x9D007A00` (the `0x9D007000` trampoline is kept as a safety net).
- The A/B LEDs alternate with a compile-time constant delay, confirming the
  inherited clock runs fast enough for the loop. Observed on the unit:
  A/B alternate at a consistent pace; stock behavior is A steady when
  connected, B lighting on keyboard/mouse activity.
- Stock firmware idle/working behavior on the same unit: A stays on, B lights
  while typing or moving the mouse.
- An M0 build whose main loop kept its delay counter on the stack, with the
  stack top at `0xA000FFF0`, did not blink (only one LED steady). The next
  build, same startup but no stack use in `main`, worked. Keeping the stack in
  the lower 32 KB avoids that open question for now.

## M1 notes

- **ADB data pin:** RA1. Stock bit-bang code (`FUN_9d01da90`) drives
  `LATACLR`/`TRISACLR` bit 1 low for 70 us, releases (`TRISASET`) for 34 us;
  this matches ADB 0/1 pulse widths. Keyboard at ADB address 2, mouse at
  address 3.
- **USB OTG register base:** `0xBF885000` (`U1OTG*` at +0x40..+0x80,
  `U1IR/IE/EIR/EIE/STAT/CON/ADDR/BDTP*/TOK/SOF/CNFG1` at +0x200..+0x2E0,
  `U1EPn` at +0x300 + 0x10*n). Host mode always uses EP0 and its 4 BDT
  entries; BDT order is RX even/odd then TX even/odd. Board pins for VBUS/ID
  control are not confirmed yet (driver currently uses `U1OTGCON.VBUSON` and
  D+/D- pull-downs as stock does).
- **BDT/RAM layout for the open firmware:** data/bss below `0xA0004000`,
  512-byte BDT at physical `0x4000` (`0xA0004000`), stack top `0xA0007FF0`.
- **LED behavior observed on stock:** A steady on while connected; B lights
  while typing/moving the mouse. The open firmware drives RB7 (LED A) low when
  the USB host layer is ready, and drives RA0 (LED B) low for ~80 ms after any
  HID report.
- **M2 implementation notes:** real RA1 ADB HAL with SRQ support; one-level
  USB hub support (Launch hub + downstream Launch keyboard/mouse, hotplug);
  emulator tests cover all of this. Hardware validation of timing/hub/VBUS
  sequences is the next step.
- **Emulation:** full ELF runs on Unicorn; USB tokens are modeled at the
  host-mode BD level and ADB at the command-byte level via HAL stubs. See
  `docs/usb-otg.md` and `docs/adb.md`.

## Open questions for M2

- Validate root port reset / attach / VBUS sequence on real hardware; verify
  USB VBUS/power pin control (RB9 role?).
- Implement and validate the real ADB bit-bang HAL on RA1 (timing, Tlt,
  interrupt masking, SRQ during stop bit).
- Hub class support for the Launch's USB7206 hub; port power/reset, multiple
  devices, replay/replug.
- Confirm LED A/B pin mapping and polarity with M2's stock-like LED behavior.
- Upper 32 KB of SRAM: validated or not by the bootloader's BMX setup?
- Crystal frequency / SYSCLK for `delay_us` calibration (stock treats 20
  Count ticks as 1 us). Confirm whether SYSCLK is 40 MHz.
- Role of RB9, RA4, RB4, RB15, U2.
