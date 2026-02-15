#ifndef UI_CUSTOM_H
#define UI_CUSTOM_H

#include "lvgl.h"
#include "screens/ui_Screen1.h"
#include "screens/ui_Screen2.h"

void ui_start_clock(void);

// Lock icon and keypad functions
void show_lock_icon(void);
void hide_lock_icon(void);
void show_keypad(void);
bool is_system_locked(void);

typedef void (*post_unlock_cb_t)(void *data);
void set_post_unlock_callback(post_unlock_cb_t cb, void *data);

#endif
