#ifndef SETTINGS_FLASH_H
#define SETTINGS_FLASH_H

#include <stdbool.h>
#include <stdint.h>

/* Access only the reserved journal page. The caller verifies ownership
 * before reusing it for a factory reset. */
enum {
    SETTINGS_FLASH_PAGE_BASE = 0x0807E000u,
    SETTINGS_FLASH_PAGE_BYTES = 2048u,
    SETTINGS_FLASH_PAGE_END = SETTINGS_FLASH_PAGE_BASE + SETTINGS_FLASH_PAGE_BYTES
};

bool settings_flash_read_halfword(uint32_t address, uint16_t *value);
bool settings_flash_page_is_blank(void);
bool settings_flash_erase_page(void);

/* Programs one aligned, erased halfword in the dedicated page. A second
 * program of that halfword is rejected, even if it would only clear bits.
 * Returns false on busy/error timeout, protection error or failed readback. */
bool settings_flash_program_halfword(uint32_t address, uint16_t value);

#endif
