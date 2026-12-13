#include "xiaozhi.h"
#include "presentation/ui_xiaozhi.h"
#include "presentation/ui_card.h"
#include "presentation/ui_vocab.h"
#include "presentation/companion_resources.h"
#include "app/app_plays.h"
#include "app/app_net.h"
#include "platform/board_config.h"
#include "platform/platform_factory.h"
#include "platform/platform_clicker.h"
#include "presentation/ui_plays.h"
#include "presentation/ui_home.h"
#include "presentation/ui_game.h"
#include "presentation/bobo_art.h"
#include "presentation/ui_games.h"
#include "presentation/ui_minigames.h"
#include "presentation/ui_tools.h"
#include "presentation/ui_button_guide.h"
#include "presentation/ui_ads.h"
#include "platform/wifi_ads.h"
#include <stdio.h>
#include "services/answer_picker.h"
#include "services/answer_content.h"
#include "services/play_runtime.h"
#include "xz_vocab.h"
#include "xz_music.h"
#include "esp_attr.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include <stdatomic.h>
#include <string.h>

enum { PLAY_CLOSED = -2, PLAY_MENU = -1, PLAY_HOME = -3 };
typedef enum { EVENT_KEY, EVENT_SELECT, EVENT_VOICE_CHECK } event_kind_t;
typedef struct { event_kind_t kind; int value, argument; uint64_t at_ms; uint32_t generation; } play_event_t;
static const char *TAG = "plays";
static app_plays_config_t C;
static void ui_device_preferences(void);
static QueueHandle_t queue;
static atomic_int active = PLAY_CLOSED;
static atomic_bool abort_microphone;
static play_sleep_gate_t sleep_gate;
static play_scores_t pending_scores;
static portMUX_TYPE score_guard = portMUX_INITIALIZER_UNLOCKED;
static atomic_int best_score;
static atomic_uint input_generation;
static atomic_uint config_connections;
static unsigned connect_open_generation;
// Worker-owned intent belongs to the page where a use was selected. Sleeping
// temporarily disables transport without turning the use-selection page on.
static bool clicker_enabled, clicker_sleep_paused;
static bool xz_confirm_armed, home_confirm_armed;
// The OK long press leaves XiaoZhi for the home layer: 0 = none, else the
// ui_xiaozhi action that requested it (UI_XZ_HOME: standby home, UI_XZ_GRID:
// home with the application grid). The home page itself stays allocated.
static int xz_home_return;
// Set once the companion home page exists. Child pages that were entered from
// it return there instead of ending the plays lifetime.
static bool home_available;
// WiFi advertisement mode (own-AP captive portal); the worker owns AP bring-up
// and teardown, and only enters it after XiaoZhi (the other Wi-Fi owner) stopped.
static bool ads_started, ads_need_start, ads_quit, ads_confirm_armed;
// Page that launched the currently active child: PLAY_HOME or PLAY_MENU.
static int play_origin = PLAY_MENU;
// The radio/music page launched the running voice session: returning from it
// lands on the app grid instead of the heart page.
static bool media_return_grid;
// 覆盖页（名片/背单词）在按下时消费掉了 UP/DOWN，同一按住的 LONG 不能再落到
// 对话页长按快捷方式（否则“用上键关名片”会立刻被 LONG 重新打开）。
static bool xz_overlay_press[2];
static xz_installer_status_t installer_status = XZ_INSTALLER_CHECKING;
static bool xz_update_next;
static bool xz_restart, xz_setup, xz_leaving, xz_exit_fault_shown;
// Only the plays worker writes this bit. The old Wi-Fi profile stays intact
// if a card in manual setup sleeps before the user submits a new network.
RTC_DATA_ATTR static bool resume_setup_after_sleep;
static atomic_bool voice_check_pending;
static uint64_t voice_check_deadline;
static bool voice_check_return_home;
static uint32_t clicker_generation;
// Only the raw-button producer accesses these. RELEASE/CLICK/LONG belong to
// the page where their PRESS began, even if the callback arrives after a page
// transition. In particular, LVGL opens Plays on release before iot_button
// finishes its delayed single-click classification on the homepage gesture.
static uint32_t key_generation[3];
static ab_session_t session;
static ab_audio_meter_t meter;
static ab_answer_picker_t picker;
static bool mic_owned;
static uint32_t mic_generation;
static int16_t mic_frame[320];

// The vocabulary page is an overlay above the XiaoZhi screen. Its HTTPS worker
// publishes events that are applied here, under the LVGL lock, so neither the
// network task nor the voice worker ever waits on TLS. READY carries a malloc'd
// item array: the page takes ownership, or we free it when the page was closed
// while the request was in flight.
// The page asks for the next /session page itself when it is done with a page:
// either from a key press (no answers in flight) or from the last pending
// /grade result applied here. A failed request shows the retry/exit error page.
static void vocab_next_page(void) {
    if (!xz_vocab_next_page()) ui_vocab_show_error(VOCAB_ERROR_SERVICE);
}
static void vocab_apply_event(const xz_vocab_event_t *event) {
    switch (event->kind) {
    case XZ_VOCAB_EVENT_PAIRING: ui_vocab_show_pairing(event->code); break;
    case XZ_VOCAB_EVENT_READY: {
        ui_vocab_result_t result =
            ui_vocab_show_items(event->items, event->count, event->total, event->done,
                                event->date, event->offset, event->next_offset, event->source,
                                event->stale != 0, event->cached_count);
        if (result.next_page) vocab_next_page();
        break;
    }
    case XZ_VOCAB_EVENT_GRADED: {
        ui_vocab_grade_t grade = {.ok = event->ok != 0,
                                  .item = event->item,
                                  .pass_count = event->pass_count,
                                  .done = event->done,
                                  .total = event->total,
                                  .passed = event->passed != 0,
                                  .need_repeat = event->need_repeat != 0,
                                  .random = esp_random()};
        ui_vocab_result_t result = ui_vocab_grade_result(&grade);
        if (result.next_page) vocab_next_page();
        break;
    }
    case XZ_VOCAB_EVENT_ERROR: ui_vocab_show_error(event->error); break;
    default: break;
    }
}
static void vocab_drain_events(void) {
    xz_vocab_event_t event;
    while (xz_vocab_poll(&event)) {
        if (ui_vocab_is_active()) vocab_apply_event(&event);
        else if (event.kind == XZ_VOCAB_EVENT_READY) xz_vocab_items_free(event.items);
    }
}

