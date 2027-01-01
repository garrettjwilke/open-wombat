#ifndef APP_SETTINGS_H
#define APP_SETTINGS_H

#include <stdint.h>

#include "app/usb_to_adb.h"

/* Compile-time defaults used when no valid saved blob exists. */
#ifndef SETTINGS_DEFAULT_RIGHT_CLICK_MODE
#define SETTINGS_DEFAULT_RIGHT_CLICK_MODE APP_RIGHT_CLICK_CTRL_LEFT
#endif
#ifndef SETTINGS_DEFAULT_MOUSE_SCALE
#define SETTINGS_DEFAULT_MOUSE_SCALE 1
#endif
#ifndef SETTINGS_DEFAULT_SCROLL_MODE
#define SETTINGS_DEFAULT_SCROLL_MODE APP_SCROLL_ARROWS
#endif
#ifndef SETTINGS_DEFAULT_HOST_CONFIGURED
#define SETTINGS_DEFAULT_HOST_CONFIGURED 0
#endif

typedef struct {
    uint8_t right_click_mode;
    uint8_t mouse_scale;
    uint8_t scroll_mode;
    uint8_t host_configured;
} settings_t;

void settings_defaults(settings_t *s);

/* Returns 1 if a valid saved blob was loaded, 0 if defaults were used. */
int settings_load(settings_t *s);

/* Erase + program the settings page. Returns 0 on success. */
int settings_save(const settings_t *s);

/* Load/save the game controller profile store from the second KB page. */
int settings_load_profiles(void);
int settings_save_profiles(void);

#endif
