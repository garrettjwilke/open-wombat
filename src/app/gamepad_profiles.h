#ifndef APP_GAMEPAD_PROFILES_H
#define APP_GAMEPAD_PROFILES_H

#include <stdint.h>

#define GP_PROFILE_NAME_LEN   16
#define GP_PROFILE_KEY_NONE   0xFFu

/* Logical gamepad controls in profile key-map order. */
enum {
    GP_KEY_UP = 0,
    GP_KEY_DOWN,
    GP_KEY_LEFT,
    GP_KEY_RIGHT,
    GP_KEY_WEST,      /* Square / X */
    GP_KEY_SOUTH,     /* Cross / A */
    GP_KEY_EAST,      /* Circle / B */
    GP_KEY_NORTH,     /* Triangle / Y */
    GP_KEY_L1,
    GP_KEY_R1,
    GP_KEY_L2,
    GP_KEY_R2,
    GP_KEY_SELECT,
    GP_KEY_START,
    GP_KEY_L3,
    GP_KEY_R3,
    GP_KEY_RSTICK_UP,
    GP_KEY_RSTICK_DOWN,
    GP_KEY_RSTICK_LEFT,
    GP_KEY_RSTICK_RIGHT,
    GP_KEY_COUNT
};

#define GP_MAX_BUILTINS       2
#define GP_MAX_CUSTOM         8
#define GP_MAX_PROFILES       (GP_MAX_BUILTINS + GP_MAX_CUSTOM)
#define GP_PROFILE_RECORD_SIZE 40

typedef struct __attribute__((packed)) {
    char name[GP_PROFILE_NAME_LEN];
    uint8_t keys[GP_KEY_COUNT];
    uint8_t reserved[GP_PROFILE_RECORD_SIZE - GP_PROFILE_NAME_LEN - GP_KEY_COUNT];
} gp_profile_t;

typedef char gp_profile_size_check[(sizeof(gp_profile_t) == GP_PROFILE_RECORD_SIZE) ? 1 : -1];

#define GP_STORE_MAGIC   0x4F575032u  /* "OWP2" style */
#define GP_STORE_VERSION 3u
#define GP_STORE_VERSION_V2 2u
#define GP_STORE_PHYS    0x1D03FC00u
#define GP_STORE_VIRT    0x9D03FC00u
#define GP_STORE_SIZE    416
#define GP_STORE_SIZE_V2 336
#define GP_PROFILE_READ_MAGIC 0xA5u

/* RAM state: built-in profiles 0..3 always exist, custom records follow. */
void gp_profiles_init(void);

int gp_profiles_custom_count(void);
int gp_profiles_total_count(void);
int gp_profiles_active(void);
int gp_profiles_is_builtin(int id);
const char *gp_profile_name(int id);
int gp_profile_get_record(int id, gp_profile_t *out);
int gp_profile_get_keys(int id, uint8_t out[GP_KEY_COUNT]);
int gp_profiles_set_active(int id);

/* Dirty flag for the main loop to persist the profile page. */
int gp_profiles_take_dirty(void);
void gp_profiles_mark_dirty(void);

/* ADB host mailbox: write a full 40-byte record in 2-byte chunks. Returns 1
 * when complete, 0 if more data is needed, -1 on error.
 * write_begin uses a custom slot (v2 / v3 cmd 3). write_begin_id uses a
 * profile id so built-ins 0..1 can be remapped like custom profiles. */
int gp_profiles_write_begin(int slot);
int gp_profiles_write_begin_id(int id);
int gp_profiles_write_active(void);
int gp_profiles_write_data(const uint8_t *data, int len);
void gp_profiles_write_abort(void);
uint8_t gp_profiles_generation(void);
void gp_profiles_bump_generation(void);

/* ADB host mailbox: read a profile record 2 bytes at a time. */
int gp_profiles_read_begin(int id);
int gp_profiles_summary_begin(void);
int gp_profiles_response_pending(void);
int gp_profiles_read_next(uint8_t out[2]);
void gp_profiles_clear_response(void);

/* Flash blob helpers; pure memory validation/serialization.
 * Version 3 stores the two built-in records plus up to eight custom records. */
int gp_profiles_build_blob(uint8_t *out, int cap);
int gp_profiles_load_blob(const uint8_t *data, int len);

#endif
