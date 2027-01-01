/*
 * PIC32MX270F256B program flash erase/word-program.
 *
 * Follows the sequence used by the stock firmware (FUN_9d025be4):
 *   NVMCON = WREN | NVMOP; short LVD startup delay;
 *   NVMKEY = 0xAA996655; NVMKEY = 0x556699AA;
 *   NVMCONSET = WR; wait for WR clear; NVMCONCLR = WREN; check WRERR/LVDERR.
 *
 * The firmware runs with interrupts disabled and does not use DMA, so no
 * extra masking is needed here.
 */

#include "pic32/flash.h"
#include "adb/adb_device.h"

#define NVMCON    (*(volatile uint32_t *)0xBF80F400u)
#define NVMCONCLR (*(volatile uint32_t *)0xBF80F404u)
#define NVMCONSET (*(volatile uint32_t *)0xBF80F408u)
#define NVMKEY    (*(volatile uint32_t *)0xBF80F410u)
#define NVMADDR   (*(volatile uint32_t *)0xBF80F420u)
#define NVMDATA   (*(volatile uint32_t *)0xBF80F430u)

#define NVMCON_WR     0x8000u
#define NVMCON_WREN   0x4000u
#define NVMCON_ERR    0x3000u

#define NVMOP_WORD_PROGRAM 0x1u
#define NVMOP_PAGE_ERASE   0x4u

#define FLASH_START 0x1D000000u
#define FLASH_END   0x1D040000u

static int nvm_unlock(uint32_t op)
{
    NVMCON = NVMCON_WREN | (op & 0x0Fu);

    /* LVD startup delay (>= 6 us; stock waits ~12 us). */
    for (volatile uint32_t i = 0; i < 300u; i++) {
    }

    NVMKEY = 0xAA996655u;
    NVMKEY = 0x556699AAu;
    NVMCONSET = NVMCON_WR;

    while (NVMCON & NVMCON_WR) {
        /* Keep answering the Mac while the flash controller is busy. */
        adb_device_poll();
    }

    NVMCONCLR = NVMCON_WREN;

    return (NVMCON & NVMCON_ERR) ? -1 : 0;
}

int flash_erase_page(uint32_t phys_addr)
{
    phys_addr &= 0x1FFFFFFFu;
    if (phys_addr < FLASH_START || phys_addr >= FLASH_END)
        return -1;
    if (phys_addr & 0x3FFu)
        return -1;
    NVMADDR = phys_addr;
    return nvm_unlock(NVMOP_PAGE_ERASE);
}

int flash_write_word(uint32_t phys_addr, uint32_t data)
{
    phys_addr &= 0x1FFFFFFFu;
    if (phys_addr < FLASH_START || phys_addr >= FLASH_END)
        return -1;
    if (phys_addr & 3u)
        return -1;
    NVMADDR = phys_addr;
    NVMDATA = data;
    return nvm_unlock(NVMOP_WORD_PROGRAM);
}
