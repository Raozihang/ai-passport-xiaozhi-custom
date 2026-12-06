#pragma once

typedef enum { UI_PLAY_UP, UI_PLAY_DOWN, UI_PLAY_OK, UI_PLAY_BACK, UI_PLAY_UP_HOLD,
               UI_PLAY_DOWN_HOLD,
               // Double-click variants are appended so existing key ordinals and
               // upper-bound checks stay valid. Only the home grid uses them.
               UI_PLAY_UP_DOUBLE, UI_PLAY_DOWN_DOUBLE, UI_PLAY_OK_DOUBLE } ui_play_key_t;
