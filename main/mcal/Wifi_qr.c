#include <string.h>
#include "lvgl.h"
//for demo
#include "ui.h"

static lv_obj_t *dim_bg = NULL;

static void close_popup_cb(lv_event_t *e)
{
    lv_obj_t *popup = lv_event_get_target(e);

    // Delete popup
    lv_obj_del(popup);

    //for demo
    if(ui_wifiConnected2 != NULL && ui_wifiDisconnected2 != NULL)
    {
        _ui_flag_modify(ui_wifiConnected2, LV_OBJ_FLAG_HIDDEN, _UI_MODIFY_FLAG_REMOVE);
        _ui_flag_modify(ui_wifiDisconnected2, LV_OBJ_FLAG_HIDDEN, _UI_MODIFY_FLAG_ADD);
    }
    else if(ui_wifiConnected != NULL && ui_wifiDisconnected != NULL)
    {
        _ui_flag_modify(ui_wifiConnected, LV_OBJ_FLAG_HIDDEN, _UI_MODIFY_FLAG_REMOVE);
        _ui_flag_modify(ui_wifiDisconnected, LV_OBJ_FLAG_HIDDEN, _UI_MODIFY_FLAG_ADD);
    }

    // Remove background dim
    if (dim_bg) {
        lv_obj_del(dim_bg);
        dim_bg = NULL;
    }
}


void ShowQrCode(void)
{
    const char *qr_text = "Hello from ESP32!";

   
    dim_bg = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(dim_bg);                      // remove borders/padding
    lv_obj_set_size(dim_bg, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(dim_bg, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(dim_bg, LV_OPA_50, 0);        // 50% dim

    // Don't block touches (let popup receive clicks)
    //lv_obj_clear_flag(dim_bg, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *popup = lv_obj_create(lv_layer_top());
    lv_obj_set_size(popup, 260, 260);
    lv_obj_center(popup);
    lv_obj_set_style_bg_color(popup, lv_color_white(), 0);
    lv_obj_set_style_radius(popup, 14, 0);
    lv_obj_set_style_pad_all(popup, 10, 0);

    // Close popup when tapped
    lv_obj_add_event_cb(popup, close_popup_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *qr = lv_qrcode_create(popup);
    lv_qrcode_set_size(qr, 200);
    lv_qrcode_set_dark_color(qr, lv_color_black());
    lv_qrcode_set_light_color(qr, lv_color_white());
    lv_obj_center(qr);

    lv_qrcode_update(qr, qr_text, strlen(qr_text));
}