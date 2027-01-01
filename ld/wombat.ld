/* open-wombat application linker script (PIC32MX270F256B)
 *
 * The stock Wombat bootloader owns 0x1D000000-0x1D006FFF and the saved
 * settings occupy 0x1D03F800-0x1D03FFFF. The application may use
 * 0x1D007000-0x1D03F7FF (231,424 bytes).
 *
 * Addresses here are in the cached kseg0 window (0x9Dxxxxxx). The HEX
 * converter clears the top three address bits to produce the physical
 * 0x1Dxxxxxx addresses used by the bootloader.
 */

OUTPUT_FORMAT("elf32-tradlittlemips")
OUTPUT_ARCH(mips)
ENTRY(_reset)

MEMORY
{
    app (rx)  : ORIGIN = 0x9D007000, LENGTH = 0x38800
    /* Stay inside the first 16 KB of SRAM for data/bss/stack, matching the
     * stock firmware's stack top (0xA0003FF0). Memory above this is not used
     * until its usability on the board is confirmed. */
    ram (rwx) : ORIGIN = 0xA0000000, LENGTH = 0x4000
}

SECTIONS
{
    /* Entry trampoline at the start of the application window. The stock
     * image leaves this erased and relies on the bootloader jumping to
     * 0x9D007A00; the trampoline costs 8 bytes and also covers a jump to
     * the window start. */
    .entry 0x9D007000 :
    {
        KEEP(*(.entry))
    } > app

    /* General exception vector (EBase + 0x180), as used by the stock app. */
    .vectors 0x9D007180 :
    {
        KEEP(*(.vectors))
    } > app

    /* The bootloader enters the application at 0x9D007A00. */
    .text 0x9D007A00 :
    {
        KEEP(*(.text.start))
        *(.text .text.*)
        *(.rodata .rodata.*)
        . = ALIGN(4);
    } > app

    .data :
    {
        _data_start = .;
        *(.data .data.*)
        *(.sdata .sdata.*)
        . = ALIGN(4);
        _data_end = .;
    } > ram AT > app
    _data_lma = LOADADDR(.data);

    .bss (NOLOAD) :
    {
        _bss_start = .;
        *(.bss .bss.*)
        *(COMMON)
        . = ALIGN(4);
        _bss_end = .;
    } > ram

    _stack_top = 0xA0003FF0;        /* same as the stock firmware */
    _gp        = 0xA0003FE0;

    /* The USB host driver keeps its buffer descriptor table at physical
     * 0x0800 (virtual 0xA0000800, 512 bytes), like the stock firmware.
     * Data/bss must stay below it. */
    ASSERT(_bss_end <= 0xA0000800, "data/bss overlap the USB BDT at 0xA0000800")

    /* A small second region above the BDT for profile/mailbox buffers,
     * leaving the stack (top 0xA0003FF0) at least 8 KB of headroom. */
    .bss.hi 0xA0000A00 (NOLOAD) :
    {
        _bss_hi_start = .;
        *(.bsshi .bsshi.*)
        . = ALIGN(4);
        _bss_hi_end = .;
    } > ram
    ASSERT(_bss_hi_end <= 0xA0002000, "high bss overlaps the stack headroom")

    /DISCARD/ :
    {
        *(.got) *(.got.*)          /* lld emits an unused MIPS GOT stub */
        *(.MIPS.abiflags)
        *(.reginfo)
        *(.pdr)
        *(.comment)
        *(.note*)
    }
}
