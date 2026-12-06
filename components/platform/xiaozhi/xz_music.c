// xz_music.c -- "my music" playlist: bounded GET of the companion playlist.
//
// One small task performs the whole request and publishes an atomic state. The
// body is parsed incrementally by services/media_list.c (1 KiB HTTP chunks, one
// framed object at a time), so the largest dynamic allocation is the 50-track
// cache itself. That cache is released by xz_music_release() when the music
// page or its playback is left; returning to the radio therefore starts from
// the same heap budget as before this feature.
#include "esp_http_client.h"
#include "esp_netif.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "xiaozhi.h"
#include "xz_music.h"
#include "xz_services.h"
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#define MUSIC_TASK_STACK 5120
static const char *TAG = "music";
static media_track_t *s_tracks;
static const char *s_titles[MEDIA_TRACK_MAX];
static xz_station_t s_station;
static unsigned s_count;
static atomic_int s_state = MEDIA_STATE_IDLE;
static atomic_bool s_running;
static atomic_bool s_release;

static esp_err_t on_data(esp_http_client_event_t *event) {
    if (event->event_id == HTTP_EVENT_ON_DATA && event->data_len > 0)
        media_list_feed(event->user_data, event->data, (size_t)event->data_len);
    return ESP_OK;
}

static void publish(media_state_t state, unsigned count) {
    s_count = count;
    for (unsigned i = 0; i < MEDIA_TRACK_MAX; i++)
        s_titles[i] = i < count ? s_tracks[i].title : NULL;
    atomic_store(&s_state, state);
}

static void fetch(void *argument) {
    (void)argument;
    // Root cause of the boot/music crash: opening this page before any network
    // owner ran esp_netif_init() made lwIP assert (tcpip_send_msg_wait_sem).
    // Without a live station there is nothing to fetch, so report it instead of
    // touching sockets at all.
    if (!xiaozhi_wifi_online()) {
        publish(MEDIA_STATE_NET_ERROR, 0);
        atomic_store(&s_running, false);
        vTaskDelete(NULL);
        return;
    }
    esp_netif_init(); // idempotent; the voice worker normally does this first
    media_list_t list;
    media_list_init(&list, s_tracks, MEDIA_TRACK_MAX, XZ_MUSIC_ORIGIN);
    esp_http_client_config_t config = {.url = XZ_MUSIC_ORIGIN "/music/list.json",
                                       .timeout_ms = 8000,
                                       .buffer_size = 1024,
                                       .user_agent = "FoloToy-AI-Passport/2.1",
                                       .event_handler = on_data,
                                       .user_data = &list};
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (client) esp_http_client_set_header(client, "Accept-Encoding", "identity");
    esp_err_t error = client ? esp_http_client_perform(client) : ESP_FAIL;
    int status = client ? esp_http_client_get_status_code(client) : 0;
    if (client)
        esp_http_client_cleanup(client);
    media_state_t state;
    if (error != ESP_OK || status != 200)
        state = xiaozhi_wifi_online() ? MEDIA_STATE_HTTP_ERROR : MEDIA_STATE_NET_ERROR;
    else if (list.bad)
        state = MEDIA_STATE_HTTP_ERROR;
    else if (list.count)
        state = MEDIA_STATE_READY;
    else if (list.done)
        state = MEDIA_STATE_EMPTY;
    else
        state = MEDIA_STATE_HTTP_ERROR;
    ESP_LOGI(TAG, "playlist http=%d err=%d tracks=%u bytes_last=%u", status, (int)error,
             list.count, list.row_used);
    bool release = atomic_load(&s_release);
    if (release) {
        free(s_tracks);
        s_tracks = NULL;
        memset(s_titles, 0, sizeof s_titles);
        s_count = 0;
        atomic_store(&s_state, MEDIA_STATE_IDLE);
        atomic_store(&s_release, false);
    } else {
        publish(state, state == MEDIA_STATE_READY ? list.count : 0);
    }
    atomic_store(&s_running, false);
    vTaskDelete(NULL);
}

void xz_music_load(void) {
    if (atomic_load(&s_state) == MEDIA_STATE_READY)
        return; // A cached list is still valid; the page shows it immediately.
    bool expected = false;
    if (!atomic_compare_exchange_strong(&s_running, &expected, true))
        return;
    atomic_store(&s_release, false);
    if (!s_tracks) {
        s_tracks = malloc(sizeof *s_tracks * MEDIA_TRACK_MAX);
        if (!s_tracks) {
            atomic_store(&s_state, MEDIA_STATE_HTTP_ERROR);
            atomic_store(&s_running, false);
            return;
        }
    }
    memset(s_titles, 0, sizeof s_titles);
    s_count = 0;
    atomic_store(&s_state, MEDIA_STATE_LOADING);
    if (xTaskCreate(fetch, "music", MUSIC_TASK_STACK, NULL, 4, NULL) != pdPASS) {
        free(s_tracks);
        s_tracks = NULL;
        atomic_store(&s_state, MEDIA_STATE_HTTP_ERROR);
        atomic_store(&s_running, false);
    }
}

void xz_music_release(void) {
    if (atomic_load(&s_running)) {
        atomic_store(&s_release, true);
        return;
    }
    free(s_tracks);
    s_tracks = NULL;
    memset(s_titles, 0, sizeof s_titles);
    s_count = 0;
    atomic_store(&s_state, MEDIA_STATE_IDLE);
}

media_state_t xz_music_state(void) { return (media_state_t)atomic_load(&s_state); }

unsigned xz_music_count(void) {
    return atomic_load(&s_state) == MEDIA_STATE_READY ? s_count : 0;
}

const char *xz_music_title(unsigned index) {
    return index < xz_music_count() ? s_tracks[index].title : NULL;
}

const char *const *xz_music_titles(void) { return s_titles; }

const xz_station_t *xz_music_station(unsigned index) {
    if (index >= xz_music_count())
        return NULL;
    memset(&s_station, 0, sizeof s_station);
    memcpy(s_station.name, s_tracks[index].title, strlen(s_tracks[index].title) + 1);
    memcpy(s_station.url, s_tracks[index].url, strlen(s_tracks[index].url) + 1);
    return &s_station;
}
