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

## M2 hardware results

- Firmware runs with stack top `0xA0003FF0` and BDT at physical `0x800`, the
  same locations the stock firmware uses. Earlier builds with stack at
  `0xA0007FF0` / BDT at `0x4000` did not start; the rest of SRAM remains
  unused by open-wombat.
- LED mapping confirmed empirically: **RB7 = LED A (D2), RA0 = LED B (D3)**,
  both active low. A steady on when the USB host layer is ready; B pulses on
  HID activity.
- Real RA1 ADB bit-bang HAL works with the stock 20-Count-ticks/us timing
  assumption; the Mac accepts keyboard and mouse over ADB.
- USB host + hub path works with the Launch keyboard and a Razer DeathAdder
  Elite (full-speed, boot mouse protocol 2) plugged into the Launch's built-in
  hub. A periodic hub port rescan (500 ms) matters for ports the Launch brings
  up after its own boot.
- Build `c3858d0` is the hardware-verified M2 build (tag
  `m2-hardware-verified`).

## M4 settings/inventory notes

- Flash page size on this device is 1 KB (row 128 bytes). Settings use the
  page at physical `0x1D03F800`..`0x1D03FBFF`, erased to 0xFF, programmed as
  4 words. NVM registers: NVMCON `0xBF80F400`, CLR `+0x404`, SET `+0x408`,
  NVMKEY `0xBF80F410`, NVMADDR `0xBF80F420`, NVMDATA `0xBF80F430`
  (addresses in NVMADDR are physical, e.g. `0x1D03F800`).
- Unlock sequence used (matching stock `FUN_9d025be4`):
  `NVMCON = 0x4000 | NVMOP` (0x4004 page erase, 0x4001 word program), ~12 us
  LVD delay, write `0xAA996655` then `0x556699AA` to NVMKEY, set WR via
  NVMCONSET (0x8000), wait WR clear, clear WREN via NVMCONCLR (0x4000),
  check WRERR/LVDERR (0x3000).
- The app occupies up to ~`0x1D00C500`; the settings page is far above it.
- Hardware validation of the flash save path is still pending (emulator only
  so far).

## Open questions / later work

- Upper 32 KB of SRAM and the 0xA0004000-0xA0007FFF range remain untested.
- Role of RB9, RA4, RB4, RB15, U2.
- Direct-connect low-speed devices (only low-speed behind a hub is handled).
- Report-protocol HID parsing for devices without a boot interface (M3).
- Removing the bring-up LED diagnostics once M3/M4 stabilizes behavior.
