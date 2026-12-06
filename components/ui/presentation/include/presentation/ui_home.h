// ui_home.h -- XiaoZhi ("小智") home for the XiaoZhi edition.
//
// Two full pages share one soft skin:
//   * heart page : large programmatic half-body XiaoZhi companion, name plate,
//                  speech bubble and a floating status pill (time / network /
//                  battery). OK enters the existing XiaoZhi voice page;
//   * app grid   : 4x3 application grid (9 entries), DOWN on the heart page
//                  flips to it, UP / long-OK returns to the heart page.
// External pages (voice, plays, name card, vocabulary) are opened by the app
// worker; settings/about are light pages owned by this module. All calls
// require the LVGL lock. No bitmap art, no large runtime allocation.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "presentation/ui_play_key.h"

typedef enum {
    UI_HOME_NONE = 0,
    UI_HOME_XIAOZHI,   // open the existing XiaoZhi voice page
    UI_HOME_PLAYS,     // open the existing plays menu
    UI_HOME_CARD,      // open the name-card overlay
    UI_HOME_VOCAB,     // open the vocabulary overlay
    UI_HOME_ADS,       // open the WiFi advertisement (own-AP portal) mode
} ui_home_action_t;

// Builds both pages on first call and loads the heart page.
bool ui_home_open(void);
// Loads the heart page (returning from a child page).
void ui_home_show(void);
bool ui_home_is_active(void);
// Routes one key. Returns the external page the app worker must open.
ui_home_action_t ui_home_key(ui_play_key_t key);
void ui_home_set_battery(int percent, int level);
void ui_home_set_network(bool online);
void ui_home_close(void);
// Native-test diagnostics.
unsigned ui_home_object_count(void);
unsigned ui_home_selection(void);
unsigned ui_home_mood(void);
unsigned ui_home_page(void);   // 0 heart page, 1 app grid page
