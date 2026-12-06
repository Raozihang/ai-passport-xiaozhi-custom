// Streaming "my music" playlist parser. The server body is fed in arbitrary
// chunks: one shot, one byte at a time, and across a row boundary. The parser
// must fill the caller's fixed track array, reject unusable rows, and never
// require the whole document in memory.
#include "services/media_list.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static const char *const SAMPLE =
    "{\"ok\":true,\"tracks\":["
    "{\"title\":\"夜空中最亮的星\",\"artist\":\"A\",\"file\":\"/music/a.mp3\",\"size\":123},"
    "{\"title\":\"Take Me Home\",\"artist\":\"B\",\"file\":\"/music/b.mp3\",\"size\":456},"
    "{\"title\":\"bad row without file\",\"artist\":\"C\"},"
    "{\"title\":\"relative file\",\"file\":\"music/c.mp3\"},"
    "{\"file\":\"/music/no-title.mp3\"},"
    "{\"title\":\"last one\",\"artist\":\"D\",\"file\":\"/music/d.mp3\",\"size\":7}"
    "]}";

static media_track_t tracks[MEDIA_TRACK_MAX];
static media_list_t list;

static void fresh(void) {
    media_list_init(&list, tracks, MEDIA_TRACK_MAX, "http://host:8443");
}

static void whole_body(void) {
    fresh();
    assert(media_list_feed(&list, SAMPLE, strlen(SAMPLE)));
    assert(list.done && !list.bad);
    assert(list.count == 3);
    assert(!strcmp(tracks[0].title, "夜空中最亮的星"));
    assert(!strcmp(tracks[0].url, "http://host:8443/music/a.mp3"));
    assert(!strcmp(tracks[1].title, "Take Me Home"));
    assert(!strcmp(tracks[1].url, "http://host:8443/music/b.mp3"));
    assert(!strcmp(tracks[2].title, "last one"));
}

static void single_byte_chunks(void) {
    fresh();
    for (size_t i = 0; i < strlen(SAMPLE); i++)
        assert(media_list_feed(&list, SAMPLE + i, 1));
    assert(list.done && !list.bad);
    assert(list.count == 3);
    assert(!strcmp(tracks[2].url, "http://host:8443/music/d.mp3"));
}

static void chunk_boundaries(void) {
    // Split in the middle of the "tracks" key, a title, and an escape-wise
    // awkward place; every split must give the same result.
    size_t length = strlen(SAMPLE);
    for (size_t split = 1; split < length; split += 7) {
        fresh();
        assert(media_list_feed(&list, SAMPLE, split));
        assert(media_list_feed(&list, SAMPLE + split, length - split));
        assert(list.done && !list.bad);
        assert(list.count == 3);
    }
}

static void empty_playlist(void) {
    const char *body = "{\"ok\":true,\"tracks\":[]}";
    fresh();
    assert(media_list_feed(&list, body, strlen(body)));
    assert(list.done && !list.bad && list.count == 0);
}

static void prefix_objects_are_ignored(void) {
    const char *body =
        "{\"ok\":true,\"meta\":{\"tracks\":7},\"tracks\":[{\"title\":\"t\",\"file\":\"/m/1.mp3\"}]}";
    fresh();
    assert(media_list_feed(&list, body, strlen(body)));
    assert(list.count == 1 && !strcmp(tracks[0].url, "http://host:8443/m/1.mp3"));
}

static void capacity_is_bounded(void) {
    char body[8192];
    size_t used = (size_t)snprintf(body, sizeof body, "{\"tracks\":[");
    for (unsigned i = 0; i < 70; i++)
        used += (size_t)snprintf(body + used, sizeof body - used,
                                 "%s{\"title\":\"t%u\",\"file\":\"/m/%u.mp3\"}", i ? "," : "", i, i);
    snprintf(body + used, sizeof body - used, "]}");
    fresh();
    assert(media_list_feed(&list, body, strlen(body)));
    assert(!list.bad && list.count == MEDIA_TRACK_MAX && list.done);
}

static void escapes_and_limits(void) {
    char long_title[MEDIA_TITLE_MAX + 2];
    memset(long_title, 'x', sizeof long_title - 1);
    long_title[sizeof long_title - 1] = 0;
    char body[512];
    // A 33-byte title (over the 32-byte limit) must be dropped; the escaped
    // quote must survive literally and a same-size title must fit.
    snprintf(body, sizeof body,
             "{\"tracks\":[{\"title\":\"%s\",\"file\":\"/m/long.mp3\"},"
             "{\"title\":\"a\\\"b\",\"file\":\"/m/quote.mp3\"},"
             "{\"title\":\"12345678901234567890123456789012\",\"file\":\"/m/32.mp3\"}]}",
             long_title);
    fresh();
    assert(media_list_feed(&list, body, strlen(body)));
    assert(list.count == 2);
    assert(!strcmp(tracks[0].title, "a\"b"));
    assert(!strcmp(tracks[1].title, "12345678901234567890123456789012"));
}

static void url_limits(void) {
    char base[100];
    memset(base, 'h', sizeof base - 1);
    base[sizeof base - 1] = 0;
    media_list_init(&list, tracks, MEDIA_TRACK_MAX, base);
    const char *body = "{\"tracks\":[{\"title\":\"t\",\"file\":\"/music/a.mp3\"}]}";
    assert(media_list_feed(&list, body, strlen(body)));
    assert(list.count == 0); // origin + path cannot fit the 96-byte URL field
}

static void truncated_body(void) {
    fresh();
    assert(media_list_feed(&list, SAMPLE, strlen(SAMPLE) - 3));
    assert(!list.done && !list.bad);
}

int main(void) {
    whole_body();
    single_byte_chunks();
    chunk_boundaries();
    empty_playlist();
    prefix_objects_are_ignored();
    capacity_is_bounded();
    escapes_and_limits();
    url_limits();
    truncated_body();
    puts("media_list: streaming framing, chunk boundaries, bounds and states passed");
    return 0;
}
