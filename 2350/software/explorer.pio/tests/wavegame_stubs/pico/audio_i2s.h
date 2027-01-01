#pragma once
// Host stand-in for pico_audio_i2s: buffers are plain memory and every
// buffer given back is recorded by the test.
#include <stdbool.h>
#include <stdint.h>

#define AUDIO_BUFFER_FORMAT_PCM_S16 1
#define PICO_AUDIO_I2S_DMA_IRQ 1

typedef struct audio_format {
    uint32_t sample_freq;
    uint16_t format;
    uint16_t channel_count;
} audio_format_t;

struct audio_buffer_format {
    const audio_format_t *format;
    uint16_t sample_stride;
};

struct audio_i2s_config {
    uint8_t data_pin;
    uint8_t clock_pin_base;
    uint8_t dma_channel;
    uint8_t pio_sm;
};

struct mem_buffer {
    uint8_t *bytes;
};

struct audio_buffer {
    struct mem_buffer *buffer;
    uint32_t sample_count;
};

struct audio_buffer_pool;

const audio_format_t *audio_i2s_setup(const audio_format_t *intended, const struct audio_i2s_config *config);
bool audio_i2s_connect(struct audio_buffer_pool *producer);
void audio_i2s_set_enabled(bool enabled);
struct audio_buffer_pool *audio_new_producer_pool(struct audio_buffer_format *format, int buffer_count, int sample_count);
struct audio_buffer *take_audio_buffer(struct audio_buffer_pool *pool, bool block);
void give_audio_buffer(struct audio_buffer_pool *pool, struct audio_buffer *buffer);
struct audio_buffer *get_full_audio_buffer(struct audio_buffer_pool *pool, bool block);
void queue_free_audio_buffer(struct audio_buffer_pool *pool, struct audio_buffer *buffer);
