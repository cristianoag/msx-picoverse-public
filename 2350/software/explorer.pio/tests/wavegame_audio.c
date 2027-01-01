// Host test for the WaveGame effects stream and command plumbing in audio/mp3.c.
// The real mp3.c is compiled into this file; only the SDK, the I2S pipeline and
// FatFs are stood in for (FatFs by stdio) so the production mixing, queue,
// status and loop/fade logic runs unchanged.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mp3.c"

volatile uint8_t sd_activity_counter;
void *__real_malloc(size_t size) { return malloc(size); }
bool pv_mp3_use_menu_allocator(void) { return false; }
HMP3Decoder MP3InitDecoder(void) { return NULL; }
void MP3FreeDecoder(HMP3Decoder decoder) { (void)decoder; }
int MP3FindSyncWord(unsigned char *buf, int n) { (void)buf; (void)n; return -1; }
int MP3Decode(HMP3Decoder d, unsigned char **in, int *left, short *out, int mode) {
    (void)d; (void)in; (void)left; (void)out; (void)mode; return -1;
}
void MP3GetLastFrameInfo(HMP3Decoder d, MP3FrameInfo *info) { (void)d; (void)info; }

// ---- I2S pipeline: capture every buffer the production code submits.
#define CAP_MAX 400000
static int16_t cap_l[CAP_MAX];
static int16_t cap_r[CAP_MAX];
static int cap_n;
static int16_t out_mem[MP3_I2S_BUFFER_SAMPLES * 2];
static struct mem_buffer out_mb = { (uint8_t *)out_mem };
static struct audio_buffer out_ab = { &out_mb, 0 };

const audio_format_t *audio_i2s_setup(const audio_format_t *f, const struct audio_i2s_config *c) { (void)c; return f; }
bool audio_i2s_connect(struct audio_buffer_pool *p) { (void)p; return true; }
void audio_i2s_set_enabled(bool e) { (void)e; }
static bool masked_before_stop;
void irq_set_enabled(unsigned irq, bool enabled) {
    masked_before_stop = irq == DMA_IRQ_0 + PICO_AUDIO_I2S_DMA_IRQ &&
                         !enabled && !mp3_core1_has_stopped();
}
struct audio_buffer_pool *audio_new_producer_pool(struct audio_buffer_format *f, int n, int s) {
    (void)f; (void)n; (void)s; return (struct audio_buffer_pool *)1;
}
struct audio_buffer *take_audio_buffer(struct audio_buffer_pool *p, bool b) { (void)p; (void)b; return &out_ab; }
void give_audio_buffer(struct audio_buffer_pool *p, struct audio_buffer *b) {
    (void)p;
    for (uint32_t i = 0; i < b->sample_count && cap_n < CAP_MAX; i++) {
        cap_l[cap_n] = out_mem[i * 2];
        cap_r[cap_n] = out_mem[i * 2 + 1];
        cap_n++;
    }
}
struct audio_buffer *get_full_audio_buffer(struct audio_buffer_pool *p, bool b) { (void)p; (void)b; return NULL; }
void queue_free_audio_buffer(struct audio_buffer_pool *p, struct audio_buffer *b) { (void)p; (void)b; }

