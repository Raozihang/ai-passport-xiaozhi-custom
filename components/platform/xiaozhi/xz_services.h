#pragma once
#include "cJSON.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* All calls and the selected station belong to the voice worker. */
typedef struct {
  char name[64], region[64];
  int32_t lat_e5, lon_e5;
} xz_city_t;
typedef struct {
  char name[80], url[256];
} xz_station_t;
/* Companion playlist origin. The list and its MP3 files are served over plain
 * HTTP on this explicit origin; xz_web.c trusts exactly this prefix. */
#define XZ_MUSIC_ORIGIN "http://103.116.246.203:8443"
typedef bool (*xz_body_fn)(const char *data, size_t length, void *context);
/* A visitor returning false finishes an otherwise successful transfer early. */
bool xz_http_visit(const char *url, xz_body_fn receive, void *context);
bool xz_url_public(const char *url);
bool xz_home_load(xz_city_t *city);
bool xz_home_save(const xz_city_t *city);
uint64_t xz_online_seconds(void);
bool xz_online_cancelled(void);

bool xz_weather_query(const cJSON *args, char *reply, size_t capacity);
bool xz_stock_query(const cJSON *args, char *reply, size_t capacity);
cJSON *xz_read_json(const char *url, size_t limit);
void xz_weather_release_task_cache(void);
bool xz_radio_query(const cJSON *args, bool play, char *reply, size_t capacity);
bool xz_radio_queued(void);
const xz_station_t *xz_radio_select(int step);
// Built-in preset catalog for the city-radio page (UI order == preset index).
unsigned xz_radio_preset_count(void);
const char *const *xz_radio_preset_names(void);
// Makes the preset catalog current and returns that preset (for UI-started play).
const xz_station_t *xz_radio_force(unsigned preset);
// One track of the cached "my music" playlist; owned by xz_music.c.
const xz_station_t *xz_music_station(unsigned index);
void xz_radio_unqueue(void);
void xz_radio_forget(void);
const char *xz_arg_text(const cJSON *args, const char *key);
bool xz_url_encode(char *out, size_t capacity, const char *text);
