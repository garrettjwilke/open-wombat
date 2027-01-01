/*
 * Persistent game controller profiles for open-wombat.
 *
 * Built-in profiles 0..1 (Arrows, WASD) start from compile-time defaults and
 * can be remapped like custom profiles. Up to eight custom profiles plus the
 * two built-ins are stored in the second KB page of the settings area as a
 * 416-byte magic/version/CRC blob. Each record is a 16-byte name plus 20
 * keyboard mappings (ADB keycodes, 0xFF = unmapped) and 4 reserved bytes.
 */

#include <stddef.h>
#include <stdint.h>

#include "app/gamepad_profiles.h"

extern void *memcpy(void *dst, const void *src, size_t n);
extern void *memset(void *dst, int c, size_t n);

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t version;
    uint16_t size;
    uint8_t custom_count;
    uint8_t active;
    uint8_t reserved[2];
    gp_profile_t recs[GP_MAX_CUSTOM];
    uint32_t crc32;
} gp_store_blob_v2_t;

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t version;
    uint16_t size;
    uint8_t custom_count;
    uint8_t active;
    uint8_t reserved[2];
    gp_profile_t builtins[GP_MAX_BUILTINS];
    gp_profile_t recs[GP_MAX_CUSTOM];
    uint32_t crc32;
} gp_store_blob_t;

typedef char gp_store_v2_size_check[(sizeof(gp_store_blob_v2_t) == GP_STORE_SIZE_V2) ? 1 : -1];
typedef char gp_store_size_check[(sizeof(gp_store_blob_t) == GP_STORE_SIZE) ? 1 : -1];

#define NONE GP_PROFILE_KEY_NONE

#ifdef __mips__
#define GP_HI_BSS __attribute__((section(".bsshi")))
#else
#define GP_HI_BSS
#endif

static const gp_profile_t builtin_defaults[GP_MAX_BUILTINS] = {
    { "Arrows", {
        /* up down left right */
        0x3E, 0x3D, 0x3B, 0x3C,
        /* west south east north: Square A, Cross Z, Circle X, Triangle S */
        0x00, 0x06, 0x07, 0x01,
        /* L1 R1 L2 R2 select start L3 R3 */
        0x0C, 0x0D, NONE, 0x30, 0x35, 0x24, NONE, NONE,
        /* right stick directions */
        NONE, NONE, NONE, NONE
      }, { 0, 0, 0, 0 } },
    { "WASD", {
        0x0D, 0x01, 0x00, 0x02,
        /* Square J, Cross N, Circle M, Triangle K */
        0x26, 0x2D, 0x2E, 0x28,
        0x20, 0x22, NONE, 0x30, 0x35, 0x24, NONE, NONE,
        NONE, NONE, NONE, NONE
      }, { 0, 0, 0, 0 } },
};
static gp_profile_t builtins[GP_MAX_BUILTINS] GP_HI_BSS;
static gp_profile_t custom[GP_MAX_CUSTOM] GP_HI_BSS;
static uint8_t custom_count;
static uint8_t active_id;
static uint8_t dirty;
static uint8_t generation;

static uint8_t write_active;
static uint8_t write_slot;
static uint8_t write_builtin;
static uint8_t write_off;
static gp_profile_t write_buf GP_HI_BSS;

static uint8_t resp_active;
static uint8_t resp_off;
static uint8_t resp_len;
static uint8_t resp_buf[GP_PROFILE_RECORD_SIZE + 2] GP_HI_BSS;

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

static void zero_profile(gp_profile_t *p)
{
    memset(p, 0, sizeof(*p));
    for (int i = 0; i < GP_KEY_COUNT; i++)
        p->keys[i] = GP_PROFILE_KEY_NONE;
}

static uint32_t profile_checksum(const gp_profile_t *p)
{
    const uint8_t *b = (const uint8_t *)p;
    uint32_t h = 2166136261u;
    for (int i = 0; i < GP_PROFILE_NAME_LEN + GP_KEY_COUNT; i++) {
        h ^= b[i];
        h *= 16777619u;
    }
    return h;
}

