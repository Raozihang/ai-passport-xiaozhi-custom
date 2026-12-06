#include "xz_prompt.h"
#include "services/adpcm.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "xz_rice.h"
#ifdef ESP_PLATFORM
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#endif

/* Prompt assets are Flash-mapped.  The 12.96 KiB boot chime is ADPCM-decoded
 * while the boot animation streams A4 masks from the same SPI Flash, and every
 * cache miss during a DMA refill can starve the I2S queue, which is audible as
 * a stuttering chime.  Small ADPCM prompts are therefore staged into RAM before
 * decoding starts, so playback itself never touches Flash.  The refill loop also
 * raises the calling task above the LVGL renderer (task priority 4 on the
 * single-core C3) while it runs: at boot xz_play_prompt is called from the
 * low-priority main task, which a long animation frame can otherwise keep
 * blocked past the 52 ms I2S DMA budget.  Both steps are best effort: a failed
 * allocation or an already higher priority simply falls back to the previous
 * path.  The summary log feeds boot timing diagnosis (staged bytes, writes,
 * longest blocking write, stall count). */
#define PROMPT_STAGE_LIMIT (32u * 1024u)
#define PROMPT_FEED_PRIORITY 5

static size_t play_prompt(const xz_config_t *config, const atomic_bool *cancel,
                        const atomic_bool *end, const uint8_t *data, size_t size, bool pcm24) {
  bool packed=pcm24 && data && size>=12 && !memcmp(data,"RCE1",4);
  xz_rice_t rice={0};
  if(packed){rice.p=data+12;rice.end=data+size;rice.remaining=rice_u32(data+4);}
  if (!config->audio || !config->acquire_audio || !config->release_audio || !data || !size ||
      (pcm24 && !packed && size % sizeof(int16_t)) ||
      atomic_load(cancel) || atomic_load(end) || !config->acquire_audio(config->user)) return 0;
  hal_audio_t *audio = config->audio;
  adpcm_state_t decoder;
  adpcm_state_reset(&decoder);
  int16_t pcm[HAL_AUDIO_DUPLEX_FRAMES];
  size_t pos = packed?12:0, delivered=0;
  bool ok = hal_audio_set_sample_rate(audio, pcm24 ? 24000 : 16000, 16, 1) == 0 &&
            hal_audio_set_out_mute(audio, false) == 0;
  const uint8_t *stream = data;
  uint8_t *staged = NULL;
  if (ok && !pcm24 && !packed && size <= PROMPT_STAGE_LIMIT) {
    staged = malloc(size);
    if (staged) {memcpy(staged, data, size);stream = staged;}
  }
#ifdef ESP_PLATFORM
  UBaseType_t saved_priority = uxTaskPriorityGet(NULL);
  bool boosted = (int)saved_priority < PROMPT_FEED_PRIORITY;
  if (boosted) vTaskPrioritySet(NULL, PROMPT_FEED_PRIORITY);
  int64_t started_us = esp_timer_get_time();
  unsigned writes = 0, stalls = 0, max_write_us = 0;
#endif
  while (ok && pos < size && !atomic_load(cancel) && !atomic_load(end)) {
    size_t block = size - pos;
    size_t capacity = pcm24 ? sizeof(pcm) : HAL_AUDIO_DUPLEX_FRAMES / 2;
    if (block > capacity) block = capacity;
    size_t samples;
    if (packed) {
      samples=rice.remaining>HAL_AUDIO_DUPLEX_FRAMES?HAL_AUDIO_DUPLEX_FRAMES:rice.remaining;
      if(!xz_rice_block(&rice,pcm,samples)){ok=false;break;}
      block=(size_t)(rice.p-data)-pos;
    } else if (pcm24) {
      // Copy only one DMA block from Flash; no whole-recording allocation.
      memcpy(pcm, stream + pos, block);
      samples = block / sizeof(int16_t);
    } else samples = (size_t)adpcm_decode(&decoder, stream + pos, (int)block, pcm);
    size_t written = 0;
#ifdef ESP_PLATFORM
    int64_t write_started = esp_timer_get_time();
#endif
    ok = hal_audio_write(audio, pcm, samples * sizeof(*pcm), &written) == 0 &&
         written == samples * sizeof(*pcm);
#ifdef ESP_PLATFORM
    if (ok) {
      unsigned write_us = (unsigned)(esp_timer_get_time() - write_started);
      writes++;
      if (write_us > max_write_us) max_write_us = write_us;
      if (write_us >= 20000u) stalls++;
    }
#endif
    if (ok) {pos += block;delivered+=samples;}
  }
#ifdef ESP_PLATFORM
  // Restore the caller's priority before the (quick) teardown calls.
  if (boosted) vTaskPrioritySet(NULL, saved_priority);
#endif
  // The asset ends with 100 ms of silence, longer than the device DMA queue.
  hal_audio_set_out_mute(audio, true);
  int closed = hal_audio_set_echo_capture(audio, false);
  config->release_audio(config->user);
#ifdef ESP_PLATFORM
  ESP_LOGI("xz_prompt",
           "prompt bytes=%u staged=%u writes=%u max_write_us=%u stalls=%u total_ms=%u delivered=%u",
           (unsigned)size, staged ? (unsigned)size : 0u, writes, max_write_us, stalls,
           (unsigned)((esp_timer_get_time() - started_us) / 1000), (unsigned)delivered);
#endif
  free(staged);
  return ok && closed == 0 && pos == size && (!packed || !rice.remaining) ? delivered : 0;
}

size_t xz_play_prompt(const xz_config_t *config, const atomic_bool *cancel,
                        const atomic_bool *end, const uint8_t *data, size_t size) {
  return play_prompt(config, cancel, end, data, size, false);
}

size_t xz_play_pcm_prompt(const xz_config_t *config, const atomic_bool *cancel,
                        const atomic_bool *end, const uint8_t *data, size_t size) {
  return play_prompt(config, cancel, end, data, size, true);
}
