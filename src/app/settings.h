#ifndef APP_SETTINGS_H
#define APP_SETTINGS_H

#include "app/usb_to_adb.h"

/* Compile-time defaults until M4 preferences storage exists. */

#ifndef SETTINGS_DEFAULT_RIGHT_CLICK_MODE
#define SETTINGS_DEFAULT_RIGHT_CLICK_MODE APP_RIGHT_CLICK_CTRL_LEFT
#endif

#define SETTINGS_DEFAULT_MOUSE_SCALE 1

#endif
