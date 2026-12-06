#pragma once

// One key grammar for every page:
//   * OK short          confirm / play / stop (page primary action);
//   * OK long           back exactly one level, and on the root page go home;
//   * UP / DOWN short   move the focus, switch station / track (or edit a value);
//   * DOWN short on the root page returns home;
//   * UP long / DOWN long are page shortcuts only (standby home: name card /
//     vocabulary), so they never shadow the OK-long back gesture.
typedef enum { UI_PLAY_UP, UI_PLAY_DOWN, UI_PLAY_OK, UI_PLAY_BACK, UI_PLAY_UP_HOLD,
               UI_PLAY_DOWN_HOLD,
               // Double-click variants are appended so existing key ordinals and
               // upper-bound checks stay valid. Only the home grid uses them.
               UI_PLAY_UP_DOUBLE, UI_PLAY_DOWN_DOUBLE, UI_PLAY_OK_DOUBLE,
               // Physical OK long press. Appended last for the same reason.
               UI_PLAY_OK_HOLD } ui_play_key_t;
