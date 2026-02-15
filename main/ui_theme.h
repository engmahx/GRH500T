// Theme Configuration
// Switch between dark and light themes by changing the USE_DARK_THEME define

#ifndef _UI_THEME_H
#define _UI_THEME_H

#ifdef __cplusplus
extern "C" {
#endif

#include "lvgl.h"
#include "esp_err.h"

// ==================== THEME SELECTION ====================
// Theme is now determined by NVS storage at boot time
// Use elevator_set_theme_preference() API to change theme (takes effect on reboot)

// This gets set at boot by reading NVS
extern uint8_t g_use_dark_theme;

// For compatibility with existing #if USE_DARK_THEME code
#define USE_DARK_THEME g_use_dark_theme


// ==================== THEME PREFERENCE FUNCTIONS ====================

/**
 * @brief Initialize theme system from NVS
 * Call this before creating UI screens to load theme preference.
 */
void ui_theme_init(void);

/**
 * @brief Get theme preference from NVS
 * @return uint8_t 1 for dark theme, 0 for light theme
 */
uint8_t ui_theme_get_preference(void);


/**
 * @brief Set theme preference in NVS (takes effect on next reboot)
 * @param use_dark_theme 1 for dark theme, 0 for light theme
 * @return esp_err_t ESP_OK on success
 */
esp_err_t ui_theme_set_preference(uint8_t use_dark_theme);

/**
 * @brief Toggle theme preference in NVS (takes effect on next reboot)
 * @return esp_err_t ESP_OK on success
 */
esp_err_t ui_theme_toggle_preference(void);

// ==================== THEME COLOR DEFINITIONS ====================

#if USE_DARK_THEME
    // ============ DARK THEME ============
    
    // Background Colors
    #define THEME_BG_PRIMARY        0x1A1A1A    // Very dark gray for main background
    #define THEME_BG_SECONDARY      0x2A2A2A    // Dark gray for secondary elements
    #define THEME_BG_CONTAINER      0x252525    // Container background
    #define THEME_BG_ELEVATED       0x303030    // Elevated elements (cards, buttons)
    
    // Text Colors
    #define THEME_TEXT_PRIMARY      0xFFFFFF    // White for primary text
    #define THEME_TEXT_SECONDARY    0xB0B0B0    // Light gray for secondary text
    #define THEME_TEXT_TERTIARY     0x808080    // Medium gray for tertiary text
    #define THEME_TEXT_ACCENT       0x00D9FF    // Bright cyan for accented text
    
    // Accent Colors
    #define THEME_ACCENT_PRIMARY    0x00D9FF    // Bright cyan
    #define THEME_ACCENT_SECONDARY  0x0099BB    // Darker cyan
    
    // Button Colors
    #define THEME_BTN_BG_NORMAL     0x3C3C3C    // Dark gray for buttons
    #define THEME_BTN_BG_GRADIENT   0x5A5A5A    // Lighter gray for gradient
    #define THEME_BTN_BORDER        0x606060    // Button border
    #define THEME_BTN_SHADOW        0x000000    // Button shadow (black)
    
    // Container/Panel Colors
    #define THEME_PANEL_BG          0x2F2F2F    // Panel background
    #define THEME_PANEL_BORDER      0x404040    // Panel border
    #define THEME_CARD_BG_START     0x353535    // Card gradient start
    #define THEME_CARD_BG_END       0x454545    // Card gradient end
    
    // Special Element Colors
    #define THEME_FLOOR_DISPLAY_BG_START  0x404040    // Floor number container gradient start
    #define THEME_FLOOR_DISPLAY_BG_END    0x606060    // Floor number container gradient end
    #define THEME_INFO_CONTAINER_BG       0x1F1F1F    // Info container background
    #define THEME_INFO_CONTAINER_OPACITY  80          // Opacity for semi-transparent containers
    
    // Media Container
    #define THEME_MEDIA_BG          0x000000    // Pure black for media playback
    
    // Logo Container
    #define THEME_LOGO_BG           0x000000    // Pure black background

#else
    // ============ LIGHT THEME ============
    
    // Background Colors
    #define THEME_BG_PRIMARY        0xF5F5F5    // Very light gray for main background
    #define THEME_BG_SECONDARY      0xE8E8E8    // Light gray for secondary elements
    #define THEME_BG_CONTAINER      0xEEEEEE    // Container background
    #define THEME_BG_ELEVATED       0xFFFFFF    // Elevated elements (cards, buttons)
    
    // Text Colors
    #define THEME_TEXT_PRIMARY      0x000000    // Black for primary text
    #define THEME_TEXT_SECONDARY    0x404040    // Dark gray for secondary text
    #define THEME_TEXT_TERTIARY     0x707070    // Medium gray for tertiary text
    #define THEME_TEXT_ACCENT       0x0066CC    // Blue for accented text
    
    // Accent Colors
    #define THEME_ACCENT_PRIMARY    0x0066CC    // Blue
    #define THEME_ACCENT_SECONDARY  0x0088FF    // Lighter blue
    
    // Button Colors (matching original metallic button)
    #define THEME_BTN_BG_NORMAL     0x3C3C3C    // Dark gray for buttons (same as metallic button)
    #define THEME_BTN_BG_GRADIENT   0xB8B8B8    // Medium gray for gradient (same as metallic button)
    #define THEME_BTN_BORDER        0xE0E0E0    // Light gray border (same as metallic button)
    #define THEME_BTN_SHADOW        0x000000    // Button shadow (black)
    
    // Container/Panel Colors
    #define THEME_PANEL_BG          0xF8F8F8    // Panel background
    #define THEME_PANEL_BORDER      0xD0D0D0    // Panel border
    #define THEME_CARD_BG_START     0xF0F0F0    // Card gradient start
    #define THEME_CARD_BG_END       0xFFFFFF    // Card gradient end
    
    // Special Element Colors
    #define THEME_FLOOR_DISPLAY_BG_START  0xC0C0C0    // Floor number container gradient start
    #define THEME_FLOOR_DISPLAY_BG_END    0xE0E0E0    // Floor number container gradient end
    #define THEME_INFO_CONTAINER_BG       0xFFFFFF    // Info container background
    #define THEME_INFO_CONTAINER_OPACITY  50          // Opacity for semi-transparent containers
    
    // Media Container
    #define THEME_MEDIA_BG          0x000000    // Pure black for media playback
    
    // Logo Container
    #define THEME_LOGO_BG           0x000000    // Pure black background

#endif

// ==================== STATUS COLORS (SAME FOR BOTH THEMES) ====================

#define THEME_STATUS_SUCCESS    0x2CBF0F    // Green
#define THEME_STATUS_ERROR      0xEE0202    // Red
#define THEME_STATUS_WARNING    0xEEA80A    // Orange/Yellow
#define THEME_STATUS_INFO       0x005EFD    // Blue

// ==================== HELPER MACROS ====================

// Create LVGL color from hex
#define THEME_COLOR(hex) lv_color_hex(hex)

// Opacity values (0-255)
#define THEME_OPA_FULL          255
#define THEME_OPA_COVER         LV_OPA_COVER
#define THEME_OPA_TRANSP        LV_OPA_TRANSP
#define THEME_OPA_80            204  // 80% opacity
#define THEME_OPA_50            128  // 50% opacity
#define THEME_OPA_30            77   // 30% opacity
#define THEME_OPA_10            26   // 10% opacity

#ifdef __cplusplus
} /*extern "C"*/
#endif

#endif // _UI_THEME_H