static void stamp_checksum(gp_profile_t *p)
{
    uint32_t h = profile_checksum(p);
    p->reserved[0] = (uint8_t)(h & 0xFFu);
    p->reserved[1] = (uint8_t)((h >> 8) & 0xFFu);
    p->reserved[2] = (uint8_t)((h >> 16) & 0xFFu);
    p->reserved[3] = (uint8_t)((h >> 24) & 0xFFu);
}

static void load_builtin_defaults(void)
{
    for (int i = 0; i < GP_MAX_BUILTINS; i++) {
        builtins[i] = builtin_defaults[i];
        stamp_checksum(&builtins[i]);
    }
}

void gp_profiles_init(void)
{
    load_builtin_defaults();
    custom_count = 0;
    active_id = 0;
    dirty = 0;
    write_active = 0;
    write_builtin = 0;
    write_off = 0;
    gp_profiles_clear_response();
}

uint8_t gp_profiles_generation(void)
{
    return generation;
}

void gp_profiles_bump_generation(void)
{
    generation++;
}

int gp_profiles_custom_count(void)
{
    return custom_count;
}

int gp_profiles_total_count(void)
{
    return GP_MAX_BUILTINS + custom_count;
}

int gp_profiles_active(void)
{
    return active_id;
}

int gp_profiles_is_builtin(int id)
{
    return id >= 0 && id < GP_MAX_BUILTINS;
}

const char *gp_profile_name(int id)
{
    if (id >= 0 && id < GP_MAX_BUILTINS)
        return builtins[id].name;
    if (id >= GP_MAX_BUILTINS && id < GP_MAX_BUILTINS + custom_count)
        return custom[id - GP_MAX_BUILTINS].name;
    return "";
}

int gp_profile_get_record(int id, gp_profile_t *out)
{
    if (!out)
        return -1;
    if (id >= 0 && id < GP_MAX_BUILTINS) {
        *out = builtins[id];
        return 0;
    }
    if (id >= GP_MAX_BUILTINS && id < GP_MAX_BUILTINS + custom_count) {
        *out = custom[id - GP_MAX_BUILTINS];
        return 0;
    }
    return -1;
}

int gp_profile_get_keys(int id, uint8_t out[GP_KEY_COUNT])
{
    gp_profile_t p;
    if (!out || gp_profile_get_record(id, &p) != 0)
        return -1;
    for (int i = 0; i < GP_KEY_COUNT; i++)
        out[i] = p.keys[i];
    return 0;
}

int gp_profiles_set_active(int id)
{
    if (id < 0 || id >= GP_MAX_BUILTINS + custom_count)
        return -1;
    if (active_id != (uint8_t)id) {
        active_id = (uint8_t)id;
        gp_profiles_bump_generation();
    }
    return 0;
}

int gp_profiles_take_dirty(void)
{
    int d = dirty ? 1 : 0;
    dirty = 0;
    return d;
}

void gp_profiles_mark_dirty(void)
{
    dirty = 1;
}

int gp_profiles_write_active(void)
{
    return write_active ? 1 : 0;
}

void gp_profiles_write_abort(void)
{
    write_active = 0;
    write_builtin = 0;
    write_off = 0;
}

int gp_profiles_write_begin(int slot)
{
    if (slot < 0 || slot > custom_count || slot >= GP_MAX_CUSTOM)
        return -1;
    gp_profiles_clear_response();
    if (slot < custom_count) {
        write_buf = custom[slot];
    } else {
        zero_profile(&write_buf);
    }
    write_slot = (uint8_t)slot;
    write_builtin = 0;
    write_off = 0;
    write_active = 1;
    return 0;
}

