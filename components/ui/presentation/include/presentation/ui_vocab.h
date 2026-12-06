#pragma once
#include "presentation/ui_play_key.h"
#include "services/vocab_wire.h"
#include <stdbool.h>
#include <stdint.h>

// Vocabulary page (背单词) overlay for the 240x320 XiaoZhi screen.
//
// Same overlay contract as the name card: opening records the current screen,
// builds one screen and loads it; closing loads the previous screen and deletes
// the whole subtree, so repeated visits leave nothing behind. The nine objects
// (one screen + eight labels) are created once; every state change only calls
// lv_label_set_text / toggles LV_OBJ_FLAG_HIDDEN, never rebuilds the page.
// There is no LVGL timer or animation: the network worker posts events and the
// app worker applies them under the LVGL lock.
//
// All functions require the LVGL lock and are meant to run in the LVGL/app
// worker task.

typedef enum {
    UI_VOCAB_CLOSED = 0,
    UI_VOCAB_LOADING,
    UI_VOCAB_PAIRING,
    UI_VOCAB_WORD,
    UI_VOCAB_DONE,
    UI_VOCAB_ERROR,
} ui_vocab_state_t;

typedef enum {
    UI_VOCAB_NONE = 0,
    UI_VOCAB_GRADE,     // result.item/result.grade must be submitted in the background
    UI_VOCAB_EXIT,      // leave the page and return to the menu
    UI_VOCAB_RETRY,     // error page: fetch again
    UI_VOCAB_CONTINUE,  // pairing page: the code was read, fetch the queue
} ui_vocab_action_t;

typedef struct {
    uint8_t action;     // ui_vocab_action_t
    uint16_t item;      // server id of the word that was rated
    uint8_t grade;      // 4 = Easy, 3 = Good, 1 = Again
    bool next_page;     // the page just ended and more words remain: fetch next
} ui_vocab_result_t;

void ui_vocab_open(void);
void ui_vocab_close(void);
bool ui_vocab_is_active(void);
ui_vocab_state_t ui_vocab_state(void);

// Events from the network worker, applied by the app worker.
void ui_vocab_show_loading(void);
void ui_vocab_show_pairing(const char *code);
// Takes ownership of items (free()d on close or on the next page). offset and
// next_offset come from the server page; next_offset < total means more pages.
void ui_vocab_show_items(vocab_item_t *items, uint16_t count, uint16_t total, uint16_t done,
                         const char *date, uint16_t offset, uint16_t next_offset);
void ui_vocab_show_error(uint8_t error);                 // vocab_error_t
void ui_vocab_grade_result(uint16_t done, uint16_t total);

// Maps one key press to a page action. The word page consumes UP as Easy(4),
// DOWN as Good(3) and short OK as Again(1); long-OK is exit and never rates.
// The finished/error/pairing pages use their own smaller key maps.
ui_vocab_result_t ui_vocab_key(ui_play_key_t key);

// Test/debug hook: number of objects owned by the page screen (0 when closed).
unsigned ui_vocab_object_count(void);
