#include "services/media_list.h"
#include <string.h>

void media_list_init(media_list_t *list, media_track_t *tracks, unsigned capacity,
                     const char *base) {
    if (!list)
        return;
    memset(list, 0, sizeof *list);
    list->tracks = tracks;
    list->capacity = tracks ? capacity : 0;
    list->base = base ? base : "";
}

// Copies one quoted string field out of a framed object. Only the server's own
// ASCII keys are searched; control characters and unterminated strings reject
// the field. Escapes are copied literally (the playlist never needs them).
static bool field(const char *row, const char *key, char *out, size_t cap) {
    char pattern[24];
    size_t key_len = strlen(key);
    if (key_len + 3 > sizeof pattern)
        return false;
    pattern[0] = '"';
    memcpy(pattern + 1, key, key_len);
    pattern[key_len + 1] = '"';
    pattern[key_len + 2] = 0;
    const char *p = strstr(row, pattern);
    if (!p)
        return false;
    p += key_len + 2;
    while (*p == ' ' || *p == '\t' || *p == ':' || *p == '\r' || *p == '\n')
        p++;
    if (*p != '"')
        return false;
    p++;
    size_t used = 0;
    while (*p && *p != '"') {
        if (*p == '\\' && p[1])
            p++;
        unsigned char c = (unsigned char)*p;
        if (c < 32 || used + 1 >= cap)
            return false;
        out[used++] = (char)c;
        p++;
    }
    if (*p != '"' || !used)
        return false;
    out[used] = 0;
    return true;
}

static bool url_safe(const char *file) {
    if (file[0] != '/')
        return false;
    for (const char *p = file; *p; p++)
        if ((unsigned char)*p <= 32 || *p == '"' || *p == '\\')
            return false;
    return true;
}

static void complete_row(media_list_t *list) {
    if (list->row_used >= sizeof list->row || list->count >= list->capacity)
        return;
    list->row[list->row_used] = 0;
    char title[MEDIA_TITLE_MAX + 1], file[MEDIA_URL_MAX + 1];
    if (!field(list->row, "title", title, sizeof title) ||
        !field(list->row, "file", file, sizeof file) || !url_safe(file))
        return;
    size_t base_len = strlen(list->base), file_len = strlen(file);
    if (!base_len || base_len + file_len > MEDIA_URL_MAX)
        return;
    media_track_t *track = &list->tracks[list->count];
    memcpy(track->title, title, strlen(title) + 1);
    memcpy(track->url, list->base, base_len);
    memcpy(track->url + base_len, file, file_len + 1);
    list->count++;
}

bool media_list_feed(media_list_t *list, const char *data, size_t size) {
    if (!list || !data || list->bad)
        return false;
    for (size_t i = 0; i < size; i++) {
        char c = data[i];
        if (!list->in_tracks) {
            // Look for the "tracks" key followed by its array opener. The
            // ring is intentionally tiny: keys are short and no other text
            // needs remembering.
            if (list->window_used + 1 < sizeof list->window)
                list->window[list->window_used++] = c;
            else {
                memmove(list->window, list->window + 1, sizeof list->window - 2);
                list->window[sizeof list->window - 2] = c;
            }
            list->window[list->window_used] = 0;
            if (c == '[' && strstr(list->window, "\"tracks\"")) {
                list->in_tracks = true;
                list->window_used = 0;
                list->window[0] = 0;
            }
            continue;
        }
        if (!list->brace) {
            if (c == '{') {
                list->brace = 1;
                list->row_used = 0;
                list->row[list->row_used++] = c;
                list->string = list->slash = false;
            } else if (c == ']') {
                list->done = true;
                list->in_tracks = false;
                break;
            }
            continue;
        }
        if (list->row_used < sizeof list->row)
            list->row[list->row_used++] = c;
        else
            list->row_used = sizeof list->row; // reject this row, keep framing
        if (list->string) {
            if (list->slash)
                list->slash = false;
            else if (c == '\\')
                list->slash = true;
            else if (c == '"')
                list->string = false;
        } else if (c == '"') {
            list->string = true;
        } else if (c == '{') {
            list->brace++;
        } else if (c == '}' && !--list->brace) {
            complete_row(list);
            if (list->count >= list->capacity) {
                // Enough tracks for the page; no need to keep reading.
                list->done = true;
                return true;
            }
        }
    }
    return true;
}