// ---- FatFs on stdio (the FILE pointer lives in the FIL sector buffer).
static FILE *fil_file(FIL *fp) { FILE *f; memcpy(&f, fp->buf, sizeof f); return f; }
FRESULT f_open(FIL *fp, const TCHAR *path, BYTE mode) {
    (void)mode;
    FILE *f = fopen(path, "rb");
    if (!f) return FR_NO_FILE;
    memset(fp, 0, sizeof *fp);
    memcpy(fp->buf, &f, sizeof f);
    fseek(f, 0, SEEK_END);
    fp->obj.objsize = (FSIZE_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    return FR_OK;
}
FRESULT f_close(FIL *fp) { fclose(fil_file(fp)); return FR_OK; }
FRESULT f_read(FIL *fp, void *buff, UINT btr, UINT *br) {
    size_t n = fread(buff, 1, btr, fil_file(fp));
    *br = (UINT)n;
    fp->fptr += n;
    return FR_OK;
}
FRESULT f_lseek(FIL *fp, FSIZE_t ofs) { fseek(fil_file(fp), (long)ofs, SEEK_SET); fp->fptr = ofs; return FR_OK; }
TCHAR *f_gets(TCHAR *buff, int len, FIL *fp) { return fgets(buff, len, fil_file(fp)); }
FRESULT f_stat(const TCHAR *path, FILINFO *fno) {
    FILE *f = fopen(path, "rb");
    if (!f) return FR_NO_FILE;
    fclose(f);
    fno->fattrib = 0;
    return FR_OK;
}

static int failures;
#define CHECK(cond, ...) do { if (!(cond)) { failures++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static char dir[512];

static void write_wav(const char *name, int channels, int frames, int16_t left, int16_t right) {
    char path[600];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    FILE *f = fopen(path, "wb");
    uint32_t data = (uint32_t)(frames * channels * 2);
    uint32_t riff = 36 + data, rate = 48000, byte_rate = rate * channels * 2, fmt_size = 16;
    uint16_t tag = 1, ch = (uint16_t)channels, align = (uint16_t)(channels * 2), bits = 16;
    fwrite("RIFF", 1, 4, f); fwrite(&riff, 4, 1, f); fwrite("WAVEfmt ", 1, 8, f);
    fwrite(&fmt_size, 4, 1, f); fwrite(&tag, 2, 1, f); fwrite(&ch, 2, 1, f);
    fwrite(&rate, 4, 1, f); fwrite(&byte_rate, 4, 1, f); fwrite(&align, 2, 1, f); fwrite(&bits, 2, 1, f);
    fwrite("data", 1, 4, f); fwrite(&data, 4, 1, f);
    for (int i = 0; i < frames; i++) {
        fwrite(&left, 2, 1, f);
        if (channels == 2) fwrite(&right, 2, 1, f);
    }
    fclose(f);
}

static void write_text(const char *name, const char *text) {
    char path[600];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    FILE *f = fopen(path, "wb");
    fputs(text, f);
    fclose(f);
}

// One pass of the Core 1 loop in mp3_core1_loop().
static void core_step(void) {
    mp3_process_commands();
    if (playing) {
        mp3_update();
    } else if (fx.playing) {
        fx_only_update();
    }
}

static void reset_player(void) {
    mp3_deinit();
    audio_pool = (struct audio_buffer_pool *)1;
    i2s_ready = true;
    core1_running = true;
    mp3_buf = mp3_buf_fallback;
    mp3_buf_capacity = MP3_BUFFER_FALLBACK;
    reset_decoder_state();
    update_status_flags();
    cap_n = 0;
}

static int steps_until(bool (*done)(void), int limit) {
    int steps = 0;
    while (!done() && steps < limit) { core_step(); steps++; }
    return steps;
}
static bool fx_stopped(void) { return !fx.playing; }
static bool music_stopped(void) { return !playing; }
static bool fx_loop_flag(void) { return (mp3_wavegame_status & WG_STATUS_FX_LOOP) != 0; }
static bool music_loop_flag(void) { return (mp3_wavegame_status & WG_STATUS_MUSIC_LOOP) != 0; }

int main(int argc, char **argv) {
    if (argc < 2) { printf("usage: wavegame_audio <dir>\n"); return 2; }
    snprintf(dir, sizeof dir, "%s", argv[1]);

    write_wav("01.wav", 1, 6000, 1000, 0);            // music, mono
    write_wav("03.wav", 1, 2000, 800, 0);             // short music for loop tests
    write_text("03.cfg", "1000\n");                   // loop offset
    write_wav("effect01.wav", 1, 1500, 500, 0);       // mono effect
    write_wav("effect02.wav", 2, 1000, 200, -200);    // stereo effect
    write_wav("effect03.wav", 1, 700, 100, 0);        // loop test effect
    write_text("effect03.cfg", "100\n");

    // Back-to-back commands keep their own song/effect numbers and loop flags.
    reset_player();
    mp3_wavegame_play_index(dir, 1, true);
    mp3_wavegame_fx_play_index(dir, 2, false);
    CHECK(mp3_wavegame_stream_busy(0) && mp3_wavegame_stream_busy(1), "queued commands must count as busy");
    mp3_process_commands();
    CHECK(strstr(mp3_selected_path, "01.wav") && play_loop, "music command lost its number/loop flag");
    CHECK(fx.index == 2 && !fx.loop && fx.playing, "effect command lost its number");
    CHECK(mp3_wavegame_status == (WG_STATUS_MUSIC_PLAYING | WG_STATUS_FX_PLAYING), "status=%02x", mp3_wavegame_status);

    // Effect on its own: duplicated to both channels, ends by itself.
    reset_player();
    mp3_wavegame_fx_play_index(dir, 1, false);
    CHECK(steps_until(fx_stopped, 0) == 0 && !mp3_wavegame_status, "idle player must report no audio");
    core_step();
    CHECK(mp3_wavegame_status == WG_STATUS_FX_PLAYING && !muted, "effect-only status=%02x muted=%d", mp3_wavegame_status, muted);
    steps_until(fx_stopped, 10);
    CHECK(cap_n == 1500, "effect frames=%d", cap_n);
    CHECK(cap_l[0] == 500 && cap_r[0] == 500 && cap_l[1499] == 500, "effect samples %d/%d", cap_l[0], cap_r[0]);
    CHECK(mp3_wavegame_status == 0 && muted && !mp3_wavegame_stream_busy(1), "effect end status=%02x", mp3_wavegame_status);

    // Effect mixed over music (mono + mono): 1000 + 500 while it lasts.
    reset_player();
    mp3_wavegame_play_index(dir, 1, false);
    core_step();
    CHECK(cap_n == 1152 && cap_l[0] == 1000 && cap_r[1151] == 1000, "music-only frames=%d sample=%d", cap_n, cap_l[0]);
    mp3_wavegame_fx_play_index(dir, 1, false);
    core_step();
    CHECK(mp3_wavegame_status == (WG_STATUS_MUSIC_PLAYING | WG_STATUS_FX_PLAYING), "mixed status=%02x", mp3_wavegame_status);
    steps_until(music_stopped, 20);
    CHECK(cap_n == 6000, "music frames=%d", cap_n);
    CHECK(cap_l[1152] == 1500 && cap_l[1152 + 1499] == 1500, "mixed samples %d %d", cap_l[1152], cap_l[1152 + 1499]);
    CHECK(cap_l[1152 + 1500] == 1000 && cap_l[5999] == 1000, "music after effect %d", cap_l[1152 + 1500]);
    CHECK(mp3_wavegame_status == 0, "end status=%02x", mp3_wavegame_status);

    // Stereo effect over mono music is downmixed to mono: (200 - 200) / 2.
    reset_player();
    mp3_wavegame_play_index(dir, 1, false);
    mp3_wavegame_fx_play_index(dir, 2, false);
    core_step();
    CHECK(cap_l[0] == 1000 && cap_l[999] == 1000, "downmix sample %d", cap_l[0]);

    // Music loop flag is sticky until the next song, and a fade-out of a
    // looping song stops it for good.
    reset_player();
    mp3_wavegame_play_index(dir, 3, true);
    steps_until(music_loop_flag, 10);
    CHECK(music_loop_flag() && playing, "loop flag not raised (status=%02x)", mp3_wavegame_status);
    mp3_wavegame_fade_out(1);
    int steps = steps_until(music_stopped, 80);
    CHECK(!playing && steps < 80, "fade-out did not stop the looping song");
    int frames_after_fade = cap_n;
    for (int i = 0; i < 5; i++) core_step();
    CHECK(!playing && cap_n == frames_after_fade, "faded-out loop restarted");
    CHECK(cap_l[cap_n - 1] == 0, "fade did not reach silence (%d)", cap_l[cap_n - 1]);
    CHECK((mp3_wavegame_status & WG_STATUS_MUSIC_LOOP) && !(mp3_wavegame_status & WG_STATUS_MUSIC_PLAYING),
          "status after fade=%02x", mp3_wavegame_status);
    mp3_wavegame_play_index(dir, 1, false);
    core_step();
    CHECK(!(mp3_wavegame_status & WG_STATUS_MUSIC_LOOP), "loop flag must clear on a new song");

    // Effect loop flag, fade-out, pause and continue.
    reset_player();
    mp3_wavegame_fx_play_index(dir, 3, true);
    steps_until(fx_loop_flag, 10);
    CHECK(fx_loop_flag() && fx.playing, "effect loop flag not raised");
    mp3_wavegame_fx_toggle_pause();
    core_step();
    CHECK(!fx.playing && fx.paused && mp3_wavegame_stream_busy(1) && (mp3_wavegame_status & WG_STATUS_FX_PLAYING) == 0,
          "effect pause state wrong");
    mp3_wavegame_fx_toggle_pause();
    core_step();
    CHECK(fx.playing, "effect did not resume");
    mp3_wavegame_fx_play_index(dir, 1, false);   // saves effect 3 as the previous one
    core_step();
    CHECK(fx.index == 1 && fx.prev_valid && fx.prev_index == 3, "previous effect not saved");
    mp3_wavegame_fx_resume_previous(dir);
    core_step();
    CHECK(fx.index == 3 && fx.loop && fx.playing, "continue previous effect failed (idx=%d)", fx.index);
    mp3_wavegame_fx_fade_out(1);
    steps = steps_until(fx_stopped, 80);
    CHECK(!fx.playing && steps < 80 && !mp3_wavegame_stream_busy(1), "effect fade-out did not stop");

    // Missing effect: nothing plays, nothing breaks.
    reset_player();
    mp3_wavegame_fx_play_index(dir, 9, false);
    core_step();
    CHECK(!fx.playing && mp3_wavegame_status == 0 && !mp3_wavegame_stream_busy(1), "missing effect must be ignored");

    mp3_request_shutdown();
    mp3_core1_loop();
    CHECK(masked_before_stop && mp3_core1_has_stopped() && mp3_take_i2s_audio_pool(),
          "shutdown must mask DMA before publishing the live pool");

    if (failures == 0) printf("PASS: WaveGame effects stream mixing, status flags, loop/fade/pause/continue and per-command arguments\n");
    return failures ? 1 : 0;
}