int gp_profiles_write_begin_id(int id)
{
    if (id >= 0 && id < GP_MAX_BUILTINS) {
        gp_profiles_clear_response();
        write_buf = builtins[id];
        write_slot = (uint8_t)id;
        write_builtin = 1;
        write_off = 0;
        write_active = 1;
        return 0;
    }
    return gp_profiles_write_begin(id - GP_MAX_BUILTINS);
}

static uint32_t profile_stored_checksum(const gp_profile_t *p)
{
    return (uint32_t)p->reserved[0] |
           ((uint32_t)p->reserved[1] << 8) |
           ((uint32_t)p->reserved[2] << 16) |
           ((uint32_t)p->reserved[3] << 24);
}

static int validate_profile(gp_profile_t *p)
{
    p->name[GP_PROFILE_NAME_LEN - 1] = '\0';
    for (int i = 0; i < GP_KEY_COUNT; i++) {
        if (p->keys[i] >= 0x80u && p->keys[i] != GP_PROFILE_KEY_NONE)
            p->keys[i] = GP_PROFILE_KEY_NONE;
    }
    return profile_stored_checksum(p) == profile_checksum(p) ? 0 : -1;
}

int gp_profiles_write_data(const uint8_t *data, int len)
{
    if (!write_active || !data || (len != 2 && len != 6))
        return -1;
    if (write_off + len > GP_PROFILE_RECORD_SIZE)
        len = GP_PROFILE_RECORD_SIZE - write_off;
    if (len <= 0)
        return -1;
    uint8_t *dst = (uint8_t *)&write_buf;
    for (int i = 0; i < len; i++)
        dst[write_off + i] = data[i];
    write_off = (uint8_t)(write_off + len);
    if (write_off < GP_PROFILE_RECORD_SIZE)
        return 0;

    if (validate_profile(&write_buf) != 0) {
        write_active = 0;
        return -1;
    }
    if (write_builtin) {
        if (write_slot >= GP_MAX_BUILTINS) {
            write_active = 0;
            return -1;
        }
        builtins[write_slot] = write_buf;
    } else if (write_slot < custom_count) {
        custom[write_slot] = write_buf;
    } else if (custom_count < GP_MAX_CUSTOM) {
        custom[custom_count++] = write_buf;
    } else {
        write_active = 0;
        return -1;
    }
    write_active = 0;
    dirty = 1;
    gp_profiles_bump_generation();
    return 1;
}

int gp_profiles_read_begin(int id)
{
    gp_profile_t p;
    if (gp_profile_get_record(id, &p) != 0)
        return -1;
    resp_buf[0] = GP_PROFILE_READ_MAGIC;
    resp_buf[1] = GP_PROFILE_RECORD_SIZE;
    memcpy(resp_buf + 2, &p, GP_PROFILE_RECORD_SIZE);
    resp_off = 0;
    resp_len = GP_PROFILE_RECORD_SIZE + 2;
    resp_active = 1;
    return 0;
}

int gp_profiles_summary_begin(void)
{
    resp_buf[0] = custom_count;
    resp_buf[1] = active_id;
    resp_off = 0;
    resp_len = 2;
    resp_active = 1;
    return 0;
}

int gp_profiles_response_pending(void)
{
    return resp_active ? 1 : 0;
}

int gp_profiles_read_next(uint8_t out[2])
{
    if (!resp_active || !out)
        return 0;
    out[0] = resp_off < resp_len ? resp_buf[resp_off] : 0;
    out[1] = (resp_off + 1) < resp_len ? resp_buf[resp_off + 1] : 0;
    resp_off = (uint8_t)(resp_off + 2);
    if (resp_off >= resp_len)
        resp_active = 0;
    return 1;
}

void gp_profiles_clear_response(void)
{
    resp_active = 0;
    resp_off = 0;
    resp_len = 0;
}

