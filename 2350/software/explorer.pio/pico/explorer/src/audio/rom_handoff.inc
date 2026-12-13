// I2S audio pool handoff between menu and launched ROM
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

static void prepare_rom_audio_handoff_pool(void)
{
    struct audio_buffer_pool *pool = rom_audio_handoff_pool;
    if (!pool)
        return;

    // Core 1 has stopped and /WAIT is held. Keep the I2S connection, but
    // discard queued music and compact only producer buffers we can acquire.
    // A buffer retained by the copying connection must remain untouched.
    audio_i2s_set_enabled(false);
    struct audio_buffer *buffer;
    while ((buffer = get_full_audio_buffer(pool, false)) != NULL)
    {
        buffer->sample_count = 0;
        queue_free_audio_buffer(pool, buffer);
    }

    struct audio_buffer *pending = NULL;
    uint32_t released = 0;
    while ((buffer = get_free_audio_buffer(pool, false)) != NULL)
    {
        released += buffer->buffer->size;
        free(buffer->buffer->bytes);
        free(buffer->buffer);
        buffer->buffer = NULL;
        buffer->sample_count = 0;
        buffer->next = pending;
        pending = buffer;
    }

    // Free all acquired payloads first so the allocator can coalesce a region
    // large enough for OPLL, rather than leaving one hole per MP3 buffer.
    uint32_t retained = 0;
    while (pending)
    {
        buffer = pending;
        pending = buffer->next;
        buffer->next = NULL;
        size_t bytes = SCC_AUDIO_BUFFER_SAMPLES * buffer->format->sample_stride;
        buffer->buffer = pico_buffer_alloc(bytes);
        if (!buffer->buffer)
            panic("Audio handoff: cannot allocate game buffer");
        buffer->max_sample_count = SCC_AUDIO_BUFFER_SAMPLES;
        retained += bytes;
        queue_free_audio_buffer(pool, buffer);
    }
    debug_trace("DBG compact_pool released=%lu retained=%lu",
                (unsigned long)released, (unsigned long)retained);
    // The selected renderer re-enables I2S when it claims the pool.
}

static struct audio_buffer_pool *claim_rom_audio_handoff_pool(void)
{
    struct audio_buffer_pool *pool = rom_audio_handoff_pool;
    rom_audio_handoff_pool = NULL;
    debug_trace("DBG claim_pool pool=%p", (void *)pool);
    if (pool)
    {
        debug_trace("DBG claim_pool i2s off/on");
        audio_i2s_set_enabled(false);
        audio_i2s_set_enabled(true);
        gpio_put(I2S_MUTE_PIN, 0);
    }
    return pool;
}
