#ifndef PIC32_FLASH_H
#define PIC32_FLASH_H

#include <stdint.h>

/* Physical flash address (0x1D000000..0x1D03FFFF). PIC32MX1xx/2xx:
 * page erase = 1 KB, word program = 4 bytes. */
int flash_erase_page(uint32_t phys_addr);
int flash_write_word(uint32_t phys_addr, uint32_t data);

#endif
