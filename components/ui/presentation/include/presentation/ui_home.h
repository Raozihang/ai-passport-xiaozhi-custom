// ui_home.h -- XiaoZhi ("小智") home for the XiaoZhi edition.
//
// Two full pages share one soft skin:
//   * heart page : large programmatic half-body XiaoZhi companion, name plate,
//                  speech bubble and a floating status pill (time / network /
//                  battery). OK enters the existing XiaoZhi voice page;
//   * app grid   : 4x3 application grid (11 entries), DOWN on the heart page
//                  flips to it, UP / long-OK returns to the heart page.
// Child pages (voice, plays, name card, vocabulary, city radio, my music) are
// opened by the app worker; settings/about are light pages owned by this module.
// The radio and music list pages are also owned here but stay platform-free:
// the app supplies the catalog/playlist and performs network/voice calls. All
// calls require the LVGL lock. No bitmap art, no large runtime allocation.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "presentation/ui_play_key.h"
#include "services/media_list.h"

typedef enum {
    UI_HOME_NONE = 0,
    UI_HOME_XIAOZHI,   // open the existing XiaoZhi voice page
    UI_HOME_PLAYS,     // open the existing plays menu
    UI_HOME_CARD,      // open the name-card overlay
    UI_HOME_VOCAB,     // open the vocabulary overlay
    UI_HOME_RADIO,     // app worker opens the built-in city-radio list
    UI_HOME_MUSIC,     // app worker opens the server music list (starts fetch)
    UI_HOME_MEDIA_PLAY_RADIO,  // play station *index, then launch XiaoZhi
    UI_HOME_MEDIA_PLAY_MUSIC,  // play track *index, then launch XiaoZhi
    UI_HOME_MEDIA_RETRY,       // retry the music playlist request
    UI_HOME_MEDIA_EXIT,        // leave the media list, back to the app grid
    UI_HOME_ADS,       // open the WiFi advertisement (own-AP portal) mode
    UI_HOME_TOOLS,     // app worker opens the stopwatch/calendar/world-clock toolbox
} ui_home_action_t;

// Builds both pages on first call and loads the heart page.
bool ui_home_open(void);
// Loads the heart page (returning from a child page).
void ui_home_show(void);
// Loads the app grid page (returning from media playback or a media list).
void ui_home_show_grid(void);
bool ui_home_is_active(void);
// Routes one key. Returns the external page the app worker must open.
ui_home_action_t ui_home_key(ui_play_key_t key);
// City-radio list page. names/count are the built-in preset catalog; the
// strings must stay valid while the page can be shown.
void ui_home_radio_open(const char *const *names, unsigned count);
// Music list page. It starts in the loading state; the app publishes the
// fetched playlist with ui_home_music_update().
void ui_home_music_open(void);
void ui_home_music_update(media_state_t state, const char *const *titles, unsigned count);
bool ui_home_media_active(void);
bool ui_home_music_active(void);
// Routes one key while a media list is shown. On a play/retry action *index is
// the selected item (play) or unused (retry/exit).
ui_home_action_t ui_home_media_key(ui_play_key_t key, unsigned *index);
// Hides the media list (the app calls this before starting playback or leaving).
void ui_home_media_close(void);
void ui_home_set_battery(int percent, int level);
void ui_home_set_network(bool online);
void ui_home_close(void);
// Native-test diagnostics.
unsigned ui_home_object_count(void);
unsigned ui_home_selection(void);
unsigned ui_home_mood(void);
unsigned ui_home_page(void);   // 0 heart page, 1 app grid page
unsigned ui_home_media_selection(void);
unsigned ui_home_media_state(void);