static uint64_t now_ms(void) { return (uint64_t)esp_timer_get_time() / 1000; }
void app_plays_config_connected(void) { atomic_fetch_add(&config_connections, 1); }
static bool post(event_kind_t kind, int value, int argument) {
    play_event_t event = {.kind = kind, .value = value, .argument = argument, .at_ms = now_ms(),
                          .generation = atomic_load(&input_generation)};
    return queue && xQueueSend(queue, &event, 0) == pdTRUE;
}
static bool select_play(ui_play_id_t play, void *user) {
    (void)user;
    if (play == UI_PLAY_CONNECT && !C.identity) return false;
    return post(EVENT_SELECT, play, 0);
}
bool app_plays_voice_check(void) {
    int mode = atomic_load(&active);
    if (!queue || (mode != PLAY_MENU && mode != UI_PLAY_XIAOZHI && mode != PLAY_HOME) ||
        play_sleep_blocked(&sleep_gate) || !xiaozhi_stopped()) return false;
    bool expected = false;
    if (!atomic_compare_exchange_strong(&voice_check_pending, &expected, true)) return false;
    if (post(EVENT_VOICE_CHECK, 0, 0)) return true;
    atomic_store(&voice_check_pending, false);
    return false;
}
static void exited(void *user) {
    (void)user;
    atomic_fetch_add(&input_generation, 1);
    atomic_store(&abort_microphone, true);
    media_return_grid = false;
    xz_music_release();
    if (home_available) {
        // The menu was opened from the companion home: return to it and keep
        // the worker (and its input generation) alive.
        atomic_store(&active, PLAY_HOME);
        play_origin = PLAY_HOME;
        ui_home_show();
        ui_xiaozhi_show_home();
        return;
    }
    atomic_store(&active, PLAY_CLOSED);
    if (C.exit) C.exit(C.user);
}
static void child_exited(void *user) {
    (void)user;
    atomic_store(&active, PLAY_MENU);
    atomic_fetch_add(&input_generation, 1);
    atomic_store(&abort_microphone, true);
    ui_plays_menu();
}
// Toolbox opened straight from the home grid: back returns to the grid, while
// the menu entry keeps the usual "back to the plays menu" behaviour.
static void tools_exited(void *user) {
    if (home_available && play_origin == PLAY_HOME) {
        atomic_store(&active, PLAY_HOME);
        atomic_fetch_add(&input_generation, 1);
        atomic_store(&abort_microphone, true);
        ui_home_show_grid();
        return;
    }
    child_exited(user);
}
static void score_event(int score, void *user) {
    (void)user;
    taskENTER_CRITICAL(&score_guard);
    play_scores_add(&pending_scores, score > 0 ? (unsigned)score : 0);
    taskEXIT_CRITICAL(&score_guard);
}
static void drain_scores(void) {
    taskENTER_CRITICAL(&score_guard);
    play_scores_t results = play_scores_take(&pending_scores);
    taskEXIT_CRITICAL(&score_guard);
    if (!results.rounds) return;
    if (results.best > (unsigned)atomic_load(&best_score)) best_score = results.best;
    if (C.game_result) C.game_result(results.total, results.best, results.rounds, C.user);
}
static void mic_stop(void) {
    memset(mic_frame, 0, sizeof(mic_frame));
    if (!mic_owned) return;
    mic_owned = false;
    if (C.release_audio) C.release_audio(C.user);
}
static void cancel_microphone(void) {
    mic_stop();
    ab_session_audio_error(&session, now_ms());
}
static void sync_microphone_owner(void) {
    // The UI/producer can invalidate capture while acquire/read is blocked.
    // Recheck after those calls before consuming even the final PCM frame.
    if (atomic_exchange(&abort_microphone, false)) {
        cancel_microphone();
        return;
    }
    if (mic_owned && (play_sleep_blocked(&sleep_gate) ||
        atomic_load(&active) != UI_PLAY_ANSWER || mic_generation != atomic_load(&input_generation))) {
        cancel_microphone();
    }
}
static void mic_start(uint64_t started_ms) {
    const uint32_t generation = atomic_load(&input_generation);
    if (!ab_session_press(&session, 0, started_ms)) return;
    ab_audio_meter_reset(&meter);
    if (!C.audio || !C.acquire_audio || !C.acquire_audio(C.user)) {
        ab_session_audio_error(&session, now_ms());
        return;
    }
    mic_owned = true;
    mic_generation = generation;
    sync_microphone_owner();
}
static void mic_finish(uint64_t ended_ms) {
    mic_stop();
    ab_audio_summary_t summary = ab_audio_meter_snapshot(&meter);
    if (ab_session_release(&session, 0, ended_ms, summary) == AB_RELEASE_REVEAL) {
        size_t answer = ab_answer_picker_next(&picker, answer_text_count,
                                             esp_random() ^ (uint32_t)ended_ms);
        if (answer != SIZE_MAX) ab_session_set_answer(&session, answer);
    }
}
static bool launch(int play) {
    int from = atomic_load(&active);
    if ((from != PLAY_MENU && from != PLAY_HOME) || play < 0 || play > UI_PLAY_ADS) return true;
    play_origin = from;
    cancel_microphone();
    char sn[24] = {0}, key[HAL_IDENTITY_KEY_CAP] = {0};
    bool identity_ready = play != UI_PLAY_CONNECT;
    unsigned connection_generation = atomic_load(&config_connections);
    if (play == UI_PLAY_CONNECT && C.identity) {
        int sn_len = hal_identity_get_sn(C.identity, sn, sizeof sn);
        int key_len = hal_identity_get_key(C.identity, key, sizeof key);
        identity_ready = sn_len > 0 && sn_len < (int)sizeof sn &&
                         key_len > 0 && key_len < (int)sizeof key;
    }
    if (play == UI_PLAY_ANSWER) ab_session_init(&session);
    // The worker retains this transition until the lock is available. It never
    // competes with raw input for another queue slot after the UI was suspended.
    if (!platform_lvgl_lock(300)) return false;
    if (!identity_ready) {
        // Selection already suspended the menu. Restore it, but never publish
        // a seemingly valid onboarding QR with missing/truncated credentials.
        if (play_origin == PLAY_HOME && home_available) {
            atomic_store(&active, PLAY_HOME);
            ui_home_show();
            ui_xiaozhi_show_home();
        } else {
            ui_plays_menu();
        }
        platform_lvgl_unlock();
        return true;
    }
    // The recording layout omits the shared petart pack: keep the menu and
    // disable Dodge instead of opening a scene with unmapped sprites.
    if (play == UI_PLAY_DODGE && !bobo_art_ready()) {
        if (play_origin == PLAY_HOME && home_available) {
            atomic_store(&active, PLAY_HOME);
            ui_home_show();
        } else {
            ui_plays_menu();
        }
        platform_lvgl_unlock();
        return true;
    }
    atomic_store(&active, play);
    atomic_fetch_add(&input_generation, 1);
    if (play == UI_PLAY_XIAOZHI) {
        xz_confirm_armed = false;
        xz_home_return = 0;
        xz_update_next = false;
        xz_restart = true; xz_setup = resume_setup_after_sleep; xz_leaving = xz_exit_fault_shown = false;
        resume_setup_after_sleep = false;
        xz_view_t initial;
        xiaozhi_snapshot(&initial); initial.phase = XZ_BOOT; initial.detail[0] = 0;
        initial.output_active = false;
        ui_xiaozhi_open(&initial, companion_avatar(initial.avatar));
        if (C.voice_opened) C.voice_opened(C.user);
    } else if (play == UI_PLAY_DODGE) {
        ui_game_set_best(best_score);
        ui_game_open(child_exited, NULL);
    } else if (play == UI_PLAY_SNAKE || play == UI_PLAY_2048) {
        // 2048 与贪吃蛇共用同一套页面外壳和累计/最高分落盘通道。
        int saved_best = atomic_load(&best_score);
        ui_games_open(play == UI_PLAY_SNAKE ? UI_GAMES_SNAKE : UI_GAMES_2048,
                      saved_best > 0 ? (unsigned)saved_best : 0, child_exited, NULL);
    } else if (play == UI_PLAY_MORE) {
        // 「更多游戏」合集:列表页 + 10 款小游戏,得分与既有小游戏共用落盘通道。
        int saved_best = atomic_load(&best_score);
        ui_minigames_open(saved_best > 0 ? (unsigned)saved_best : 0, child_exited, NULL);
    } else if (play == UI_PLAY_TOOLS) {
        ui_tools_open(tools_exited, NULL);
    } else if (play == UI_PLAY_ADS) {
        // Direct entry: no confirmation page, the worker starts the AP as soon
        // as the voice stack reports stopped.
        ads_started = false;
        ads_need_start = true;
        ads_quit = false;
        ads_confirm_armed = false;
        ui_ads_open();
    } else if (play == UI_PLAY_CONNECT) {
        // An existing connection must not hide a QR explicitly opened by the
        // user. A new connection after entry returns home just like cold boot.
        connect_open_generation = connection_generation;
        ui_button_guide_open_menu(sn, key);
    }
    platform_lvgl_unlock();
    return true;
}
static bool clicker_phone, clicker_touch, clicker_scroll_reversed;
static void sync_clicker_owner(void) {
    if (clicker_enabled && (atomic_load(&active) != UI_PLAY_CLICKER ||
        clicker_generation != atomic_load(&input_generation))) {
        clicker_enabled = clicker_sleep_paused = false;
        platform_clicker_set_active(false);
    } else if (clicker_sleep_paused && !play_sleep_blocked(&sleep_gate)) {
        // Page callbacks use this lock too. Revalidate after waiting so an exit
        // or a new selector session cannot race a stale resume into advertising.
        if (!platform_lvgl_lock(100)) return;
        if (atomic_load(&active) != UI_PLAY_CLICKER ||
            clicker_generation != atomic_load(&input_generation)) {
            clicker_enabled = clicker_sleep_paused = false;
        } else if (!play_sleep_blocked(&sleep_gate)) {
            clicker_sleep_paused = false;
            if (clicker_enabled) platform_clicker_set_active(true);
        }
        platform_lvgl_unlock();
    }
}
static void button(const play_event_t *event) {
    int mode = atomic_load(&active), index = event->value;
    hal_btn_event_t kind = (hal_btn_event_t)event->argument;
    if (play_sleep_blocked(&sleep_gate) || mode == PLAY_CLOSED ||
        event->generation != atomic_load(&input_generation)) return;
    if (mode == UI_PLAY_ANSWER) {
        if (index == 0 && kind == HAL_BTN_PRESS) mic_start(event->at_ms);
        if (index == 0 && kind == HAL_BTN_RELEASE) mic_finish(event->at_ms);
    }
    if (mode == UI_PLAY_CLICKER) {
        ui_play_key_t click_key;
        if (kind == HAL_BTN_CLICK && index == 0) click_key = UI_PLAY_UP;
        else if (kind == HAL_BTN_CLICK && index == 1) click_key = UI_PLAY_DOWN;
        else if (kind == HAL_BTN_CLICK && index == 2) click_key = UI_PLAY_OK;
        else if (kind == HAL_BTN_LONG && index == 2) click_key = UI_PLAY_BACK;
        else return;
        if (!platform_lvgl_lock(300)) return;
        ui_click_action_t selected = ui_plays_clicker_key(click_key);
        if (selected == UI_CLICK_ACTION_EXIT) {
            clicker_enabled = clicker_sleep_paused = false;
            platform_clicker_set_active(false);
            child_exited(NULL);
        } else if (selected == UI_CLICK_ACTION_CHANGE_COMPUTER) {
            ui_plays_clicker_feedback("正在断开旧设备", platform_clicker_change_computer());
        } else if (selected == UI_CLICK_ACTION_REVERSE_SCROLL) {
            if (clicker_phone && !clicker_touch) clicker_scroll_reversed = !clicker_scroll_reversed;
        } else if (selected == UI_CLICK_ACTION_POINTER_TEST) {
            if (clicker_phone && !clicker_touch)
                ui_plays_clicker_feedback("观察手机圆点是否出现", platform_clicker_send(CLICKER_POINTER_TEST));
        } else if (selected == UI_CLICK_ACTION_TOUCH_MODE || selected == UI_CLICK_ACTION_PHONE_MODE || selected == UI_CLICK_ACTION_COMPUTER_MODE) {
            clicker_touch = selected == UI_CLICK_ACTION_TOUCH_MODE;
            clicker_phone = clicker_touch || selected == UI_CLICK_ACTION_PHONE_MODE;
            clicker_enabled = true;
            clicker_generation = event->generation;
            clicker_sleep_paused = false;
            platform_clicker_set_active(true);
        } else if (selected != UI_CLICK_ACTION_NONE) {
            clicker_action_t action = clicker_touch ? CLICKER_TOUCH_PREV : clicker_phone ? CLICKER_PHONE_PREV : CLICKER_PREV;
            const char *label = clicker_phone ? "上一条" : "上一页";
            switch (selected) {
                case UI_CLICK_ACTION_NEXT: action = clicker_touch ? CLICKER_TOUCH_NEXT : clicker_phone ? CLICKER_PHONE_NEXT : CLICKER_NEXT; label = clicker_phone ? "下一条" : "下一页"; break;
                case UI_CLICK_ACTION_START: action = CLICKER_START; label = "开始演示"; break;
                case UI_CLICK_ACTION_END: action = CLICKER_END; label = "结束演示"; break;
                case UI_CLICK_ACTION_BLANK: action = CLICKER_BLANK; label = "隐藏画面 / 再按恢复"; break;
                default: break;
            }
            if (clicker_phone && !clicker_touch && clicker_scroll_reversed &&
                (action == CLICKER_PHONE_PREV || action == CLICKER_PHONE_NEXT))
                action = action == CLICKER_PHONE_PREV ? CLICKER_PHONE_NEXT : CLICKER_PHONE_PREV;
            ui_plays_clicker_feedback(label, platform_clicker_send(action));
        }
        platform_lvgl_unlock();
        return;
    }
    if (mode == PLAY_HOME) {
        ui_play_key_t key;
        if (index < 2 && kind == HAL_BTN_PRESS) key = index == 0 ? UI_PLAY_UP : UI_PLAY_DOWN;
        else if (index < 2 && kind == HAL_BTN_LONG) key = index == 0 ? UI_PLAY_UP_HOLD : UI_PLAY_DOWN_HOLD;
        else if (index < 2 && kind == HAL_BTN_DOUBLE) key = index == 0 ? UI_PLAY_UP_DOUBLE : UI_PLAY_DOWN_DOUBLE;
        else if (index == 2 && kind == HAL_BTN_PRESS) { home_confirm_armed = true; return; }
        else if (index == 2 && home_confirm_armed && (kind == HAL_BTN_LONG || kind == HAL_BTN_RELEASE)) {
            key = kind == HAL_BTN_LONG ? UI_PLAY_BACK : UI_PLAY_OK;
            home_confirm_armed = false;
        } else return;
        if (!platform_lvgl_lock(300)) return;
        if (ui_card_is_active()) {
            // Name card is an overlay: any key of this gesture returns home.
            ui_card_close();
            platform_lvgl_unlock();
            return;
        }
        if (ui_vocab_is_active()) {
            ui_vocab_result_t result = ui_vocab_key(key);
            switch (result.action) {
            case UI_VOCAB_GRADE: {
                if (!xz_vocab_grade(result.item, result.q, result.familiar)) {
                    ESP_LOGW(TAG, "背单词作答队列已满，丢弃 i=%u", result.item);
                    ui_vocab_result_t dropped = ui_vocab_grade_dropped();
                    if (dropped.next_page) vocab_next_page();
                }
                if (result.next_page) vocab_next_page();
                break;
            }
            case UI_VOCAB_EXIT: ui_vocab_close(); xz_vocab_cancel(); break;
            case UI_VOCAB_RETRY: (void)xz_vocab_retry(); break;
            case UI_VOCAB_CONTINUE: (void)xz_vocab_continue(); break;
            case UI_VOCAB_NEXT_DAY:
                if (!xz_vocab_next_day()) ui_vocab_show_needs_network();
                break;
            default: break;
            }
            platform_lvgl_unlock();
            return;
        }
        if (ui_home_media_active()) {
            unsigned media_index = 0;
            ui_home_action_t media = ui_home_media_key(key, &media_index);
            if (media == UI_HOME_MEDIA_PLAY_RADIO || media == UI_HOME_MEDIA_PLAY_MUSIC) {
                ui_home_media_close();
                bool requested = media == UI_HOME_MEDIA_PLAY_RADIO
                    ? xiaozhi_radio_request(media_index)
                    : xiaozhi_music_request(media_index);
                if (!requested) xz_music_release();
                platform_lvgl_unlock();
                if (requested) {
                    // The request is queued in xiaozhi; the normal launch path
                    // starts one voice worker that skips the cloud session.
                    media_return_grid = true;
                    if (!post(EVENT_SELECT, UI_PLAY_XIAOZHI, 0)) {
                        media_return_grid = false;
                        xiaozhi_media_cancel();
                        xz_music_release();
                    }
                }
                return;
            }
            if (media == UI_HOME_MEDIA_RETRY) {
                xz_music_load();
            } else if (media == UI_HOME_MEDIA_EXIT) {
                ui_home_media_close();
                xz_music_release();
                ui_home_show_grid();
            }
            platform_lvgl_unlock();
            return;
        }
        if (ui_home_page() == 0) {
            // The standby XiaoZhi page is the home page: DOWN opens the app
            // grid, OK starts the conversation on the same page.
            if (key == UI_PLAY_DOWN) ui_home_show_grid();
            else if (key == UI_PLAY_OK) {
                media_return_grid = false;
                xiaozhi_media_cancel();
                platform_lvgl_unlock();
                post(EVENT_SELECT, UI_PLAY_XIAOZHI, 0);
                return;
            }
            platform_lvgl_unlock();
            return;
        }
        ui_home_action_t home_action = ui_home_key(key);
        // UP / long OK on the first grid row returns to the home layer; the
        // standby XiaoZhi page is what must be visible, not the old heart page.
        if (ui_home_page() == 0) ui_xiaozhi_show_home();
        if (home_action == UI_HOME_XIAOZHI) {
            media_return_grid = false;
            xiaozhi_media_cancel();
            platform_lvgl_unlock();
            post(EVENT_SELECT, UI_PLAY_XIAOZHI, 0);
            return;
        }
        if (home_action == UI_HOME_RADIO) {
            ui_home_radio_open(xz_radio_preset_names(), xz_radio_preset_count());
            platform_lvgl_unlock();
            return;
        }
        if (home_action == UI_HOME_MUSIC) {
            ui_home_music_open();
            media_state_t state = xz_music_state();
            if (state == MEDIA_STATE_IDLE) state = MEDIA_STATE_LOADING;
            ui_home_music_update(state, xz_music_titles(), xz_music_count());
            xz_music_load();
            platform_lvgl_unlock();
            return;
        }
        if (home_action == UI_HOME_PLAYS) {
            play_origin = PLAY_HOME;
            atomic_fetch_add(&input_generation, 1);
            atomic_store(&active, PLAY_MENU);
            ui_plays_open(select_play, exited, NULL);
            platform_lvgl_unlock();
            return;
        }
        if (home_action == UI_HOME_CARD) ui_card_open();
        else if (home_action == UI_HOME_VOCAB) {
            ui_vocab_open();
            if (!xz_vocab_fetch()) ui_vocab_show_error(VOCAB_ERROR_SERVICE);
        }
        else if (home_action == UI_HOME_ADS) {
            play_origin = PLAY_HOME;
            platform_lvgl_unlock();
            post(EVENT_SELECT, UI_PLAY_ADS, 0);
            return;
        }
        else if (home_action == UI_HOME_TOOLS) {
            play_origin = PLAY_HOME;
            platform_lvgl_unlock();
            post(EVENT_SELECT, UI_PLAY_TOOLS, 0);
            return;
        }
        platform_lvgl_unlock();
        return;
    }
    if (mode == UI_PLAY_ADS) {
        // Same three-key grammar as the home grid: short OK toggles, long OK
        // exits, long DOWN opens the interval page.
        ui_play_key_t key;
        if (index < 2 && kind == HAL_BTN_PRESS) key = index == 0 ? UI_PLAY_UP : UI_PLAY_DOWN;
        else if (index < 2 && kind == HAL_BTN_LONG) key = index == 0 ? UI_PLAY_UP_HOLD : UI_PLAY_DOWN_HOLD;
        else if (index < 2 && kind == HAL_BTN_DOUBLE) key = index == 0 ? UI_PLAY_UP_DOUBLE : UI_PLAY_DOWN_DOUBLE;
        else if (index == 2 && kind == HAL_BTN_PRESS) { ads_confirm_armed = true; return; }
        else if (index == 2 && ads_confirm_armed && (kind == HAL_BTN_LONG || kind == HAL_BTN_RELEASE)) {
            key = kind == HAL_BTN_LONG ? UI_PLAY_BACK : UI_PLAY_OK;
            ads_confirm_armed = false;
        } else return;
        if (!platform_lvgl_lock(300)) return;
        ui_ads_action_t action = ui_ads_key(key);
        bool enabled = action == UI_ADS_TOGGLE ? ui_ads_enabled() : false;
        unsigned interval = action == UI_ADS_INTERVAL ? ui_ads_interval() : 0;
        platform_lvgl_unlock();
        // NVS/flash work stays outside the LVGL lock.
        if (action == UI_ADS_TOGGLE) (void)wifi_ads_set_enabled(enabled);
        else if (action == UI_ADS_INTERVAL) (void)wifi_ads_set_interval(interval);
        else if (action == UI_ADS_NEXT) wifi_ads_step(1);
        else if (action == UI_ADS_PREV) wifi_ads_step(-1);
        else if (action == UI_ADS_EXIT) ads_quit = true;
        return;
    }
    if (mode == UI_PLAY_XIAOZHI) {
        if (xz_leaving) return;
        ui_play_key_t key;
        if (index < 2 && kind == HAL_BTN_PRESS) {
            xz_overlay_press[index] = false;   // fresh press: allow its LONG again
            key = index == 0 ? UI_PLAY_UP : UI_PLAY_DOWN;
        } else if (index < 2 && kind == HAL_BTN_LONG) {
            // 对话页长按上/下键直接打开名片/背单词（菜单入口保留）。安装引导页
            // 仍靠上键长按进入安装器，由 ui_xiaozhi_key 按页面分派。
            if (xz_overlay_press[index]) {     // LONG of a press an overlay consumed
                xz_overlay_press[index] = false;
                return;
            }
            key = index == 0 ? UI_PLAY_UP_HOLD : UI_PLAY_DOWN_HOLD;
        } else if (index == 2 && kind == HAL_BTN_PRESS) {
            xz_confirm_armed = true;
            return;
        } else if (index == 2 && xz_confirm_armed && (kind == HAL_BTN_LONG || kind == HAL_BTN_RELEASE)) {
            key = kind == HAL_BTN_LONG ? UI_PLAY_OK_HOLD : UI_PLAY_OK;
            xz_confirm_armed = false;
        } else return;
        if (!platform_lvgl_lock(300)) return;
        if (ui_card_is_active()) {
            // 名片是覆盖页：任意键（上/下按下、确定松开、长按确定）都返回菜单，
            // 不进入菜单导航，也不影响语音会话。
            if (kind == HAL_BTN_PRESS && index < 2) xz_overlay_press[index] = true;
            ui_card_close();
            platform_lvgl_unlock();
            return;
        }
        if (ui_vocab_is_active()) {
            // 背单词覆盖页：阶段1 上=认识/下=不认识（不评分），阶段2 上=太熟悉了/
            // 下=下一个；长按确定退出。页面自己推进到下一个词，作答只投递到后台
            // 队列、绝不等网络；need_repeat 的词由页面随机插回本页剩余队列。
            if (kind == HAL_BTN_PRESS && index < 2) xz_overlay_press[index] = true;
            ui_vocab_result_t result = ui_vocab_key(key);
            switch (result.action) {
            case UI_VOCAB_GRADE: {
                if (!xz_vocab_grade(result.item, result.q, result.familiar)) {
                    ESP_LOGW(TAG, "背单词作答队列已满，丢弃 i=%u", result.item);
                    // Resolve the answer locally so the page never waits for a
                    // result that was never queued.
                    ui_vocab_result_t dropped = ui_vocab_grade_dropped();
                    if (dropped.next_page) vocab_next_page();
                }
                // The page just ended inside a larger daily queue: fetch the
                // next 25-word page. The page already shows "加载中…".
                if (result.next_page) vocab_next_page();
                break;
            }
            case UI_VOCAB_EXIT:
                ui_vocab_close();
                xz_vocab_cancel();
                break;
            case UI_VOCAB_RETRY: (void)xz_vocab_retry(); break;
            case UI_VOCAB_CONTINUE: (void)xz_vocab_continue(); break;
            case UI_VOCAB_NEXT_DAY:
                // Completion page UP: tomorrow's plan needs the network. Without
                // Wi-Fi the page shows 需要联网 instead of a request error.
                if (!xz_vocab_next_day()) ui_vocab_show_needs_network();
                break;
            default: break;
            }
            platform_lvgl_unlock();
            return;
        }
        unsigned avatar = 0;
        ui_device_preferences();
        ui_xz_action_t action = ui_xiaozhi_key(key, &avatar);
        if (action == UI_XZ_CARD) {
            ui_card_open();
            platform_lvgl_unlock();
            return;
        }
        if (action == UI_XZ_VOCAB) {
            // 背单词直接取词：小智与 Wi-Fi 保持运行，网络可用即可发请求。
            // （HTTP 优先，TLS 只作兜底；暂停小智反而会让 Wi-Fi/MQTT 掉线。）
            ui_vocab_open();
            if (!xz_vocab_fetch()) ui_vocab_show_error(VOCAB_ERROR_SERVICE);
            platform_lvgl_unlock();
            return;
        }
        if (action == UI_XZ_EXIT) { xz_update_next = false; xiaozhi_stop(); xz_restart = false; xz_leaving = true; resume_setup_after_sleep = false; }
        if (action == UI_XZ_AVATAR) {
            xiaozhi_avatar(avatar);
            xz_view_t view; xiaozhi_snapshot(&view);
            ui_xiaozhi_update(&view, companion_avatar(view.avatar));
        }
        platform_lvgl_unlock();
        if (action == UI_XZ_HOME || action == UI_XZ_GRID) {
            // Unified back from the root conversation page: stop the voice stack
            // and hand the same page back as the standby home (or home + grid).
            xz_update_next = false; xiaozhi_stop(); xz_restart = false;
            xz_leaving = false; resume_setup_after_sleep = false;
            xz_home_return = action;
        }
        else if (XZ_INSTALLER_ENTRY_ENABLED && action == UI_XZ_CHECK_INSTALLER) {
            installer_status = C.restart_device && C.installer_status
                ? C.installer_status(C.user) : XZ_INSTALLER_RETRY;
        } else if (action == UI_XZ_RESTART_DEVICE ||
                   (XZ_INSTALLER_ENTRY_ENABLED && action == UI_XZ_ENTER_INSTALLER &&
                    key == UI_PLAY_UP_HOLD && installer_status == XZ_INSTALLER_READY)) {
            // Recovery 592 samples the physical UP line across reset; its
            // protected bootloader is retained when a play is installed.
            xiaozhi_stop();
            if (C.restart_device) C.restart_device(C.user);
        }
        else if (action == UI_XZ_UPDATE || action == UI_XZ_UPDATE_BACK) {
            bool check = action == UI_XZ_UPDATE;
            xz_restart = !xiaozhi_switch_update(check);
            xz_update_next = xz_restart && check;
            xz_setup = false;
        }
        else if (action == UI_XZ_TALK) xiaozhi_talk();
        else if (action == UI_XZ_RADIO_PREV || action == UI_XZ_RADIO_NEXT) xiaozhi_radio_step(action == UI_XZ_RADIO_PREV ? -1 : 1);
        else if (action == UI_XZ_BEGIN_SETUP) xiaozhi_begin_setup();
        else if (action == UI_XZ_INTERRUPT) xiaozhi_interrupt();
        else if (action == UI_XZ_RESUME) xiaozhi_resume();
        else if (action == UI_XZ_BRIGHTNESS_PREVIEW || action == UI_XZ_BRIGHTNESS_CANCEL) {
            unsigned value = action == UI_XZ_BRIGHTNESS_CANCEL && C.get_brightness ? C.get_brightness(C.user) : avatar;
            if (C.preview_brightness) (void)C.preview_brightness(C.user, value);
        }
        else if (action == UI_XZ_BRIGHTNESS || action == UI_XZ_SLEEP) {
            bool saved = action == UI_XZ_BRIGHTNESS ?
                C.set_brightness && C.set_brightness(C.user, avatar) :
                C.set_sleep_minutes && C.set_sleep_minutes(C.user, avatar);
            if (platform_lvgl_lock(100)) {
                ui_device_preferences();
                ui_xiaozhi_setting_result(saved);
                platform_lvgl_unlock();
            }
        }
        else if (action == UI_XZ_INTERRUPT_MODE || action == UI_XZ_VOLUME) {
            bool saved = action == UI_XZ_VOLUME ? xiaozhi_set_volume(avatar) :
                         xiaozhi_set_natural_interrupt(avatar != 0);
            xz_view_t current; xiaozhi_snapshot(&current);
            if (saved && action == UI_XZ_INTERRUPT_MODE && current.phase != XZ_STANDBY) {
                xiaozhi_stop(); xz_restart = true; xz_setup = false;
            }
            if (platform_lvgl_lock(100)) {
                xz_view_t view; xiaozhi_snapshot(&view);
                ui_xiaozhi_update(&view, companion_avatar(view.avatar));
                ui_xiaozhi_setting_result(saved);
                platform_lvgl_unlock();
            }
        }
        else if (action == UI_XZ_WIFI || action == UI_XZ_CANCEL_SETUP) {
            xz_update_next = false;
            xz_setup = action == UI_XZ_WIFI;
            xz_restart = !(xz_setup ? xiaozhi_switch_setup() : xiaozhi_switch_update(false));
        } else if (action == UI_XZ_RETRY) {
            xz_update_next = false; xiaozhi_stop(); xz_restart = true; xz_setup = false;
        }
        return;
    }
    // 三键不够四方向:单击上/下=上/下,双击上/下=左/右,确定/长按确定不变。
    // 只记录待处理按键(线程安全),由游戏页自己的 LVGL 定时器消费。
    if (mode == UI_PLAY_SNAKE || mode == UI_PLAY_2048) {
        ui_games_key_t game_key;
        if (index == 0 && kind == HAL_BTN_CLICK) game_key = UI_GAMES_KEY_UP;
        else if (index == 1 && kind == HAL_BTN_CLICK) game_key = UI_GAMES_KEY_DOWN;
        else if (index == 0 && kind == HAL_BTN_DOUBLE) game_key = UI_GAMES_KEY_LEFT;
        else if (index == 1 && kind == HAL_BTN_DOUBLE) game_key = UI_GAMES_KEY_RIGHT;
        else if (index == 2 && kind == HAL_BTN_CLICK) game_key = UI_GAMES_KEY_OK;
        else if (index == 2 && kind == HAL_BTN_LONG) game_key = UI_GAMES_KEY_BACK;
        else return;
        ui_games_key(game_key);
        return;
    }
    if (mode == UI_PLAY_MORE) {
        ui_mg_key_t mg_key;
        if (index == 0 && kind == HAL_BTN_CLICK) mg_key = UI_MG_KEY_UP;
        else if (index == 1 && kind == HAL_BTN_CLICK) mg_key = UI_MG_KEY_DOWN;
        else if (index == 0 && kind == HAL_BTN_DOUBLE) mg_key = UI_MG_KEY_LEFT;
        else if (index == 1 && kind == HAL_BTN_DOUBLE) mg_key = UI_MG_KEY_RIGHT;
        else if (index == 2 && kind == HAL_BTN_CLICK) mg_key = UI_MG_KEY_OK;
        else if (index == 2 && kind == HAL_BTN_LONG) mg_key = UI_MG_KEY_BACK;
        else if (index == 0 && kind == HAL_BTN_LONG) mg_key = UI_MG_KEY_UP_HOLD;
        else if (index == 1 && kind == HAL_BTN_LONG) mg_key = UI_MG_KEY_DOWN_HOLD;
        else return;
        ui_minigames_key(mg_key);
        return;
    }
    if (mode == UI_PLAY_TOOLS) {
        ui_tools_key_t tool_key;
        if (index == 0 && kind == HAL_BTN_CLICK) tool_key = UI_TOOLS_KEY_UP;
        else if (index == 1 && kind == HAL_BTN_CLICK) tool_key = UI_TOOLS_KEY_DOWN;
        else if (index == 0 && kind == HAL_BTN_DOUBLE) tool_key = UI_TOOLS_KEY_LEFT;
        else if (index == 1 && kind == HAL_BTN_DOUBLE) tool_key = UI_TOOLS_KEY_RIGHT;
        else if (index == 2 && kind == HAL_BTN_CLICK) tool_key = UI_TOOLS_KEY_OK;
        else if (index == 2 && kind == HAL_BTN_LONG) tool_key = UI_TOOLS_KEY_BACK;
        else return;
        ui_tools_key(tool_key);
        return;
    }
    bool back = index == 2 && kind == HAL_BTN_LONG;
    ui_play_key_t key;
    if (back) key = UI_PLAY_BACK;
    else if (index == 0 && kind == HAL_BTN_PRESS) key = UI_PLAY_UP;
    else if (index == 1 && kind == HAL_BTN_PRESS) key = UI_PLAY_DOWN;
    else if (index == 2 && kind == HAL_BTN_CLICK) key = UI_PLAY_OK;
    else return;
    if (mode == UI_PLAY_DODGE) {
        ui_game_key((ui_game_key_t)key);
        return;
    }
    bool answer_return = mode == UI_PLAY_ANSWER && (back || key == UI_PLAY_OK);
    if (answer_return) mic_stop();
    if (!platform_lvgl_lock(300)) return;
    if (mode == PLAY_MENU) ui_plays_menu_key(key);
    else if (mode == UI_PLAY_CONNECT && (back || key == UI_PLAY_OK)) {
        ui_button_guide_close();
        child_exited(NULL);
    }
    else if (answer_return) child_exited(NULL);
    platform_lvgl_unlock();
}
static void ui_device_preferences(void) {
    if (XZ_INSTALLER_ENTRY_ENABLED) ui_xiaozhi_set_installer_status(installer_status);
    ui_xiaozhi_set_device_settings(C.get_brightness ? C.get_brightness(C.user) : 100,
                                  C.get_sleep_minutes ? C.get_sleep_minutes(C.user) : 5);
}
static void ads_show_view(void) {
    wifi_ads_view_t view;
    wifi_ads_view(&view);
    ui_ads_view_t shown;
    memset(&shown, 0, sizeof shown);
    shown.ap_on = view.ap_on;
    shown.enabled = view.enabled;
    shown.current = view.current;
    shown.count = view.count;
    shown.interval_s = view.interval_s;
    snprintf(shown.ssid, sizeof shown.ssid, "%s", view.ssid);
    snprintf(shown.name, sizeof shown.name, "%s", view.ad.name);
    snprintf(shown.desc, sizeof shown.desc, "%s", view.ad.desc);
    ui_ads_set_view(&shown);
}
static void refresh(uint64_t now) {
    int mode = atomic_load(&active);
    if (mode == PLAY_CLOSED || mode == PLAY_MENU || mode == UI_PLAY_DODGE ||
        mode == UI_PLAY_SNAKE || mode == UI_PLAY_2048 || mode == UI_PLAY_MORE ||
        mode == UI_PLAY_TOOLS) return;
    if (!platform_lvgl_lock(100)) return;
    mode = atomic_load(&active); // A child may have exited while this worker waited.
    // Apply vocabulary results even when the page is no longer visible, so a
    // READY payload that raced with closing is freed instead of leaked.
    if (mode == UI_PLAY_XIAOZHI) vocab_drain_events();
    if (mode == PLAY_HOME) {
        // The home owns no worker-driven animation; refresh the network badge
        // and free/apply any vocabulary result that raced with closing.
        vocab_drain_events();
        if (ui_home_music_active()) {
            media_state_t state = xz_music_state();
            if (state == MEDIA_STATE_IDLE) state = MEDIA_STATE_LOADING;
            ui_home_music_update(state, xz_music_titles(), xz_music_count());
        }
        ui_home_set_network(xiaozhi_wifi_online());
        platform_lvgl_unlock();
        return;
    }
    if (mode == UI_PLAY_ADS) {
        ads_show_view();
        platform_lvgl_unlock();
        return;
    }
    if (mode == UI_PLAY_ANSWER) {
        ab_session_view_t view = ab_session_view(&session);
        ui_plays_answer(&view, ab_audio_level_units(meter.summary.current_centidbfs), now);
    } else if (mode == UI_PLAY_CLICKER) {
        platform_clicker_snapshot_t snapshot; platform_clicker_snapshot(&snapshot);
        if (snapshot.status == PLATFORM_CLICKER_READY &&
            !(clicker_touch ? snapshot.touch_ready : clicker_phone ? snapshot.mouse_ready : snapshot.keyboard_ready))
            snapshot.status = PLATFORM_CLICKER_PAIRING;
        ui_click_view_t view = {.phone_mode = clicker_phone, .touch_mode = clicker_touch, .scroll_reversed = clicker_scroll_reversed, .status = (ui_click_status_t)snapshot.status,
            .sent = snapshot.sent, .failed = snapshot.failed, .name = snapshot.name};
        ui_plays_clicker(&view);
    } else if (mode == UI_PLAY_XIAOZHI) {
        ui_device_preferences();
        xz_view_t view; xiaozhi_snapshot(&view);
#if PASSPORT_XIAOZHI_EN
        if (xz_leaving) { view.phase = XZ_CLOUD; strcpy(view.detail, "Returning, please wait..."); view.revision++; }
#else
        if (xz_leaving) { view.phase = XZ_CLOUD; strcpy(view.detail, "正在返回玩法，请稍候"); view.revision++; }
#endif
        ui_xiaozhi_update(&view, companion_avatar(view.avatar));
        if (view.phase == XZ_WELCOME && ui_xiaozhi_welcome_drawn()) xiaozhi_welcome_shown();
    } else if (mode == UI_PLAY_CONNECT &&
               atomic_load(&config_connections) != connect_open_generation) {
        ui_button_guide_close();
        ui_plays_close();
    }
    platform_lvgl_unlock();
}
static void pause_voice_for_sleep(void) {
    if (atomic_load(&active) == UI_PLAY_XIAOZHI && !xz_leaving && !voice_check_return_home) {
        if (!resume_setup_after_sleep && !xiaozhi_stopped()) {
            xz_view_t current;
            xiaozhi_snapshot(&current);
            if (current.phase == XZ_SETUP) resume_setup_after_sleep = true;
            if (current.phase == XZ_UPDATE_RESULT || current.phase == XZ_UPDATING) {
                xz_update_next = true; xz_restart = true; xz_setup = false;
            } else if (current.phase == XZ_WELCOME || current.phase == XZ_STANDBY || current.phase == XZ_RECONNECT_WIFI) {
                xz_update_next = false;
                xz_restart = true; xz_setup = false;
            }
        }
        // If a key cancels the sleep handshake, reopen the same setup page.
        if (resume_setup_after_sleep) { xz_update_next = false; xz_restart = true; xz_setup = true; }
    } else {
        xz_update_next = false;
        xz_restart = false;
    }
    xiaozhi_stop();
}

