/*
 * open-wombat startup for the PIC32MX270F256B.
 *
 * The stock bootloader jumps to 0x9D007A00 with the clock already configured.
 * This code follows the same CP0 setup as the stock startup (EBase, IntCtl
 * vector spacing, Cause.IV, Status cacheable-kseg0 bit, clear BEV), sets up
 * the stack, copies .data, clears .bss, and calls main().
 *
 * CP0 register numbers:
 *   9  Count       11 Compare      12 Status      13 Cause
 *   12 IntCtl (sel 1)              15 EBase (sel 1)  16 Config
 */

    .set noreorder
    .set noat

    /* Trampoline at 0x9D007000 in case the bootloader enters there. */
    .section .entry, "ax", @progbits
    .globl _entry
_entry:
    j _reset
    nop
    .size _entry, . - _entry

    .section .vectors, "ax", @progbits
    .globl _general_exception
    .type _general_exception, @function
_general_exception:
    j _default_handler
    nop
    .size _general_exception, . - _general_exception

    .section .text.start, "ax", @progbits
    .globl _reset
    .type _reset, @function
_reset:
    /* Very early beacon: drive RB7 (LED A) low before touching the stack or
     * CP0 setup. If the board ever hangs in startup, LED A still lights. */
    lui   $t0, 0xbf88
    addiu $t1, $zero, 0x80
    sw    $t1, 0x6104($t0)      /* ANSELBCLR: RB7 digital */
    sw    $t1, 0x6134($t0)      /* LATBCLR: RB7 low */
    sw    $t1, 0x6114($t0)      /* TRISBCLR: RB7 output */

    /* Stack grows down from _stack_top; gp set for completeness (-G0). */
    lui   $gp, %hi(_gp)
    addiu $gp, $gp, %lo(_gp)
    lui   $sp, %hi(_stack_top)
    addiu $sp, $sp, %lo(_stack_top)

    /* Clear Count and Compare, as the stock startup does. */
    mtc0  $zero, $9
    li    $t2, -1
    mtc0  $t2, $11

    /* Set Status.BEV while programming EBase and the vector configuration. */
    li    $t0, 0x00400000
    mfc0  $t2, $12
    or    $t2, $t2, $t0
    mtc0  $t2, $12

    /* EBase = 0x9D007000: general exception at +0x180, IRQs at +0x200. */
    lui   $t1, %hi(0x9D007000)
    addiu $t1, $t1, %lo(0x9D007000)
    ehb
    mtc0  $t1, $15, 1

    /* IntCtl.VS = 1 (0x20 byte vector spacing), matching the stock image. */
    li    $t1, 1
    li    $t2, 0
    ins   $t2, $t1, 5, 5
    mtc0  $t2, $12, 1

    /* Cause.IV = 1: use the interrupt vector table at EBase + 0x200. */
    li    $t1, 0x00800000
    mtc0  $t1, $13

    /* Status: keep consistent with stock startup (cacheable kseg0 flag). */
    mfc0  $t0, $16
    ext   $t1, $t0, 22, 1
    sll   $t1, $t1, 17
    mfc0  $t0, $12
    li    $t3, 0x00580000
    and   $t0, $t0, $t3
    or    $t0, $t1, $t0
    mtc0  $t0, $12
    ehb

    /* Clear BEV. Interrupts stay disabled (Status.IE is not set). */
    mfc0  $t0, $12
    li    $t3, 0xFFBFFFFF
    and   $t0, $t0, $t3
    mtc0  $t0, $12
    ehb

    /* Zero .bss. */
    lui   $t0, %hi(_bss_start)
    addiu $t0, $t0, %lo(_bss_start)
    lui   $t1, %hi(_bss_end)
    addiu $t1, $t1, %lo(_bss_end)
1:
    sltu  $t2, $t0, $t1
    beq   $t2, $zero, 2f
    nop
    sb    $zero, 0($t0)
    addiu $t0, $t0, 1
    b     1b
    nop
2:

    /* Zero .bss.hi (above the USB BDT). */
    lui   $t0, %hi(_bss_hi_start)
    addiu $t0, $t0, %lo(_bss_hi_start)
    lui   $t1, %hi(_bss_hi_end)
    addiu $t1, $t1, %lo(_bss_hi_end)
21:
    sltu  $t2, $t0, $t1
    beq   $t2, $zero, 22f
    nop
    sb    $zero, 0($t0)
    addiu $t0, $t0, 1
    b     21b
    nop
22:

    /* Copy .data from its flash load address to RAM. */
    lui   $t0, %hi(_data_lma)
    addiu $t0, $t0, %lo(_data_lma)
    lui   $t1, %hi(_data_start)
    addiu $t1, $t1, %lo(_data_start)
    lui   $t2, %hi(_data_end)
    addiu $t2, $t2, %lo(_data_end)
3:
    sltu  $t3, $t1, $t2
    beq   $t3, $zero, 4f
    nop
    lbu   $t4, 0($t0)
    sb    $t4, 0($t1)
    addiu $t0, $t0, 1
    addiu $t1, $t1, 1
    b     3b
    nop
4:

    jal   main
    nop
5:
    b     5b
    nop
    .size _reset, . - _reset

    .section .text
    .globl _default_handler
    .type _default_handler, @function
_default_handler:
    b     _default_handler
    nop
    .size _default_handler, . - _default_handler
