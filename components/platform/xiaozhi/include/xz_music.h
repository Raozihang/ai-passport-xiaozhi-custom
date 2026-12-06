// xz_music.h -- "my music" playlist fetched from the companion server.
//
// The app worker calls xz_music_load() when the music page opens. A background
// task performs the plain-HTTP GET and publishes a state the page polls. The
// track array lives on the heap only between a successful load and the moment
// the music page (or the playback it launched) is left, so radio playback keeps
// the same heap margin it had before this feature.
#pragma once
#include "services/media_list.h"
#include <stdbool.h>
#include <stdint.h>

// Starts a fetch unless one is already in flight or the list is still cached.
// The page polls xz_music_state(); no event queue is involved.
void xz_music_load(void);
// Frees a cached list (deferred to the fetch task if a request is in flight).
void xz_music_release(void);
media_state_t xz_music_state(void);
unsigned xz_music_count(void);
const char *xz_music_title(unsigned index);
// Stable pointer array for the list page; valid until release/next load.
const char *const *xz_music_titles(void);
