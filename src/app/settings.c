/*
 * open-wombat saved settings in the last 2 KB of program flash.
 *
 * We use the first 1 KB page of the stock preferences area:
 *   physical 0x1D03F800 (cached virtual 0x9D03F800), erased state 0xFF.
 *
 * Layout (16 bytes, little endian):
 *   0  magic   0x4F574234 ("OWB4" little endian)
 *   4  version 3
 *   6  size    16
 *   8  right_click_mode (0 Ctrl+left, 1 real right button)
 *   9  mouse_scale (1..16)
 *   10 scroll_mode (0 arrow keys, 1 true wheel extension)
 *   11 host_configured (1 once a smart host configured the wheel extension)
 *   12 crc32 over bytes 0..11
 *
 * Version 1 and 2 blobs still load. Version 1 had no scroll_mode or
 * host_configured (both take defaults); version 2 had byte 11 reserved.
 */

#include <stddef.h>
#include <stdint.h>

#include "app/settings.h"
#include "pic32/flash.h"
#include "app/gamepad_profiles.h"

#define SETTINGS_MAGIC         0x4F574234u
#define SETTINGS_VERSION       3u
#define SETTINGS_VERSION_V2    2u
#define SETTINGS_VERSION_V1    1u
#define SETTINGS_PHYS    0x1D03F800u
#define SETTINGS_VIRT    0x9D03F800u

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t version;
    uint16_t size;
    uint8_t right_click_mode;
    uint8_t mouse_scale;
    uint8_t scroll_mode;
    uint8_t host_configured;
    uint32_t crc32;
} settings_blob_t;

typedef char settings_blob_size_check[(sizeof(settings_blob_t) == 16) ? 1 : -1];

static uint32_t crc32(const uint8_t *p, int n)
{
    uint32_t crc = 0xFFFFFFFFu;

    for (int i = 0; i < n; i++) {
        crc ^= p[i];
        for (int b = 0; b < 8; b++) {
            if (crc & 1u)
                crc = (crc >> 1) ^ 0xEDB88320u;
            else
                crc >>= 1;
        }
    }
    return ~crc;
}

void settings_defaults(settings_t *s)
{
    s->right_click_mode = SETTINGS_DEFAULT_RIGHT_CLICK_MODE;
    s->mouse_scale = SETTINGS_DEFAULT_MOUSE_SCALE;
    s->scroll_mode = SETTINGS_DEFAULT_SCROLL_MODE;
    s->host_configured = SETTINGS_DEFAULT_HOST_CONFIGURED;
}

int settings_load(settings_t *s)
{
    const settings_blob_t *b = (const settings_blob_t *)SETTINGS_VIRT;

    settings_defaults(s);
    if (b->magic != SETTINGS_MAGIC)
        return 0;
    if (b->size != sizeof(settings_blob_t))
        return 0;
    if (b->version != SETTINGS_VERSION &&
        b->version != SETTINGS_VERSION_V2 &&
        b->version != SETTINGS_VERSION_V1)
        return 0;
    if (b->crc32 != crc32((const uint8_t *)b, 12))
        return 0;
    if (b->right_click_mode > APP_RIGHT_CLICK_REAL)
        return 0;
    if (b->mouse_scale < 1 || b->mouse_scale > 16)
        return 0;
    if (b->version >= SETTINGS_VERSION_V2 && b->scroll_mode > APP_SCROLL_WHEEL)
        return 0;
    if (b->version >= SETTINGS_VERSION && b->host_configured > 1)
        return 0;

    s->right_click_mode = b->right_click_mode;
    s->mouse_scale = b->mouse_scale;
    if (b->version >= SETTINGS_VERSION_V2)
        s->scroll_mode = b->scroll_mode;
    if (b->version >= SETTINGS_VERSION)
        s->host_configured = b->host_configured;
    return 1;
}

int settings_save(const settings_t *s)
{
    settings_blob_t blob;

    if (s->right_click_mode > APP_RIGHT_CLICK_REAL)
        return -1;
    if (s->mouse_scale < 1 || s->mouse_scale > 16)
        return -1;
    if (s->scroll_mode > APP_SCROLL_WHEEL)
        return -1;
    if (s->host_configured > 1)
        return -1;

    blob.magic = SETTINGS_MAGIC;
    blob.version = SETTINGS_VERSION;
    blob.size = sizeof(settings_blob_t);
    blob.right_click_mode = s->right_click_mode;
    blob.mouse_scale = s->mouse_scale;
    blob.scroll_mode = s->scroll_mode;
    blob.host_configured = s->host_configured;
    blob.crc32 = crc32((const uint8_t *)&blob, 12);

    if (flash_erase_page(SETTINGS_PHYS) != 0)
        return -1;

    const uint32_t *words = (const uint32_t *)&blob;
    for (uint32_t i = 0; i < sizeof(blob) / 4u; i++) {
        if (flash_write_word(SETTINGS_PHYS + i * 4u, words[i]) != 0)
            return -1;
    }

    const uint32_t *check = (const uint32_t *)SETTINGS_VIRT;
    for (uint32_t i = 0; i < sizeof(blob) / 4u; i++) {
        if (check[i] != words[i])
            return -1;
    }
    return 0;
}


int settings_load_profiles(void)
{
    const uint8_t *page = (const uint8_t *)GP_STORE_VIRT;
    return gp_profiles_load_blob(page, GP_STORE_SIZE);
}

int settings_save_profiles(void)
{
    uint8_t blob[GP_STORE_SIZE];
    if (gp_profiles_build_blob(blob, (int)sizeof(blob)) != GP_STORE_SIZE)
        return -1;
    if (flash_erase_page(GP_STORE_PHYS) != 0)
        return -1;
    const uint32_t *words = (const uint32_t *)blob;
    for (uint32_t i = 0; i < GP_STORE_SIZE / 4u; i++) {
        if (flash_write_word(GP_STORE_PHYS + i * 4u, words[i]) != 0)
            return -1;
    }
    const uint32_t *check = (const uint32_t *)GP_STORE_VIRT;
    for (uint32_t i = 0; i < GP_STORE_SIZE / 4u; i++) {
        if (check[i] != words[i])
            return -1;
    }
    return 0;
}