static void worker(void *arg) {
    (void)arg;
    uint64_t last_render = 0;
    bool last_output_active = false;
    int pending_launch = -1;
    uint32_t pending_launch_generation = 0;
    for (;;) {
        xiaozhi_service();
        if (voice_check_return_home && atomic_load(&active) == PLAY_CLOSED) {
            voice_check_deadline = 0; voice_check_return_home = false;
            atomic_store(&voice_check_pending, false);
            xiaozhi_stop();
        }
        if (voice_check_deadline &&
            (now_ms() >= voice_check_deadline ||
             (atomic_load(&active) == UI_PLAY_XIAOZHI && !xz_restart && xiaozhi_stopped()) ||
             play_sleep_blocked(&sleep_gate))) {
            // This deadline lives on the device, so loss of the serial host
            // cannot leave an automatically started conversation running.
            xiaozhi_stop(); xz_restart = false;
            pending_launch = -1; voice_check_deadline = 0;
            if (atomic_load(&active) == UI_PLAY_XIAOZHI) xz_leaving = true;
        }
        if (play_sleep_frozen(&sleep_gate)) { vTaskDelay(pdMS_TO_TICKS(25)); continue; }
        // The app layer owns the Wi-Fi station. The voice worker (voice page,
        // update check, provisioning) and the advertisement AP borrow the
        // radio; every other page hands it back to the background manager,
        // which keeps the saved network online.
        int wifi_page = atomic_load(&active);
        if (wifi_page == UI_PLAY_XIAOZHI || wifi_page == UI_PLAY_ADS ||
            !xiaozhi_stopped() || play_sleep_blocked(&sleep_gate))
            app_net_suspend();
        else if (!xz_restart)
            app_net_resume();
        sync_clicker_owner();
        if (xz_leaving && xiaozhi_stopped() && platform_lvgl_lock(100)) {
            xz_view_t view; xiaozhi_snapshot(&view);
            bool back_home = home_available;
            if (C.voice_home && !back_home) {
                // A bounded serial check must stop its microphone, but must
                // never reveal the legacy selector/profile in this edition.
                ui_xiaozhi_update(&view, companion_avatar(view.avatar));
                voice_check_deadline = 0; voice_check_return_home = false;
                atomic_store(&voice_check_pending, false);
            } else if (view.restart_required && !xz_exit_fault_shown) {
                // Show a restore failure once before leaving. A subsequent
                // return press remains available; the radio refuses retries.
                xz_exit_fault_shown = true;
                ui_xiaozhi_update(&view, companion_avatar(view.avatar));
            } else {
                // The card/vocabulary overlay sits above the XiaoZhi screen;
                // drop it before the page is destroyed or reused as home.
                if (ui_vocab_is_active()) { ui_vocab_close(); xz_vocab_cancel(); }
                if (ui_card_is_active()) ui_card_close();
                xz_music_release(); // the music list is only needed while playing
                if (back_home) {
                    // The XiaoZhi page is the home page: keep it and show the
                    // standby layer again instead of deleting the screen.
                    xz_home_return = 0;
                    atomic_store(&active, PLAY_HOME);
                    if (media_return_grid) {
                        media_return_grid = false;
                        ui_home_show_grid();
                    } else ui_xiaozhi_show_home();
                } else {
                    ui_xiaozhi_close();
                    child_exited(NULL);
                }
            }
            xz_leaving = false;
            platform_lvgl_unlock();
        }
        if (xz_home_return && xiaozhi_stopped() && platform_lvgl_lock(100)) {
            int target = xz_home_return; xz_home_return = 0;
            if (ui_vocab_is_active()) { ui_vocab_close(); xz_vocab_cancel(); }
            if (ui_card_is_active()) ui_card_close();
            xz_music_release();
            atomic_store(&active, PLAY_HOME);
            play_origin = PLAY_HOME;
            ui_home_show();
            ui_xiaozhi_show_home();
            if (target == UI_XZ_GRID) ui_home_show_grid();
            xz_leaving = false;
            platform_lvgl_unlock();
        }
        if (voice_check_return_home && !voice_check_deadline && xiaozhi_stopped() &&
            (atomic_load(&active) == PLAY_MENU || atomic_load(&active) == PLAY_HOME) &&
            platform_lvgl_lock(100)) {
            if (atomic_load(&active) == PLAY_MENU) ui_plays_close();
            voice_check_return_home = false;
            atomic_store(&voice_check_pending, false);
            platform_lvgl_unlock();
        }
        if (atomic_load(&active) != UI_PLAY_XIAOZHI) {
            xiaozhi_stop(); xz_restart = false;
        } else if (play_sleep_blocked(&sleep_gate)) {
            pause_voice_for_sleep();
        } else if (xz_restart && xiaozhi_stopped()) {
            xz_restart = false; resume_setup_after_sleep = false;
            if (xz_update_next) { xz_update_next = false; (void)xiaozhi_start_update(); }
            else (void)xiaozhi_start(xz_setup);
        }
        // Advertisement mode owns the radio only once the voice stack (and its
        // STA link) has fully stopped. Start/stop stays outside the LVGL lock.
        if (atomic_load(&active) == UI_PLAY_ADS) {
            if (ads_need_start && xiaozhi_stopped()) {
                ads_need_start = false;
                // The advertisement portal needs the radio exclusively: stop
                // the BLE radio as well so its buffers are available for AP,
                // DNS and the portal sockets.
                app_net_suspend();
                xiaozhi_wifi_disconnect();
                (void)platform_ble_voice_pause();
                ads_started = wifi_ads_start();
                if (ads_started && platform_lvgl_lock(100)) {
                    ads_show_view();
                    platform_lvgl_unlock();
                }
            }
            if (ads_quit) {
                ads_quit = false;
                if (ads_started || wifi_ads_running()) {
                    wifi_ads_stop();
                    ads_started = false;
                }
                (void)platform_ble_voice_resume();
                if (platform_lvgl_lock(100)) {
                    exited(NULL);
                    ui_ads_close();
                    platform_lvgl_unlock();
                }
            }
        } else if (ads_started) {
            wifi_ads_stop();
            ads_started = false;
            ads_need_start = false;
            ads_quit = false;
            (void)platform_ble_voice_resume();
        }
        if (atomic_exchange(&abort_microphone, false)) {
            cancel_microphone();
        }
        sync_microphone_owner();
        play_event_t event;
        // Queue input wakes this task immediately. Home/menu only need the
        // 500 ms model refresh; keep existing timing inside plays and for
        // transitions and sleep preparation. PCM reads provide their own
        // pacing while recording.
        int mode = atomic_load(&active);
        bool timely = (mode != PLAY_CLOSED && mode != PLAY_MENU && mode != PLAY_HOME) ||
                      pending_launch >= 0 || play_sleep_blocked(&sleep_gate);
        TickType_t wait = mic_owned ? 0 : pdMS_TO_TICKS(timely ? 25 : 500);
        if (xQueueReceive(queue, &event, wait) == pdTRUE) {
            switch (event.kind) {
                case EVENT_KEY: button(&event); break;
                case EVENT_SELECT:
                    if (event.generation == atomic_load(&input_generation)) {
                        pending_launch = event.value; pending_launch_generation = event.generation;
                    }
                    break;
                case EVENT_VOICE_CHECK:
                    if (event.generation != atomic_load(&input_generation) ||
                        play_sleep_blocked(&sleep_gate) || !xiaozhi_stopped() ||
                        (atomic_load(&active) != PLAY_MENU && atomic_load(&active) != PLAY_HOME &&
                         atomic_load(&active) != UI_PLAY_XIAOZHI) ||
                        now_ms() >= event.at_ms + 45000u) {
                        atomic_store(&voice_check_pending, false);
                        break;
                    }
                    voice_check_deadline = event.at_ms + 45000u;
                    voice_check_return_home = true;
                    if (atomic_load(&active) == PLAY_MENU || atomic_load(&active) == PLAY_HOME) {
                        pending_launch = UI_PLAY_XIAOZHI;
                        pending_launch_generation = event.generation;
                    } else { xz_restart = true; xz_setup = false; xz_leaving = false; }
                    break;
            }
        }
        if (pending_launch_generation != atomic_load(&input_generation)) pending_launch = -1;
        if (pending_launch >= 0 && !play_sleep_blocked(&sleep_gate) && launch(pending_launch)) pending_launch = -1;
        drain_scores();
        sync_microphone_owner();
        uint64_t now = now_ms();
        if (mic_owned) {
            size_t got = 0;
            int error = hal_audio_read(C.audio, mic_frame, sizeof(mic_frame), &got);
            now = now_ms(); // PCM belongs to its frame-end clock, not the time before read.
            sync_microphone_owner();
            if (mic_owned) {
                if (error != 0 || got != sizeof(mic_frame)) {
                    mic_stop();
                    ab_session_audio_error(&session, now);
                } else {
                    ab_audio_meter_push(&meter, mic_frame, 320, 20);
                }
                if (mic_owned && now >= session.view.started_ms &&
                    now - session.view.started_ms >= 15000) mic_finish(now);
            }
            // Only the derived level/duration leaves this iteration. Keep no PCM history.
            memset(mic_frame, 0, sizeof(mic_frame));
        }
        ab_session_tick(&session, now);
        unsigned sleep_ticket = play_sleep_ticket(&sleep_gate);
        if ((sleep_ticket & 3) == 1) {
            cancel_microphone();
            pause_voice_for_sleep();
            if (!xiaozhi_stopped()) continue;
            if (ads_started) { wifi_ads_stop(); ads_started = false; (void)platform_ble_voice_resume(); }
            // Set the marker before the platform call: cancellation may arrive
            // either side of disabling HID, including while PREPARING (not READY).
            if (clicker_enabled) clicker_sleep_paused = true;
            platform_clicker_set_active(false);
            // Freeze the timer-driven game before draining its final result.
            if (!platform_lvgl_lock(100)) continue;
            ui_game_pause_for_sleep();
            ui_games_pause_for_sleep();
            ui_minigames_pause_for_sleep();
            ui_tools_pause_for_sleep();
            // A network page cannot survive deep sleep; close it before any
            // request result tries to touch deleted labels.
            if (ui_vocab_is_active()) { ui_vocab_close(); xz_vocab_cancel(); }
            platform_lvgl_unlock();
            drain_scores();
            (void)play_sleep_publish(&sleep_gate, sleep_ticket);
            continue;
        }
        int page = atomic_load(&active);
        unsigned interval = page == UI_PLAY_ANSWER ? 50 : page == UI_PLAY_XIAOZHI ? 100 : 500;
        bool output_active = page == UI_PLAY_XIAOZHI && xiaozhi_output_active();
        if (output_active != last_output_active || now >= last_render + interval) {
            refresh(now); last_render = now; last_output_active = output_active;
        }
    }
}
bool app_plays_init(const app_plays_config_t *config) {
    if (!config || queue) return false;
    C = *config;
    xz_config_t voice = {.audio = C.audio, .acquire_audio = C.acquire_audio,
        .release_audio = C.release_audio, .portal_activity = C.portal_activity,
        .pause_radio = platform_ble_voice_pause,
        .resume_radio = platform_ble_voice_resume, .get_volume = C.get_volume,
        .set_volume = C.set_volume, .user = C.user, .get_brightness = C.get_brightness,
        .set_brightness = C.set_brightness};
    xiaozhi_init(&voice);
    ab_session_init(&session); ab_audio_meter_reset(&meter); ab_answer_picker_init(&picker);
    mic_owned = false;
    clicker_enabled = clicker_sleep_paused = false;
    queue = xQueueCreate(16, sizeof(play_event_t));
    if (!queue) return false;
    if (xTaskCreate(worker, "plays", 8192, NULL, 4, NULL) != pdPASS) {
        vQueueDelete(queue); queue = NULL; return false;
    }
    ui_game_set_result_cb(score_event, NULL);
    ui_games_set_result_cb(score_event, NULL);
    ui_minigames_set_result_cb(score_event, NULL);
    ESP_LOGI(TAG, "玩法就绪");
    return true;
}
bool app_plays_open(int best) {
    if (!queue || atomic_load(&active) != PLAY_CLOSED) return false;
    best_score = best;
    atomic_fetch_add(&input_generation, 1);
    atomic_store(&active, PLAY_MENU);
    ui_plays_open(select_play, exited, NULL);
    return true;
}
bool app_plays_open_home(int best) {
    if (!queue || atomic_load(&active) != PLAY_CLOSED) return false;
    best_score = best;
    atomic_fetch_add(&input_generation, 1);
    if (!ui_home_open()) return false;
    // The XiaoZhi standby page is the home page; the soft-skin grid is opened
    // from it by DOWN and the conversation starts on it in place.
    ui_xiaozhi_open_home(companion_avatar(0));
    xz_home_return = 0;
    home_available = true;
    play_origin = PLAY_HOME;
    atomic_store(&active, PLAY_HOME);
    if (C.home_opened) C.home_opened(C.user);
    return true;
}
bool app_plays_home_active(void) {
    return home_available && atomic_load(&active) == PLAY_HOME;
}
bool app_plays_active(void) { return atomic_load(&active) != PLAY_CLOSED; }
bool app_plays_open_xiaozhi(int best) {
    if (!app_plays_open(best)) return false;
    // Reuse the worker's normal, generation-checked launch. No network work
    // runs under LVGL; the hidden menu releases its children immediately.
    ui_plays_suspend();
    if (post(EVENT_SELECT, UI_PLAY_XIAOZHI, 0)) return true;
    ui_plays_close();
    return false;
}
bool app_plays_voice_busy(void) {
    if (atomic_load(&active) != UI_PLAY_XIAOZHI) return false;
    xz_view_t view; xiaozhi_snapshot(&view);
    return view.phase == XZ_UPDATING || view.phase == XZ_INSTALLING_UPDATE || view.phase == XZ_RADIO || view.phase == XZ_FAREWELL || view.phase == XZ_WAKING || view.phase == XZ_LISTEN || view.phase == XZ_THINK || view.phase == XZ_SPEAK ||
        view.phase == XZ_BOOT || (view.phase == XZ_WELCOME && view.output_active) ||
        view.phase == XZ_BIND || view.phase == XZ_WIFI || view.phase == XZ_CLOUD;
}
bool app_plays_clicker_active(void) { return atomic_load(&active) == UI_PLAY_CLICKER; }
void app_plays_button(int index, hal_btn_event_t event) {
    if (index < 0 || index >= 3 || !app_plays_active() || play_sleep_blocked(&sleep_gate)) return;
    uint32_t generation = atomic_load(&input_generation);
    if (event == HAL_BTN_PRESS) key_generation[index] = generation;
    if (key_generation[index] != generation) return;
    play_event_t key = {.kind = EVENT_KEY, .value = index, .argument = event,
                        .at_ms = now_ms(), .generation = key_generation[index]};
    if (xQueueSend(queue, &key, 0) != pdTRUE) atomic_store(&abort_microphone, true);
}
bool app_plays_prepare_sleep(void) {
    return !queue || play_sleep_request(&sleep_gate);
}
bool app_plays_commit_sleep(void) {
    return !queue || play_sleep_commit(&sleep_gate);
}
void app_plays_cancel_sleep(void) {
    (void)play_sleep_cancel(&sleep_gate);
}
