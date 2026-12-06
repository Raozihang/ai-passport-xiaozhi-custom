// media_list.h -- bounded streaming parser for the "my music" playlist.
//
// The music server returns a small JSON document:
//   {"ok":true,"tracks":[{"title":"..","artist":"..","file":"/music/x.mp3","size":n}, ...]}
// The firmware must not buffer the whole body or parse it with one big
// allocation: this parser consumes 1 KiB HTTP chunks, frames one object at a
// time into a small row buffer, and copies only the two fields the device
// uses into a fixed-capacity track array supplied by the caller.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#define MEDIA_TITLE_MAX 32   /* bytes, content only */
#define MEDIA_URL_MAX 96     /* bytes, full http:// URL */
#define MEDIA_TRACK_MAX 50
#define MEDIA_ROW_MAX 336

typedef enum {
    MEDIA_STATE_IDLE = 0,   /* no request yet */
    MEDIA_STATE_LOADING = 1,
    MEDIA_STATE_READY = 2,
    MEDIA_STATE_EMPTY = 3,
    MEDIA_STATE_NET_ERROR = 4,
    MEDIA_STATE_HTTP_ERROR = 5,
} media_state_t;

typedef struct {
    char title[MEDIA_TITLE_MAX + 1];
    char url[MEDIA_URL_MAX + 1];
} media_track_t;

typedef struct {
    media_track_t *tracks;
    unsigned capacity, count;
    const char *base;      /* origin without a trailing slash */
    char row[MEDIA_ROW_MAX];
    unsigned row_used, brace;
    char window[16];
    unsigned window_used;
    bool in_tracks, string, slash, bad, done;
} media_list_t;

// Binds the parser to caller-owned storage. base is copied by pointer and must
// stay valid for the lifetime of the parse (firmware passes a string literal).
void media_list_init(media_list_t *list, media_track_t *tracks, unsigned capacity,
                     const char *base);
// Feeds the next body fragment. Safe for arbitrary chunk boundaries and for
// nested objects before the "tracks" array. Returns false once framing is
// hopeless; callers may keep feeding and inspect list->bad afterwards.
bool media_list_feed(media_list_t *list, const char *data, size_t size);