int gp_profiles_build_blob(uint8_t *out, int cap)
{
    if (!out || cap < GP_STORE_SIZE)
        return -1;
    gp_store_blob_t *b = (gp_store_blob_t *)out;
    memset(b, 0, sizeof(*b));
    b->magic = GP_STORE_MAGIC;
    b->version = GP_STORE_VERSION;
    b->size = GP_STORE_SIZE;
    b->custom_count = custom_count;
    b->active = active_id;
    for (int i = 0; i < GP_MAX_BUILTINS; i++)
        b->builtins[i] = builtins[i];
    for (int i = 0; i < custom_count; i++)
        b->recs[i] = custom[i];
    b->crc32 = crc32((const uint8_t *)b, GP_STORE_SIZE - 4);
    return GP_STORE_SIZE;
}

static int load_custom_records(const gp_profile_t *recs, uint8_t count)
{
    if (count > GP_MAX_CUSTOM)
        return 0;
    for (int i = 0; i < count; i++) {
        gp_profile_t p = recs[i];
        if (p.name[GP_PROFILE_NAME_LEN - 1] != '\0')
            return 0;
        for (int k = 0; k < GP_KEY_COUNT; k++) {
            if (p.keys[k] >= 0x80u && p.keys[k] != GP_PROFILE_KEY_NONE)
                return 0;
        }
        if (validate_profile(&p) != 0)
            return 0;
        custom[i] = p;
    }
    custom_count = count;
    return 1;
}

static int migrate_active(uint8_t active, uint8_t count)
{
    if (active < GP_MAX_BUILTINS + count)
        return active;
    /* Migrate old blobs that had 4 built-ins: custom ids started at 4. */
    if (count > 0 && active >= 4 && active < 4 + count)
        return GP_MAX_BUILTINS + (active - 4);
    if (active == 2 || active == 3)
        return 0;
    return -1;
}

int gp_profiles_load_blob(const uint8_t *data, int len)
{
    gp_profiles_init();
    if (!data || len < GP_STORE_SIZE_V2)
        return 0;
    if (data[0] != (uint8_t)(GP_STORE_MAGIC & 0xFFu) ||
        data[1] != (uint8_t)((GP_STORE_MAGIC >> 8) & 0xFFu) ||
        data[2] != (uint8_t)((GP_STORE_MAGIC >> 16) & 0xFFu) ||
        data[3] != (uint8_t)((GP_STORE_MAGIC >> 24) & 0xFFu))
        return 0;

    {
        uint16_t version = (uint16_t)data[4] | ((uint16_t)data[5] << 8);
        uint16_t size = (uint16_t)data[6] | ((uint16_t)data[7] << 8);
        if (version == GP_STORE_VERSION_V2 && size == GP_STORE_SIZE_V2) {
            const gp_store_blob_v2_t *b = (const gp_store_blob_v2_t *)data;
            int active;
            if (len < GP_STORE_SIZE_V2)
                return 0;
            if (b->crc32 != crc32(data, GP_STORE_SIZE_V2 - 4))
                return 0;
            active = migrate_active(b->active, b->custom_count);
            if (active < 0)
                return 0;
            if (!load_custom_records(b->recs, b->custom_count))
                return 0;
            active_id = (uint8_t)active;
            return 1;
        }
        if (version != GP_STORE_VERSION || size != GP_STORE_SIZE ||
            len < GP_STORE_SIZE)
            return 0;
    }

    {
        const gp_store_blob_t *b = (const gp_store_blob_t *)data;
        int active;
        if (b->crc32 != crc32(data, GP_STORE_SIZE - 4))
            return 0;
        active = migrate_active(b->active, b->custom_count);
        if (active < 0)
            return 0;
        for (int i = 0; i < GP_MAX_BUILTINS; i++) {
            gp_profile_t p = b->builtins[i];
            if (p.name[GP_PROFILE_NAME_LEN - 1] != '\0')
                return 0;
            if (validate_profile(&p) != 0)
                return 0;
            builtins[i] = p;
        }
        if (!load_custom_records(b->recs, b->custom_count))
            return 0;
        active_id = (uint8_t)active;
        return 1;
    }
}
